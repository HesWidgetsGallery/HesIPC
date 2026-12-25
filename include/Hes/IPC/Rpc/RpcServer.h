#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>
#include <Hes/IPC/Rpc/JsonRpc.h>
#include <Hes/IPC/Transport/Endpoint.h>
#include <Hes/IPC/Transport/LocalTransport.h>

#if HES_IPC_HAS_RPC

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>

namespace Hes::IPC::Rpc
{

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_PUSH

struct RpcContext
{
    Transport::PeerIdentity peer;
    std::string             requestId;
    std::uint32_t           clientProtocolMajor{kDefaultProtocolMajor};
    std::uint32_t           clientProtocolMinor{kDefaultProtocolMinor};
};

// Handler returns RpcResponse (either ok=true with resultJson, or ok=false with RpcError).
using RpcMethodHandler = std::function<RpcResponse(const RpcRequest&, const RpcContext&)>;

// Optional peer authorization filter invoked BEFORE dispatching any RPC method.
using PeerAuthorizer = std::function<bool(const Transport::PeerIdentity&)>;

struct RpcServerOptions
{
    Transport::ServerOptions  transport{};
    std::uint32_t             protocolMajor{kDefaultProtocolMajor};
    std::uint32_t             protocolMinor{kDefaultProtocolMinor};
    std::chrono::milliseconds ioTimeout{std::chrono::milliseconds{5000}};
    std::chrono::milliseconds idleExitTimeout{std::chrono::milliseconds{0}}; // 0 = no idle auto-exit
    std::size_t               maxConcurrentHandlers{8};
    PeerAuthorizer            peerAuthorizer; // Optional extra caller policy (e.g. executable path allowlist)
};

// Multi-client framed JSON-RPC 2.0 server with protocol version gate, peer identity forwarding,
// bounded frame size, idle exit timeout, and cooperative std::stop_token shutdown.
class HES_IPC_API RpcServer
{
public:
    RpcServer() noexcept;
    ~RpcServer() noexcept;
    RpcServer(RpcServer&&) noexcept;
    RpcServer& operator=(RpcServer&&) noexcept;
    RpcServer(const RpcServer&)            = delete;
    RpcServer& operator=(const RpcServer&) = delete;

    [[nodiscard]] static Result<RpcServer> create(
        const Transport::Endpoint& endpoint,
        RpcServerOptions options = {}) noexcept;

    void registerMethod(std::string_view method, RpcMethodHandler handler);
    void setFallbackHandler(RpcMethodHandler handler);

    // Runs blocking accept/dispatch loop until stopToken fires, requestShutdown() is called,
    // or idleExitTimeout elapses without client activity.
    [[nodiscard]] Result<void> run(std::stop_token stopToken = {}) noexcept;

    void requestShutdown() noexcept;
    [[nodiscard]] const Transport::Endpoint& endpoint() const noexcept;

    struct Impl;

private:
    explicit RpcServer(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_impl;
};

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_POP

} // namespace Hes::IPC::Rpc

#endif // HES_IPC_HAS_RPC
