#include <Hes/IPC/Rpc/RpcClient.h>

#if HES_IPC_HAS_RPC

#include <Hes/IPC/Transport/LocalTransport.h>

#include <atomic>
#include <string>

namespace Hes::IPC::Rpc
{

namespace
{
std::atomic<std::uint64_t> g_requestSeq{1};

std::string nextRequestId()
{
    const std::uint64_t seq = g_requestSeq.fetch_add(1, std::memory_order_relaxed);
    return "req-" + std::to_string(seq);
}
} // namespace

Result<RpcResponse> RpcClient::call(
    const Transport::Endpoint& endpoint,
    const RpcRequest& request,
    const RpcCallOptions& options,
    std::stop_token stopToken) noexcept
{
    try
    {
        if (stopToken.stop_requested())
        {
            return makeUnexpected(ErrorCode::Cancelled, "RPC call cancelled before connect");
        }

        RpcRequest effectiveReq = request;
        if (effectiveReq.requestId.empty())
        {
            effectiveReq.requestId = nextRequestId();
        }

        auto wireReq = serializeRpcRequest(effectiveReq);
        if (!wireReq)
        {
            return std::unexpected(wireReq.error());
        }

        Transport::ConnectOptions connOpts;
        connOpts.timeout       = options.connectTimeout;
        connOpts.maxFrameBytes = options.maxFrameBytes;

        auto connRes = Transport::LocalClient::connect(endpoint, connOpts, stopToken);
        if (!connRes)
        {
            return std::unexpected(connRes.error());
        }

        auto sendRes = connRes->sendTextFrame(*wireReq, options.ioTimeout, stopToken);
        if (!sendRes)
        {
            return std::unexpected(sendRes.error());
        }

        auto recvRes = connRes->receiveTextFrame(options.ioTimeout, stopToken);
        if (!recvRes)
        {
            return std::unexpected(recvRes.error());
        }

        return parseRpcResponse(*recvRes);
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::IoError, "Unexpected exception during RpcClient::call");
    }
}

Result<RpcResponse> RpcClient::callMethod(
    const Transport::Endpoint& endpoint,
    std::string_view method,
    std::string_view paramsJson,
    const RpcCallOptions& options,
    std::stop_token stopToken) noexcept
{
    try
    {
        RpcRequest req;
        req.protocolMajor = options.protocolMajor;
        req.protocolMinor = options.protocolMinor;
        req.requestId     = nextRequestId();
        req.method        = std::string(method);
        req.paramsJson    = paramsJson.empty() ? std::string("{}") : std::string(paramsJson);
        return call(endpoint, req, options, stopToken);
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to construct RpcRequest");
    }
}

} // namespace Hes::IPC::Rpc

#endif // HES_IPC_HAS_RPC
