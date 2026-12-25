#include <Hes/IPC/Transport/LocalTransport.h>

#ifndef _WIN32

#include "Internal/PlatformSecurity.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace Hes::IPC::Transport
{
namespace
{

constexpr int kPollSliceMs = 50;

void configureSocketFlags(int fd) noexcept
{
    const int fl = ::fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    const int fdfl = ::fcntl(fd, F_GETFD, 0);
    if (fdfl >= 0) (void)::fcntl(fd, F_SETFD, fdfl | FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    const int one = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

Result<void> waitFd(
    int fd,
    short events,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    while (true)
    {
        if (stopToken.stop_requested())
        {
            return std::unexpected(makeError(ErrorCode::Cancelled, "IPC operation cancelled"));
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
        {
            return std::unexpected(makeError(ErrorCode::Timeout, "IPC operation timed out"));
        }

        const auto remMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const int slice = std::max(1, std::min(remMs, kPollSliceMs));

        struct pollfd pfd{};
        pfd.fd     = fd;
        pfd.events = events;
        const int r = ::poll(&pfd, 1, slice);
        if (r > 0)
        {
            if ((pfd.revents & POLLNVAL) != 0)
            {
                return std::unexpected(makeError(ErrorCode::PeerDisconnected, "Invalid socket descriptor"));
            }
            return {};
        }
        if (r < 0 && errno != EINTR)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "poll failed", errno));
        }
    }
}

Result<void> readExactPosix(
    int fd,
    void* dst,
    std::size_t len,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    auto*       out  = static_cast<std::uint8_t*>(dst);
    std::size_t done = 0;
    while (done < len)
    {
        const ssize_t n = ::recv(fd, out + done, len - done, 0);
        if (n > 0)
        {
            done += static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0)
        {
            return std::unexpected(makeError(ErrorCode::PeerDisconnected, "IPC peer closed connection"));
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            if (auto wr = waitFd(fd, POLLIN, deadline, stopToken); !wr) return std::unexpected(wr.error());
            continue;
        }
        return std::unexpected(makeError(ErrorCode::ConnectionReset, "recv failed", errno));
    }
    return {};
}

Result<void> writeExactPosix(
    int fd,
    const void* src,
    std::size_t len,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    const auto* in   = static_cast<const std::uint8_t*>(src);
    std::size_t done = 0;
#ifdef MSG_NOSIGNAL
    constexpr int kSendFlags = MSG_NOSIGNAL;
#else
    constexpr int kSendFlags = 0;
#endif
    while (done < len)
    {
        const ssize_t n = ::send(fd, in + done, len - done, kSendFlags);
        if (n > 0)
        {
            done += static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0)
        {
            return std::unexpected(makeError(ErrorCode::PeerDisconnected, "Zero-byte send on Unix socket"));
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            if (auto wr = waitFd(fd, POLLOUT, deadline, stopToken); !wr) return std::unexpected(wr.error());
            continue;
        }
        if (errno == EPIPE || errno == ECONNRESET)
        {
            return std::unexpected(makeError(ErrorCode::PeerDisconnected, "IPC peer disconnected during send", errno));
        }
        return std::unexpected(makeError(ErrorCode::ConnectionReset, "send failed", errno));
    }
    return {};
}

PeerIdentity queryPosixSocketPeerIdentity(int fd) noexcept
{
    PeerIdentity id{};
#if defined(__linux__)
    struct ucred cred{};
    socklen_t    len = sizeof(cred);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0)
    {
        id.processId     = static_cast<std::uint32_t>(cred.pid);
        id.userPrincipal = std::to_string(static_cast<unsigned long>(cred.uid));
        id.verified      = true;
    }
#elif defined(__APPLE__)
    uid_t euid = 0;
    gid_t egid = 0;
    if (::getpeereid(fd, &euid, &egid) == 0)
    {
        id.userPrincipal = std::to_string(static_cast<unsigned long>(euid));
        id.verified      = true;
    }
    pid_t     peerPid = 0;
    socklen_t pidLen  = sizeof(peerPid);
    if (::getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &peerPid, &pidLen) == 0 && peerPid > 0)
    {
        id.processId = static_cast<std::uint32_t>(peerPid);
    }
#endif
    if (id.processId != 0)
    {
        if (auto raw = Internal::queryRawProcessInfo(id.processId); raw.has_value())
        {
            id.processCreateTime100ns = raw->createTime100ns;
            id.executablePath         = std::move(raw->executablePath);
            if (id.userPrincipal.empty()) id.userPrincipal = std::move(raw->userPrincipal);
        }
    }
    return id;
}

bool makeUnixAddr(std::string_view path, struct sockaddr_un& addr) noexcept
{
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(addr.sun_path))
    {
        return false;
    }
    std::memcpy(addr.sun_path, path.data(), path.size());
    addr.sun_path[path.size()] = '\0';
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// LocalConnection
// ---------------------------------------------------------------------------
struct LocalConnection::Impl
{
    int           fd{-1};
    std::uint32_t maxFrameBytes{kDefaultMaxFrameBytes};
    PeerIdentity  peer{};

    ~Impl() noexcept { close(); }

    void close() noexcept
    {
        if (fd >= 0)
        {
            ::close(fd);
            fd = -1;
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
    return m_impl != nullptr && m_impl->fd >= 0;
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
        if (payload.size() <= 64u * 1024u)
        {
            std::vector<std::byte> combined(kFrameHeaderBytes + payload.size());
            std::memcpy(combined.data(), hdr->data(), kFrameHeaderBytes);
            std::memcpy(combined.data() + kFrameHeaderBytes, payload.data(), payload.size());
            return writeExactPosix(m_impl->fd, combined.data(), combined.size(), deadline, stopToken);
        }

        if (auto r = writeExactPosix(m_impl->fd, hdr->data(), hdr->size(), deadline, stopToken); !r)
        {
            return std::unexpected(r.error());
        }
        return writeExactPosix(m_impl->fd, payload.data(), payload.size(), deadline, stopToken);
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
        if (auto r = readExactPosix(m_impl->fd, hdr.data(), hdr.size(), deadline, stopToken); !r)
        {
            return std::unexpected(r.error());
        }

        auto lenRes = decodeFrameLength(hdr, m_impl->maxFrameBytes);
        if (!lenRes) return std::unexpected(lenRes.error());

        std::vector<std::byte> payload(*lenRes);
        if (auto r = readExactPosix(m_impl->fd, payload.data(), payload.size(), deadline, stopToken); !r)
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
    Endpoint      endpoint;
    ServerOptions options{};
    int           listenFd{-1};
    bool          boundPath{false};

    ~Impl() noexcept { close(); }

    void close() noexcept
    {
        if (listenFd >= 0)
        {
            ::close(listenFd);
            listenFd = -1;
        }
        if (boundPath && !endpoint.nativeAddress.empty())
        {
            ::unlink(endpoint.nativeAddress.c_str());
            boundPath = false;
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
        struct sockaddr_un addr{};
        if (!makeUnixAddr(endpoint.nativeAddress, addr))
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "Invalid Unix domain socket path"));
        }

        // Safely detect live server vs stale socket file
        struct stat st{};
        if (::lstat(endpoint.nativeAddress.c_str(), &st) == 0)
        {
            if (!S_ISSOCK(st.st_mode))
            {
                return std::unexpected(makeError(
                    ErrorCode::EndpointInUse,
                    "Path already exists and is not a Unix domain socket"));
            }

            // Probe connect to see if a live server is actively listening
            const int probe = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (probe >= 0)
            {
                configureSocketFlags(probe);
                const int cr = ::connect(probe, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
                const int ce = errno;
                ::close(probe);
                if (cr == 0 || ce == EINPROGRESS || ce == EAGAIN || ce == EISCONN)
                {
                    return std::unexpected(makeError(
                        ErrorCode::EndpointInUse,
                        "Unix domain socket is actively owned by another running server"));
                }
            }

            if (!options.unlinkStaleUnixSocket)
            {
                return std::unexpected(makeError(ErrorCode::EndpointInUse, "Stale Unix socket exists"));
            }
            if (::unlink(endpoint.nativeAddress.c_str()) != 0)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "Failed to unlink stale Unix socket", errno));
            }
        }

        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0)
        {
            return std::unexpected(makeError(ErrorCode::IoError, "socket(AF_UNIX) failed", errno));
        }
        configureSocketFlags(fd);

        if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0)
        {
            const int e = errno;
            ::close(fd);
            return std::unexpected(makeError(
                e == EADDRINUSE ? ErrorCode::EndpointInUse : ErrorCode::IoError,
                "bind(AF_UNIX) failed",
                e));
        }

        if (options.restrictToCurrentUser)
        {
            if (::chmod(endpoint.nativeAddress.c_str(), 0600) != 0)
            {
                const int e = errno;
                ::close(fd);
                ::unlink(endpoint.nativeAddress.c_str());
                return std::unexpected(makeError(ErrorCode::SecuritySetupFailed, "chmod(0600) on Unix socket failed", e));
            }
        }

        if (::listen(fd, 64) != 0)
        {
            const int e = errno;
            ::close(fd);
            ::unlink(endpoint.nativeAddress.c_str());
            return std::unexpected(makeError(ErrorCode::IoError, "listen(AF_UNIX) failed", e));
        }

        auto impl = std::make_unique<Impl>();
        impl->endpoint  = endpoint;
        impl->options   = options;
        impl->listenFd  = fd;
        impl->boundPath = true;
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
    return m_impl != nullptr && m_impl->listenFd >= 0;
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

        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (true)
        {
            if (stopToken.stop_requested())
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "Server accept cancelled"));
            }

            const int clientFd = ::accept(m_impl->listenFd, nullptr, nullptr);
            if (clientFd >= 0)
            {
                configureSocketFlags(clientFd);
                PeerIdentity peer = queryPosixSocketPeerIdentity(clientFd);
                if (m_impl->options.restrictToCurrentUser)
                {
                    const std::string myUid = Internal::currentUserPrincipal();
                    if (!peer.verified || peer.userPrincipal != myUid)
                    {
                        ::close(clientFd);
                        return std::unexpected(makeError(
                            ErrorCode::UntrustedPeer,
                            "Rejected IPC client whose verified UID does not match current user"));
                    }
                }

                auto connImpl = std::make_unique<LocalConnection::Impl>();
                connImpl->fd            = clientFd;
                connImpl->maxFrameBytes = m_impl->options.maxFrameBytes;
                connImpl->peer          = std::move(peer);
                return LocalConnection(std::move(connImpl));
            }

            if (errno == EINTR || errno == ECONNABORTED || errno == EPROTO) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                if (auto wr = waitFd(m_impl->listenFd, POLLIN, deadline, stopToken); !wr)
                {
                    return std::unexpected(wr.error());
                }
                continue;
            }
            return std::unexpected(makeError(ErrorCode::IoError, "accept(AF_UNIX) failed", errno));
        }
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
        struct sockaddr_un addr{};
        if (!makeUnixAddr(endpoint.nativeAddress, addr))
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "Invalid Unix domain socket path"));
        }

        const auto deadline = std::chrono::steady_clock::now() + options.timeout;
        while (true)
        {
            if (stopToken.stop_requested())
            {
                return std::unexpected(makeError(ErrorCode::Cancelled, "IPC connect cancelled"));
            }

            const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd < 0)
            {
                return std::unexpected(makeError(ErrorCode::IoError, "socket(AF_UNIX) failed", errno));
            }
            configureSocketFlags(fd);

            if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0)
            {
                auto connImpl = std::make_unique<LocalConnection::Impl>();
                connImpl->fd            = fd;
                connImpl->maxFrameBytes = options.maxFrameBytes;
                connImpl->peer          = queryPosixSocketPeerIdentity(fd);
                return LocalConnection(std::move(connImpl));
            }

            const int e = errno;
            if (e == EINPROGRESS)
            {
                if (auto wr = waitFd(fd, POLLOUT, deadline, stopToken); wr.has_value())
                {
                    int       soErr  = 0;
                    socklen_t errLen = sizeof(soErr);
                    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &errLen) == 0 && soErr == 0)
                    {
                        auto connImpl = std::make_unique<LocalConnection::Impl>();
                        connImpl->fd            = fd;
                        connImpl->maxFrameBytes = options.maxFrameBytes;
                        connImpl->peer          = queryPosixSocketPeerIdentity(fd);
                        return LocalConnection(std::move(connImpl));
                    }
                }
                else
                {
                    ::close(fd);
                    return std::unexpected(wr.error());
                }
            }
            ::close(fd);

            if (e == EACCES || e == EPERM)
            {
                return std::unexpected(makeError(ErrorCode::AccessDenied, "Permission denied connecting to Unix socket", e));
            }

            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline)
            {
                if (e == ENOENT || e == ECONNREFUSED)
                {
                    return std::unexpected(makeError(ErrorCode::ConnectionRefused, "Unix domain socket server unavailable", e));
                }
                return std::unexpected(makeError(ErrorCode::Timeout, "Timed out connecting to Unix domain socket", e));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{25});
        }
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

#endif // !_WIN32
