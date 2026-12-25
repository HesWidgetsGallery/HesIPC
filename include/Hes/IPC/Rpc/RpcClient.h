#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>
#include <Hes/IPC/Rpc/JsonRpc.h>
#include <Hes/IPC/Transport/Endpoint.h>
#include <Hes/IPC/Transport/FrameCodec.h>

#if HES_IPC_HAS_RPC

#include <chrono>
#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>

namespace Hes::IPC::Rpc
{

struct RpcCallOptions
{
    std::chrono::milliseconds connectTimeout{std::chrono::milliseconds{2500}};
    std::chrono::milliseconds ioTimeout{std::chrono::milliseconds{5000}};
    std::uint32_t             maxFrameBytes{Transport::kDefaultMaxFrameBytes};
    std::uint32_t             protocolMajor{kDefaultProtocolMajor};
    std::uint32_t             protocolMinor{kDefaultProtocolMinor};
};

class HES_IPC_API RpcClient
{
public:
    // Sends a single structured JSON-RPC 2.0 request over local IPC and awaits the response.
    [[nodiscard]] static Result<RpcResponse> call(
        const Transport::Endpoint& endpoint,
        const RpcRequest& request,
        const RpcCallOptions& options = {},
        std::stop_token stopToken = {}) noexcept;

    // Convenience helper constructing RpcRequest with auto-generated requestId.
    [[nodiscard]] static Result<RpcResponse> callMethod(
        const Transport::Endpoint& endpoint,
        std::string_view method,
        std::string_view paramsJson = "{}",
        const RpcCallOptions& options = {},
        std::stop_token stopToken = {}) noexcept;
};

} // namespace Hes::IPC::Rpc

#endif // HES_IPC_HAS_RPC
