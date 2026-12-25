#include <Hes/IPC/Sync/SingleInstanceGuard.h>

#if HES_IPC_HAS_SYNC

#include <Hes/IPC/Sync/NamedMutex.h>
#include <Hes/IPC/Transport/LocalTransport.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace Hes::IPC::Sync
{

namespace
{
constexpr std::uint32_t kArgsWireMagic   = 0x48495041u; // "HIPA" (HesIPC Activation)
constexpr std::uint32_t kMaxArgCount     = 4096u;
constexpr std::uint32_t kMaxSingleArgLen = 64u * 1024u;

void appendLe32(std::vector<std::byte>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::byte>(value & 0xFFu));
    out.push_back(static_cast<std::byte>((value >> 8u) & 0xFFu));
    out.push_back(static_cast<std::byte>((value >> 16u) & 0xFFu));
    out.push_back(static_cast<std::byte>((value >> 24u) & 0xFFu));
}

bool readLe32(std::span<const std::byte> data, std::size_t& offset, std::uint32_t& out) noexcept
{
    if (offset + 4u > data.size())
    {
        return false;
    }
    out = static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset])) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + 1])) << 8u) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + 2])) << 16u) |
          (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(data[offset + 3])) << 24u);
    offset += 4u;
    return true;
}

// Self-contained binary encoding so HesIPC Sync layer has zero JSON/RPC dependency.
Result<std::vector<std::byte>> encodeArguments(const std::vector<std::string>& args) noexcept
{
    try
    {
        if (args.size() > kMaxArgCount)
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "Too many CLI arguments for SingleInstanceGuard");
        }

        std::size_t totalBytes = 8u;
        for (const auto& s : args)
        {
            if (s.size() > kMaxSingleArgLen)
            {
                return makeUnexpected(ErrorCode::InvalidArgument, "Single CLI argument exceeds maximum length");
            }
            totalBytes += 4u + s.size();
        }

        std::vector<std::byte> buf;
        buf.reserve(totalBytes);
        appendLe32(buf, kArgsWireMagic);
        appendLe32(buf, static_cast<std::uint32_t>(args.size()));

        for (const auto& s : args)
        {
            appendLe32(buf, static_cast<std::uint32_t>(s.size()));
            const auto* raw = reinterpret_cast<const std::byte*>(s.data());
            buf.insert(buf.end(), raw, raw + s.size());
        }

        return buf;
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to encode SingleInstanceGuard arguments");
    }
}

Result<std::vector<std::string>> decodeArguments(std::span<const std::byte> data) noexcept
{
    try
    {
        std::size_t   offset = 0;
        std::uint32_t magic  = 0;
        std::uint32_t count  = 0;
        if (!readLe32(data, offset, magic) || magic != kArgsWireMagic || !readLe32(data, offset, count))
        {
            return makeUnexpected(ErrorCode::MalformedFrame, "Invalid SingleInstanceGuard activation payload header");
        }
        if (count > kMaxArgCount)
        {
            return makeUnexpected(ErrorCode::MalformedFrame, "SingleInstanceGuard argument count exceeds limit");
        }

        std::vector<std::string> args;
        args.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            std::uint32_t len = 0;
            if (!readLe32(data, offset, len) || len > kMaxSingleArgLen || offset + len > data.size())
            {
                return makeUnexpected(ErrorCode::MalformedFrame, "Truncated SingleInstanceGuard argument entry");
            }
            std::string entry(len, '\0');
            if (len > 0)
            {
                std::memcpy(entry.data(), data.data() + offset, len);
                offset += len;
            }
            args.push_back(std::move(entry));
        }

        return args;
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to decode SingleInstanceGuard arguments");
    }
}
} // namespace

struct SingleInstanceGuard::Impl
{
    bool                      isPrimary{false};
    Transport::Endpoint       endpoint;
    std::chrono::milliseconds handoffTimeout{std::chrono::milliseconds{3000}};
    ActivationCallback        onSecondaryActivated;

    NamedMutex             mutex;
    Transport::LocalServer server;
    std::jthread           listenerThread;

    void close() noexcept
    {
        if (listenerThread.joinable())
        {
            listenerThread.request_stop();
            listenerThread.join();
        }
        server.close();
        mutex.release();
    }

    ~Impl() noexcept { close(); }
};

SingleInstanceGuard::SingleInstanceGuard() noexcept = default;

SingleInstanceGuard::SingleInstanceGuard(std::unique_ptr<Impl> impl) noexcept
    : m_impl(std::move(impl))
{
}

SingleInstanceGuard::~SingleInstanceGuard() noexcept = default;
SingleInstanceGuard::SingleInstanceGuard(SingleInstanceGuard&&) noexcept            = default;
SingleInstanceGuard& SingleInstanceGuard::operator=(SingleInstanceGuard&&) noexcept = default;

Result<SingleInstanceGuard> SingleInstanceGuard::create(SingleInstanceOptions options) noexcept
{
    try
    {
        if (options.applicationId.empty())
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "SingleInstanceOptions.applicationId must not be empty");
        }

        auto endpointRes = Transport::makeUserEndpoint(options.applicationId, "single_instance");
        if (!endpointRes)
        {
            return std::unexpected(endpointRes.error());
        }

        const std::string lockName = "single_instance_" + options.applicationId;
        auto              mutexRes = NamedMutex::tryAcquire(lockName);
        if (!mutexRes)
        {
            if (mutexRes.error().code == ErrorCode::AlreadyLocked)
            {
                auto impl = std::make_unique<Impl>();
                impl->isPrimary      = false;
                impl->endpoint       = std::move(*endpointRes);
                impl->handoffTimeout = options.handoffTimeout;
                return SingleInstanceGuard(std::move(impl));
            }
            return std::unexpected(mutexRes.error());
        }

        Transport::ServerOptions serverOpts;
        serverOpts.restrictToCurrentUser = true;
        serverOpts.unlinkStaleUnixSocket = true;

        auto serverRes = Transport::LocalServer::listen(*endpointRes, serverOpts);
        if (!serverRes)
        {
            return std::unexpected(serverRes.error());
        }

        auto impl = std::make_unique<Impl>();
        impl->isPrimary            = true;
        impl->endpoint             = std::move(*endpointRes);
        impl->handoffTimeout       = options.handoffTimeout;
        impl->onSecondaryActivated = std::move(options.onSecondaryActivated);
        impl->mutex                = std::move(*mutexRes);
        impl->server               = std::move(*serverRes);

        Impl* rawImpl = impl.get();
        impl->listenerThread = std::jthread([rawImpl](std::stop_token stopToken) {
            constexpr auto kPollSlice = std::chrono::milliseconds{40};
            while (!stopToken.stop_requested())
            {
                auto connRes = rawImpl->server.accept(kPollSlice, stopToken);
                if (!connRes)
                {
                    if (connRes.error().code == ErrorCode::Timeout)
                    {
                        continue;
                    }
                    break;
                }

                auto frameRes = connRes->receiveFrame(rawImpl->handoffTimeout, stopToken);
                if (!frameRes)
                {
                    continue;
                }

                auto argsRes = decodeArguments(*frameRes);
                if (!argsRes)
                {
                    (void)connRes->sendTextFrame("ERR", rawImpl->handoffTimeout, stopToken);
                    continue;
                }

                (void)connRes->sendTextFrame("OK", rawImpl->handoffTimeout, stopToken);

                if (rawImpl->onSecondaryActivated)
                {
                    ActivationEvent ev;
                    ev.sender    = connRes->peerIdentity();
                    ev.arguments = std::move(*argsRes);
                    try
                    {
                        rawImpl->onSecondaryActivated(ev);
                    }
                    catch (...)
                    {
                        // Swallow callback exceptions to keep the listener alive.
                    }
                }
            }
        });

        return SingleInstanceGuard(std::move(impl));
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to create SingleInstanceGuard");
    }
}

bool SingleInstanceGuard::isPrimary() const noexcept
{
    return m_impl && m_impl->isPrimary;
}

Result<void> SingleInstanceGuard::notifyPrimary(const std::vector<std::string>& arguments) const noexcept
{
    if (!m_impl)
    {
        return makeUnexpected(ErrorCode::InvalidArgument, "SingleInstanceGuard is empty");
    }
    if (m_impl->isPrimary)
    {
        return makeUnexpected(ErrorCode::InvalidArgument, "Primary instance must not call notifyPrimary()");
    }

    auto payloadRes = encodeArguments(arguments);
    if (!payloadRes)
    {
        return std::unexpected(payloadRes.error());
    }

    Transport::ConnectOptions connOpts;
    connOpts.timeout = m_impl->handoffTimeout;

    auto connRes = Transport::LocalClient::connect(m_impl->endpoint, connOpts);
    if (!connRes)
    {
        return std::unexpected(connRes.error());
    }

    if (auto sendRes = connRes->sendFrame(*payloadRes, m_impl->handoffTimeout); !sendRes)
    {
        return std::unexpected(sendRes.error());
    }

    auto ackRes = connRes->receiveTextFrame(m_impl->handoffTimeout);
    if (!ackRes)
    {
        return std::unexpected(ackRes.error());
    }
    if (*ackRes != "OK")
    {
        return makeUnexpected(ErrorCode::RemoteError, "Primary instance rejected activation payload");
    }

    return {};
}

void SingleInstanceGuard::close() noexcept
{
    if (m_impl)
    {
        m_impl->close();
    }
}

} // namespace Hes::IPC::Sync

#endif // HES_IPC_HAS_SYNC
