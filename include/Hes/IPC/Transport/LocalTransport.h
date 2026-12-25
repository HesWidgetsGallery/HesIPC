#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>
#include <Hes/IPC/Transport/Endpoint.h>
#include <Hes/IPC/Transport/FrameCodec.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace Hes::IPC::Transport
{

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_PUSH

struct ServerOptions
{
    std::uint32_t maxFrameBytes{kDefaultMaxFrameBytes};
    bool          restrictToCurrentUser{true}; // Enforces explicit current-user SID DACL / 0600 socket mode
    bool          unlinkStaleUnixSocket{true}; // Safely probes & cleans stale UDS file before bind
};

struct ConnectOptions
{
    std::chrono::milliseconds timeout{std::chrono::milliseconds{2500}};
    std::uint32_t             maxFrameBytes{kDefaultMaxFrameBytes};
};

// Move-only bidirectional framed local IPC connection (Named Pipe / Unix Domain Socket).
class HES_IPC_API LocalConnection
{
public:
    LocalConnection() noexcept;
    ~LocalConnection() noexcept;
    LocalConnection(LocalConnection&&) noexcept;
    LocalConnection& operator=(LocalConnection&&) noexcept;
    LocalConnection(const LocalConnection&)            = delete;
    LocalConnection& operator=(const LocalConnection&) = delete;

    [[nodiscard]] bool isOpen() const noexcept;
    void               close() noexcept;

    [[nodiscard]] PeerIdentity peerIdentity() const noexcept;

    [[nodiscard]] Result<void> sendFrame(
        std::span<const std::byte> payload,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{5000},
        std::stop_token stopToken = {}) noexcept;

    [[nodiscard]] Result<void> sendTextFrame(
        std::string_view utf8Text,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{5000},
        std::stop_token stopToken = {}) noexcept;

    [[nodiscard]] Result<std::vector<std::byte>> receiveFrame(
        std::chrono::milliseconds timeout = std::chrono::milliseconds{5000},
        std::stop_token stopToken = {}) noexcept;

    [[nodiscard]] Result<std::string> receiveTextFrame(
        std::chrono::milliseconds timeout = std::chrono::milliseconds{5000},
        std::stop_token stopToken = {}) noexcept;

    struct Impl;

private:
    friend class LocalServer;
    friend class LocalClient;
    explicit LocalConnection(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_impl;
};

// Move-only local IPC server accepting connections with explicit DACL / 0600 security and peer verification.
class HES_IPC_API LocalServer
{
public:
    LocalServer() noexcept;
    ~LocalServer() noexcept;
    LocalServer(LocalServer&&) noexcept;
    LocalServer& operator=(LocalServer&&) noexcept;
    LocalServer(const LocalServer&)            = delete;
    LocalServer& operator=(const LocalServer&) = delete;

    [[nodiscard]] static Result<LocalServer> listen(
        const Endpoint& endpoint,
        const ServerOptions& options = {}) noexcept;

    [[nodiscard]] bool            isListening() const noexcept;
    [[nodiscard]] const Endpoint& endpoint() const noexcept;
    void                          close() noexcept;

    // Accepts a single client connection with bounded timeout & stop_token cancellation.
    // Returns ErrorCode::Timeout if no client connects within `timeout`, ErrorCode::Cancelled if stopToken fires.
    [[nodiscard]] Result<LocalConnection> accept(
        std::chrono::milliseconds timeout = std::chrono::milliseconds{5000},
        std::stop_token stopToken = {}) noexcept;

    struct Impl;

private:
    explicit LocalServer(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_impl;
};

class HES_IPC_API LocalClient
{
public:
    [[nodiscard]] static Result<LocalConnection> connect(
        const Endpoint& endpoint,
        const ConnectOptions& options = {},
        std::stop_token stopToken = {}) noexcept;
};

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_POP

} // namespace Hes::IPC::Transport
