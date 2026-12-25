#include <Hes/IPC/Transport/LocalTransport.h>

#ifdef _WIN32

#include "Internal/PlatformSecurity.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <vector>

#include <windows.h>

namespace Hes::IPC::Transport
{
namespace
{

constexpr DWORD kPipeBufferBytes = 64u * 1024u;
constexpr DWORD kWaitSliceMs     = 50u;

struct EventGuard
{
    HANDLE h{nullptr};
    EventGuard() noexcept : h(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~EventGuard() noexcept
    {
        if (h != nullptr) CloseHandle(h);
    }
    EventGuard(const EventGuard&)            = delete;
    EventGuard& operator=(const EventGuard&) = delete;
};

Result<void> waitOverlapped(
    HANDLE hPipe,
    OVERLAPPED& ov,
    DWORD& bytesTransferred,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    while (true)
    {
        if (stopToken.stop_requested())
        {
            CancelIoEx(hPipe, &ov);
            DWORD dummy = 0;
            (void)GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
            return std::unexpected(makeError(ErrorCode::Cancelled, "IPC I/O cancelled"));
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
        {
            CancelIoEx(hPipe, &ov);
            DWORD dummy = 0;
            (void)GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
            return std::unexpected(makeError(ErrorCode::Timeout, "IPC I/O timed out"));
        }

        const auto remMs = static_cast<DWORD>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const DWORD slice = std::max<DWORD>(1u, std::min<DWORD>(remMs, kWaitSliceMs));

        const DWORD w = WaitForSingleObject(ov.hEvent, slice);
        if (w == WAIT_OBJECT_0)
        {
            if (!GetOverlappedResult(hPipe, &ov, &bytesTransferred, FALSE))
            {
                const DWORD err = GetLastError();
                if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED || err == ERROR_NO_DATA)
                {
                    return std::unexpected(makeError(ErrorCode::PeerDisconnected, "IPC peer disconnected", err));
                }
                return std::unexpected(makeError(ErrorCode::ConnectionReset, "Overlapped IPC I/O failed", err));
            }
            return {};
        }
        if (w != WAIT_TIMEOUT)
        {
            CancelIoEx(hPipe, &ov);
            return std::unexpected(makeError(ErrorCode::IoError, "WaitForSingleObject failed", GetLastError()));
        }
    }
}

Result<void> readExactOverlapped(
    HANDLE hPipe,
    void* dst,
    std::size_t len,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    auto*       out  = static_cast<std::uint8_t*>(dst);
    std::size_t done = 0;
    EventGuard  ev;
    if (ev.h == nullptr)
    {
        return std::unexpected(makeError(ErrorCode::IoError, "CreateEventW failed", GetLastError()));
    }

    while (done < len)
    {
        ResetEvent(ev.h);
        OVERLAPPED ov{};
        ov.hEvent = ev.h;

        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(len - done, 16u * 1024u * 1024u));
        DWORD got        = 0;
        if (!ReadFile(hPipe, out + done, want, &got, &ov))
        {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING)
            {
                if (auto wr = waitOverlapped(hPipe, ov, got, deadline, stopToken); !wr)
                {
                    return std::unexpected(wr.error());
                }
            }
            else if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED)
            {
                return std::unexpected(makeError(ErrorCode::PeerDisconnected, "IPC peer disconnected", err));
            }
            else
            {
                return std::unexpected(makeError(ErrorCode::ConnectionReset, "ReadFile on Named Pipe failed", err));
            }
        }
        if (got == 0)
        {
            return std::unexpected(makeError(ErrorCode::PeerDisconnected, "EOF reading Named Pipe"));
        }
        done += got;
    }
    return {};
}

Result<void> writeExactOverlapped(
    HANDLE hPipe,
    const void* src,
    std::size_t len,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    const auto* in   = static_cast<const std::uint8_t*>(src);
    std::size_t done = 0;
    EventGuard  ev;
    if (ev.h == nullptr)
    {
        return std::unexpected(makeError(ErrorCode::IoError, "CreateEventW failed", GetLastError()));
    }

    while (done < len)
    {
        ResetEvent(ev.h);
        OVERLAPPED ov{};
        ov.hEvent = ev.h;

        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - done, 16u * 1024u * 1024u));
        DWORD written     = 0;
        if (!WriteFile(hPipe, in + done, chunk, &written, &ov))
        {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING)
            {
                if (auto wr = waitOverlapped(hPipe, ov, written, deadline, stopToken); !wr)
                {
                    return std::unexpected(wr.error());
                }
            }
            else if (err == ERROR_BROKEN_PIPE || err == ERROR_NO_DATA || err == ERROR_PIPE_NOT_CONNECTED)
            {
                return std::unexpected(makeError(ErrorCode::PeerDisconnected, "IPC peer disconnected during write", err));
            }
            else
            {
                return std::unexpected(makeError(ErrorCode::ConnectionReset, "WriteFile on Named Pipe failed", err));
            }
        }
        if (written == 0)
        {
            return std::unexpected(makeError(ErrorCode::PeerDisconnected, "Zero-byte write on Named Pipe"));
        }
        done += written;
    }
    return {};
}

PeerIdentity queryWinPipePeerIdentity(HANDLE hPipe, bool isServerSide) noexcept
{
    PeerIdentity id{};
    ULONG pid = 0;
    const BOOL ok = isServerSide
                        ? GetNamedPipeClientProcessId(hPipe, &pid)
                        : GetNamedPipeServerProcessId(hPipe, &pid);
    if (!ok || pid == 0)
    {
        return id;
    }
    id.processId = static_cast<std::uint32_t>(pid);
    if (auto raw = Internal::queryRawProcessInfo(id.processId); raw.has_value())
    {
        id.processCreateTime100ns = raw->createTime100ns;
        id.executablePath         = std::move(raw->executablePath);
        id.userPrincipal          = std::move(raw->userPrincipal);
        id.verified               = true;
    }
    return id;
}

HANDLE createPipeInstance(
    const std::wstring& pipeNameW,
    bool firstInstance,
    SECURITY_ATTRIBUTES* sa,
    DWORD& errOut) noexcept
{
    DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (firstInstance)
    {
        openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    }
    const DWORD pipeMode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    HANDLE h = CreateNamedPipeW(
        pipeNameW.c_str(),
        openMode,
        pipeMode,
        PIPE_UNLIMITED_INSTANCES,
        kPipeBufferBytes,
        kPipeBufferBytes,
        0,
        sa);
    errOut = (h == INVALID_HANDLE_VALUE) ? GetLastError() : 0u;
    return h;
}

} // namespace

// ---------------------------------------------------------------------------
// LocalConnection
// ---------------------------------------------------------------------------
struct LocalConnection::Impl
{
    HANDLE        handle{INVALID_HANDLE_VALUE};
    bool          isServerSide{false};
    std::uint32_t maxFrameBytes{kDefaultMaxFrameBytes};
    PeerIdentity  peer{};

    ~Impl() noexcept { close(); }

    void close() noexcept
    {
        if (handle != INVALID_HANDLE_VALUE)
        {
            // Do NOT call DisconnectNamedPipe() before CloseHandle():
            // DisconnectNamedPipe discards unread buffered bytes in the kernel pipe
            // before the peer finishes reading our final response frame.
            // Closing the handle directly preserves unread bytes and signals clean EOF.
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
    }
};

LocalConnection::LocalConnection() noexcept = default;
LocalConnection::LocalConnection(std::unique_ptr<Impl> impl) noexcept : m_impl(std::move(impl)) {}
LocalConnection::~LocalConnection() noexcept = default;
LocalConnection::LocalConnection(LocalConnection&&) noexcept = default;
LocalConnection& LocalConnection::operator=(LocalConnection&&) noexcept = default;

bool LocalConnection::isOpen() const noexcept
{
    return m_impl != nullptr && m_impl->handle != INVALID_HANDLE_VALUE;
}

void LocalConnection::close() noexcept
{
    if (m_impl != nullptr) m_impl->close();
}

PeerIdentity LocalConnection::peerIdentity() const noexcept
{
    return (m_impl != nullptr) ? m_impl->peer : PeerIdentity{};
}

Result<void> LocalConnection::sendFrame(
    std::span<const std::byte> payload,
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) noexcept
{
    try
    {
        if (!isOpen())
        {
            return std::unexpected(makeError(ErrorCode::PeerDisconnected, "Connection is closed"));
        }
        auto hdr = encodeFrameLength(payload.size(), m_impl->maxFrameBytes);
        if (!hdr) return std::unexpected(hdr.error());

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        // Combine small frames into one WriteFile call to reduce syscalls
        if (payload.size() <= 64u * 1024u)
        {
            std::vector<std::byte> combined(kFrameHeaderBytes + payload.size());
            std::memcpy(combined.data(), hdr->data(), kFrameHeaderBytes);
            std::memcpy(combined.data() + kFrameHeaderBytes, payload.data(), payload.size());
            return writeExactOverlapped(m_impl->handle, combined.data(), combined.size(), deadline, stopToken);
        }

        if (auto r = writeExactOverlapped(m_impl->handle, hdr->data(), hdr->size(), deadline, stopToken); !r)
        {
            return std::unexpected(r.error());
        }
        return writeExactOverlapped(m_impl->handle, payload.data(), payload.size(), deadline, stopToken);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory sending IPC frame"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

Result<void> LocalConnection::sendTextFrame(
    std::string_view utf8Text,
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) noexcept
{
    return sendFrame(
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(utf8Text.data()), utf8Text.size()),
        timeout,
        std::move(stopToken));
}

Result<std::vector<std::byte>> LocalConnection::receiveFrame(
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) noexcept
{
    try
    {
        if (!isOpen())
        {
            return std::unexpected(makeError(ErrorCode::PeerDisconnected, "Connection is closed"));
        }

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        std::array<std::byte, kFrameHeaderBytes> hdr{};
        if (auto r = readExactOverlapped(m_impl->handle, hdr.data(), hdr.size(), deadline, stopToken); !r)
        {
            return std::unexpected(r.error());
        }

        auto lenRes = decodeFrameLength(hdr, m_impl->maxFrameBytes);
        if (!lenRes) return std::unexpected(lenRes.error());

        std::vector<std::byte> payload(*lenRes);
        if (auto r = readExactOverlapped(m_impl->handle, payload.data(), payload.size(), deadline, stopToken); !r)
        {
            return std::unexpected(r.error());
        }
        return payload;
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory receiving IPC frame"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

Result<std::string> LocalConnection::receiveTextFrame(
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) noexcept
{
    auto bytes = receiveFrame(timeout, std::move(stopToken));
    if (!bytes) return std::unexpected(bytes.error());
    try
    {
        return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory converting IPC text frame"));
    }
}

// ---------------------------------------------------------------------------
// LocalServer
// ---------------------------------------------------------------------------
struct LocalServer::Impl
{
    Endpoint                                endpoint;
    std::wstring                            pipeNameW;
    ServerOptions                           options{};
    Internal::CurrentUserSecurityAttributes secAttrs;
    HANDLE                                  pendingPipe{INVALID_HANDLE_VALUE};
    bool                                    listening{false};

    ~Impl() noexcept { close(); }

    void close() noexcept
    {
        listening = false;
        if (pendingPipe != INVALID_HANDLE_VALUE)
        {
            CloseHandle(pendingPipe);
            pendingPipe = INVALID_HANDLE_VALUE;
        }
    }
};

LocalServer::LocalServer() noexcept = default;
LocalServer::LocalServer(std::unique_ptr<Impl> impl) noexcept : m_impl(std::move(impl)) {}
LocalServer::~LocalServer() noexcept = default;
LocalServer::LocalServer(LocalServer&&) noexcept = default;
LocalServer& LocalServer::operator=(LocalServer&&) noexcept = default;

Result<LocalServer> LocalServer::listen(
    const Endpoint& endpoint,
    const ServerOptions& options) noexcept
{
    try
    {
        if (endpoint.nativeAddress.empty())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "Server endpoint address is empty"));
        }

        auto impl = std::make_unique<Impl>();
        impl->endpoint  = endpoint;
        impl->pipeNameW = Internal::utf8ToWide(endpoint.nativeAddress);
        impl->options   = options;

        if (options.restrictToCurrentUser)
        {
            if (auto sr = impl->secAttrs.initialize(); !sr)
            {
                return std::unexpected(sr.error());
            }
        }

        // First instance enforces FILE_FLAG_FIRST_PIPE_INSTANCE to prevent local pipe hijacking!
        DWORD err = 0;
        impl->pendingPipe = createPipeInstance(
            impl->pipeNameW,
            true,
            options.restrictToCurrentUser ? impl->secAttrs.get() : nullptr,
            err);
        if (impl->pendingPipe == INVALID_HANDLE_VALUE)
        {
            if (err == ERROR_ACCESS_DENIED || err == ERROR_PIPE_BUSY || err == ERROR_ALREADY_EXISTS)
            {
                return std::unexpected(makeError(
                    ErrorCode::EndpointInUse,
                    "Named Pipe endpoint already exists or is owned by another server",
                    err));
            }
            return std::unexpected(makeError(ErrorCode::IoError, "CreateNamedPipeW failed", err));
        }

        impl->listening = true;
        return LocalServer(std::move(impl));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory creating LocalServer"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

bool LocalServer::isListening() const noexcept
{
    return m_impl != nullptr && m_impl->listening;
}

const Endpoint& LocalServer::endpoint() const noexcept
{
    static const Endpoint kEmpty{};
    return (m_impl != nullptr) ? m_impl->endpoint : kEmpty;
}

void LocalServer::close() noexcept
{
    if (m_impl != nullptr) m_impl->close();
}

Result<LocalConnection> LocalServer::accept(
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) noexcept
{
    try
    {
        if (!isListening())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "LocalServer is not listening"));
        }
        if (stopToken.stop_requested())
        {
            return std::unexpected(makeError(ErrorCode::Cancelled, "Server accept cancelled"));
        }

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (true)
        {
            if (stopToken.stop_requested())
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "Server accept cancelled"));
            }

            if (m_impl->pendingPipe == INVALID_HANDLE_VALUE)
            {
                DWORD err = 0;
                m_impl->pendingPipe = createPipeInstance(
                    m_impl->pipeNameW,
                    false,
                    m_impl->options.restrictToCurrentUser ? m_impl->secAttrs.get() : nullptr,
                    err);
                if (m_impl->pendingPipe == INVALID_HANDLE_VALUE)
                {
                    return std::unexpected(makeError(ErrorCode::IoError, "CreateNamedPipeW (accept) failed", err));
                }
            }

            EventGuard ev;
            if (ev.h == nullptr)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "CreateEventW failed", GetLastError()));
            }
            OVERLAPPED ov{};
            ov.hEvent = ev.h;

            BOOL connected = ConnectNamedPipe(m_impl->pendingPipe, &ov);
            if (!connected)
            {
                const DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED)
                {
                    connected = TRUE;
                }
                else if (err == ERROR_NO_DATA)
                {
                    // A client connected and closed before ConnectNamedPipe ran: recycle pipe & keep listening!
                    CloseHandle(m_impl->pendingPipe);
                    m_impl->pendingPipe = INVALID_HANDLE_VALUE;
                    if (std::chrono::steady_clock::now() >= deadline)
                    {
                        return std::unexpected(makeError(ErrorCode::Timeout, "IPC accept timed out"));
                    }
                    continue;
                }
                else if (err == ERROR_IO_PENDING)
                {
                    DWORD dummy = 0;
                    if (auto wr = waitOverlapped(m_impl->pendingPipe, ov, dummy, deadline, stopToken); !wr)
                    {
                        if (wr.error().code == ErrorCode::PeerDisconnected)
                        {
                            CloseHandle(m_impl->pendingPipe);
                            m_impl->pendingPipe = INVALID_HANDLE_VALUE;
                            continue;
                        }
                        return std::unexpected(wr.error());
                    }
                    connected = TRUE;
                }
                else
                {
                    return std::unexpected(makeError(ErrorCode::IoError, "ConnectNamedPipe failed", err));
                }
            }

            if (connected)
            {
                break;
            }
        }

        HANDLE clientPipe   = m_impl->pendingPipe;
        m_impl->pendingPipe = INVALID_HANDLE_VALUE;

        // Immediately pre-create the next listening pipe instance so concurrent clients never hit ERROR_FILE_NOT_FOUND!
        DWORD nextErr = 0;
        m_impl->pendingPipe = createPipeInstance(
            m_impl->pipeNameW,
            false,
            m_impl->options.restrictToCurrentUser ? m_impl->secAttrs.get() : nullptr,
            nextErr);

        PeerIdentity peer = queryWinPipePeerIdentity(clientPipe, true);
        if (m_impl->options.restrictToCurrentUser)
        {
            const std::string mySid = Internal::currentUserPrincipal();
            if (!peer.verified || peer.userPrincipal != mySid)
            {
                DisconnectNamedPipe(clientPipe);
                CloseHandle(clientPipe);
                return std::unexpected(makeError(
                    ErrorCode::UntrustedPeer,
                    "Rejected IPC client whose verified user SID does not match current user"));
            }
        }

        auto connImpl = std::make_unique<LocalConnection::Impl>();
        connImpl->handle        = clientPipe;
        connImpl->isServerSide  = true;
        connImpl->maxFrameBytes = m_impl->options.maxFrameBytes;
        connImpl->peer          = std::move(peer);
        return LocalConnection(std::move(connImpl));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory accepting IPC connection"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

// ---------------------------------------------------------------------------
// LocalClient
// ---------------------------------------------------------------------------
Result<LocalConnection> LocalClient::connect(
    const Endpoint& endpoint,
    const ConnectOptions& options,
    std::stop_token stopToken) noexcept
{
    try
    {
        if (endpoint.nativeAddress.empty())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "Client endpoint address is empty"));
        }

        const std::wstring pipeNameW = Internal::utf8ToWide(endpoint.nativeAddress);
        const auto         deadline  = std::chrono::steady_clock::now() + options.timeout;

        HANDLE hPipe = INVALID_HANDLE_VALUE;
        while (true)
        {
            if (stopToken.stop_requested())
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "IPC connect cancelled"));
            }

            // SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION prevents server token impersonation!
            hPipe = CreateFileW(
                pipeNameW.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                nullptr);
            if (hPipe != INVALID_HANDLE_VALUE)
            {
                break;
            }

            const DWORD err = GetLastError();
            if (err == ERROR_ACCESS_DENIED)
            {
                return std::unexpected(makeError(ErrorCode::AccessDenied, "Access denied connecting to Named Pipe", err));
            }

            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline)
            {
                if (err == ERROR_FILE_NOT_FOUND)
                {
                    return std::unexpected(makeError(ErrorCode::ConnectionRefused, "IPC server endpoint not found", err));
                }
                return std::unexpected(makeError(ErrorCode::Timeout, "Timed out connecting to Named Pipe", err));
            }

            const auto remMs = static_cast<DWORD>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            if (err == ERROR_PIPE_BUSY)
            {
                WaitNamedPipeW(pipeNameW.c_str(), std::min<DWORD>(remMs, kWaitSliceMs));
            }
            else if (err == ERROR_FILE_NOT_FOUND)
            {
                Sleep(std::min<DWORD>(remMs, 25u));
            }
            else
            {
                return std::unexpected(makeError(ErrorCode::ConnectionRefused, "CreateFileW on Named Pipe failed", err));
            }
        }

        auto connImpl = std::make_unique<LocalConnection::Impl>();
        connImpl->handle        = hPipe;
        connImpl->isServerSide  = false;
        connImpl->maxFrameBytes = options.maxFrameBytes;
        connImpl->peer          = queryWinPipePeerIdentity(hPipe, false);
        return LocalConnection(std::move(connImpl));
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(makeError(ErrorCode::OutOfMemory, "Out of memory connecting LocalClient"));
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

} // namespace Hes::IPC::Transport

#endif // _WIN32
