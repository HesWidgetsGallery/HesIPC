#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>

#if HES_IPC_HAS_RPC

#include <cstdint>
#include <string>
#include <string_view>

namespace Hes::IPC::Rpc
{

inline constexpr std::uint32_t kDefaultProtocolMajor = 1u;
inline constexpr std::uint32_t kDefaultProtocolMinor = 0u;

// Standard JSON-RPC 2.0 error codes + HesIPC structured error extensions
inline constexpr std::int32_t kRpcErrParseError      = -32700;
inline constexpr std::int32_t kRpcErrInvalidRequest  = -32600;
inline constexpr std::int32_t kRpcErrMethodNotFound  = -32601;
inline constexpr std::int32_t kRpcErrInvalidParams   = -32602;
inline constexpr std::int32_t kRpcErrInternalError   = -32603;
inline constexpr std::int32_t kRpcErrVersionMismatch = -32001;
inline constexpr std::int32_t kRpcErrUnauthorized    = -32002;

struct RpcError
{
    std::int32_t code{0};
    std::string  errorKey;
    std::string  message;
    std::string  dataJson; // Optional raw JSON object/value
};

struct RpcRequest
{
    std::uint32_t protocolMajor{kDefaultProtocolMajor};
    std::uint32_t protocolMinor{kDefaultProtocolMinor};
    std::string   requestId;
    std::string   method;
    std::string   paramsJson{"{}"}; // Raw UTF-8 JSON (validated on encode/decode)
};

struct RpcResponse
{
    std::uint32_t protocolMajor{kDefaultProtocolMajor};
    std::uint32_t protocolMinor{kDefaultProtocolMinor};
    std::string   requestId;
    bool          ok{true};
    std::string   resultJson{"{}"}; // Raw UTF-8 JSON when ok == true
    RpcError      error{};          // Populated when ok == false
};

[[nodiscard]] HES_IPC_API Result<std::string> serializeRpcRequest(const RpcRequest& request) noexcept;
[[nodiscard]] HES_IPC_API Result<RpcRequest>  parseRpcRequest(std::string_view jsonText) noexcept;
[[nodiscard]] HES_IPC_API Result<std::string> serializeRpcResponse(const RpcResponse& response) noexcept;
[[nodiscard]] HES_IPC_API Result<RpcResponse> parseRpcResponse(std::string_view jsonText) noexcept;

} // namespace Hes::IPC::Rpc

#endif // HES_IPC_HAS_RPC
