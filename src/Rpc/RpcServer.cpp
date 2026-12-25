#include <Hes/IPC/Rpc/RpcServer.h>

#if HES_IPC_HAS_RPC

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Hes::IPC::Rpc
{

namespace
{
struct WorkerSlot
{
    std::thread                        thread;
    std::shared_ptr<std::atomic<bool>> completed;
};

RpcResponse makeErrorResponse(
    std::uint32_t major,
    std::uint32_t minor,
    std::string requestId,
    std::int32_t code,
    std::string errorKey,
    std::string message)
{
    RpcResponse resp;
    resp.protocolMajor  = major;
    resp.protocolMinor  = minor;
    resp.requestId      = std::move(requestId);
    resp.ok             = false;
    resp.resultJson.clear();
    resp.error.code     = code;
    resp.error.errorKey = std::move(errorKey);
    resp.error.message  = std::move(message);
    return resp;
}
} // namespace

struct RpcServer::Impl
{
    Transport::LocalServer server;
    RpcServerOptions       options;

    mutable std::mutex                                 handlersMutex;
    std::unordered_map<std::string, RpcMethodHandler>  handlers;
    RpcMethodHandler                                   fallbackHandler;

    std::atomic<bool> shutdownRequested{false};

    std::mutex                           workersMutex;
    std::condition_variable              workersCv;
    std::size_t                          activeWorkers{0};
    std::chrono::steady_clock::time_point lastActivity{std::chrono::steady_clock::now()};
    std::vector<WorkerSlot>              workers;

    void touchActivity() noexcept
    {
        std::lock_guard<std::mutex> lock(workersMutex);
        lastActivity = std::chrono::steady_clock::now();
    }

    void reapFinishedWorkers()
    {
        std::vector<std::thread> toJoin;
        {
            std::lock_guard<std::mutex> lock(workersMutex);
            auto it = workers.begin();
            while (it != workers.end())
            {
                if (it->completed && it->completed->load(std::memory_order_acquire))
                {
                    if (it->thread.joinable())
                    {
                        toJoin.push_back(std::move(it->thread));
                    }
                    it = workers.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }
        for (auto& t : toJoin)
        {
            t.join();
        }
    }

    void joinAllWorkers() noexcept
    {
        std::vector<std::thread> toJoin;
        {
            std::lock_guard<std::mutex> lock(workersMutex);
            for (auto& slot : workers)
            {
                if (slot.thread.joinable())
                {
                    toJoin.push_back(std::move(slot.thread));
                }
            }
            workers.clear();
        }
        for (auto& t : toJoin)
        {
            if (t.joinable())
            {
                t.join();
            }
        }
    }

    RpcMethodHandler findHandler(const std::string& method) const
    {
        std::lock_guard<std::mutex> lock(handlersMutex);
        if (const auto it = handlers.find(method); it != handlers.end())
        {
            return it->second;
        }
        return fallbackHandler;
    }

    void handleConnection(Transport::LocalConnection conn, std::stop_token stopToken)
    {
        const Transport::PeerIdentity peer = conn.peerIdentity();

        while (!shutdownRequested.load(std::memory_order_acquire) && !stopToken.stop_requested())
        {
            auto frameRes = conn.receiveTextFrame(options.ioTimeout, stopToken);
            if (!frameRes)
            {
                // Normal peer EOF / disconnect or timeout ends the connection session cleanly.
                break;
            }

            touchActivity();

            auto reqRes = parseRpcRequest(*frameRes);
            if (!reqRes)
            {
                const auto errResp = makeErrorResponse(
                    options.protocolMajor,
                    options.protocolMinor,
                    {},
                    kRpcErrParseError,
                    "ParseError",
                    reqRes.error().message);
                if (auto wire = serializeRpcResponse(errResp))
                {
                    (void)conn.sendTextFrame(*wire, options.ioTimeout, stopToken);
                }
                break;
            }

            // Enforce PeerAuthorizer BEFORE dispatching any RPC method.
            if (options.peerAuthorizer)
            {
                bool authorized = false;
                try
                {
                    authorized = options.peerAuthorizer(peer);
                }
                catch (...)
                {
                    authorized = false;
                }

                if (!authorized)
                {
                    const auto errResp = makeErrorResponse(
                        options.protocolMajor,
                        options.protocolMinor,
                        reqRes->requestId,
                        kRpcErrUnauthorized,
                        "Unauthorized",
                        "Caller peer identity rejected by RpcServer PeerAuthorizer");
                    if (auto wire = serializeRpcResponse(errResp))
                    {
                        (void)conn.sendTextFrame(*wire, options.ioTimeout, stopToken);
                    }
                    break;
                }
            }

            // Enforce major protocol version compatibility.
            if (reqRes->protocolMajor != options.protocolMajor)
            {
                const auto errResp = makeErrorResponse(
                    options.protocolMajor,
                    options.protocolMinor,
                    reqRes->requestId,
                    kRpcErrVersionMismatch,
                    "ProtocolVersionMismatch",
                    "Incompatible RPC protocolMajor: client=" + std::to_string(reqRes->protocolMajor) +
                        " server=" + std::to_string(options.protocolMajor));
                if (auto wire = serializeRpcResponse(errResp))
                {
                    (void)conn.sendTextFrame(*wire, options.ioTimeout, stopToken);
                }
                continue;
            }

            const RpcMethodHandler handler = findHandler(reqRes->method);
            RpcResponse resp;
            if (!handler)
            {
                resp = makeErrorResponse(
                    options.protocolMajor,
                    options.protocolMinor,
                    reqRes->requestId,
                    kRpcErrMethodNotFound,
                    "MethodNotFound",
                    "Unknown RPC method: " + reqRes->method);
            }
            else
            {
                RpcContext ctx;
                ctx.peer                = peer;
                ctx.requestId           = reqRes->requestId;
                ctx.clientProtocolMajor = reqRes->protocolMajor;
                ctx.clientProtocolMinor = reqRes->protocolMinor;

                try
                {
                    resp = handler(*reqRes, ctx);
                    resp.protocolMajor = options.protocolMajor;
                    resp.protocolMinor = options.protocolMinor;
                    if (resp.requestId.empty())
                    {
                        resp.requestId = reqRes->requestId;
                    }
                }
                catch (const std::exception& ex)
                {
                    resp = makeErrorResponse(
                        options.protocolMajor,
                        options.protocolMinor,
                        reqRes->requestId,
                        kRpcErrInternalError,
                        "InternalError",
                        ex.what());
                }
                catch (...)
                {
                    resp = makeErrorResponse(
                        options.protocolMajor,
                        options.protocolMinor,
                        reqRes->requestId,
                        kRpcErrInternalError,
                        "InternalError",
                        "Unhandled exception inside RPC method handler");
                }
            }

            auto wireResp = serializeRpcResponse(resp);
            if (!wireResp)
            {
                const auto fallbackErr = makeErrorResponse(
                    options.protocolMajor,
                    options.protocolMinor,
                    reqRes->requestId,
                    kRpcErrInternalError,
                    "InvalidResponseJson",
                    wireResp.error().message);
                wireResp = serializeRpcResponse(fallbackErr);
            }

            if (wireResp)
            {
                auto sendRes = conn.sendTextFrame(*wireResp, options.ioTimeout, stopToken);
                if (!sendRes)
                {
                    break;
                }
            }

            touchActivity();
        }

        conn.close();
    }
};

RpcServer::RpcServer() noexcept = default;

RpcServer::RpcServer(std::unique_ptr<Impl> impl) noexcept
    : m_impl(std::move(impl))
{
}

RpcServer::~RpcServer() noexcept
{
    if (m_impl)
    {
        m_impl->shutdownRequested.store(true, std::memory_order_release);
        m_impl->server.close();
        m_impl->workersCv.notify_all();
        m_impl->joinAllWorkers();
    }
}

RpcServer::RpcServer(RpcServer&&) noexcept            = default;
RpcServer& RpcServer::operator=(RpcServer&&) noexcept = default;

Result<RpcServer> RpcServer::create(
    const Transport::Endpoint& endpoint,
    RpcServerOptions options) noexcept
{
    try
    {
        auto serverRes = Transport::LocalServer::listen(endpoint, options.transport);
        if (!serverRes)
        {
            return std::unexpected(serverRes.error());
        }

        auto impl = std::make_unique<Impl>();
        impl->server  = std::move(*serverRes);
        impl->options = std::move(options);
        if (impl->options.maxConcurrentHandlers == 0)
        {
            impl->options.maxConcurrentHandlers = 1;
        }
        impl->lastActivity = std::chrono::steady_clock::now();
        return RpcServer(std::move(impl));
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to allocate RpcServer");
    }
}

void RpcServer::registerMethod(std::string_view method, RpcMethodHandler handler)
{
    if (!m_impl || method.empty())
    {
        return;
    }
    std::lock_guard<std::mutex> lock(m_impl->handlersMutex);
    m_impl->handlers[std::string(method)] = std::move(handler);
}

void RpcServer::setFallbackHandler(RpcMethodHandler handler)
{
    if (!m_impl)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(m_impl->handlersMutex);
    m_impl->fallbackHandler = std::move(handler);
}

Result<void> RpcServer::run(std::stop_token stopToken) noexcept
{
    if (!m_impl || !m_impl->server.isListening())
    {
        return makeUnexpected(ErrorCode::InvalidArgument, "RpcServer is not initialized or listening");
    }

    try
    {
        m_impl->shutdownRequested.store(false, std::memory_order_release);
        m_impl->touchActivity();

        // Wake any slot waiters promptly when external stopToken triggers.
        std::stop_callback onStop(stopToken, [impl = m_impl.get()]() noexcept {
            impl->shutdownRequested.store(true, std::memory_order_release);
            impl->workersCv.notify_all();
        });

        constexpr auto kAcceptPollSlice = std::chrono::milliseconds{40};

        while (!m_impl->shutdownRequested.load(std::memory_order_acquire) && !stopToken.stop_requested())
        {
            m_impl->reapFinishedWorkers();

            std::chrono::milliseconds acceptTimeout = kAcceptPollSlice;
            if (m_impl->options.idleExitTimeout.count() > 0)
            {
                std::lock_guard<std::mutex> lock(m_impl->workersMutex);
                if (m_impl->activeWorkers == 0)
                {
                    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - m_impl->lastActivity);
                    if (elapsed >= m_impl->options.idleExitTimeout)
                    {
                        break;
                    }
                    const auto remaining = m_impl->options.idleExitTimeout - elapsed;
                    acceptTimeout        = (std::min)(acceptTimeout, remaining);
                }
            }

            auto connRes = m_impl->server.accept(acceptTimeout, stopToken);
            if (!connRes)
            {
                if (connRes.error().code == ErrorCode::Timeout)
                {
                    continue;
                }
                if (connRes.error().code == ErrorCode::Cancelled ||
                    m_impl->shutdownRequested.load(std::memory_order_acquire) ||
                    stopToken.stop_requested())
                {
                    break;
                }
                m_impl->joinAllWorkers();
                return std::unexpected(connRes.error());
            }

            // Respect bounded concurrency before spawning a worker thread.
            {
                std::unique_lock<std::mutex> lock(m_impl->workersMutex);
                m_impl->workersCv.wait(lock, [this, &stopToken]() {
                    return m_impl->activeWorkers < m_impl->options.maxConcurrentHandlers ||
                           m_impl->shutdownRequested.load(std::memory_order_acquire) ||
                           stopToken.stop_requested();
                });

                if (m_impl->shutdownRequested.load(std::memory_order_acquire) || stopToken.stop_requested())
                {
                    connRes->close();
                    break;
                }

                ++m_impl->activeWorkers;
                m_impl->lastActivity = std::chrono::steady_clock::now();

                auto completed = std::make_shared<std::atomic<bool>>(false);
                auto conn      = std::move(*connRes);

                WorkerSlot slot;
                slot.completed = completed;
                slot.thread    = std::thread(
                    [impl = m_impl.get(), conn = std::move(conn), stopToken, completed]() mutable {
                        impl->handleConnection(std::move(conn), stopToken);
                        completed->store(true, std::memory_order_release);
                        {
                            std::lock_guard<std::mutex> wlock(impl->workersMutex);
                            if (impl->activeWorkers > 0)
                            {
                                --impl->activeWorkers;
                            }
                            impl->lastActivity = std::chrono::steady_clock::now();
                        }
                        impl->workersCv.notify_all();
                    });
                m_impl->workers.push_back(std::move(slot));
            }
        }

        m_impl->joinAllWorkers();
        return {};
    }
    catch (...)
    {
        m_impl->joinAllWorkers();
        return makeUnexpected(ErrorCode::IoError, "Unexpected exception in RpcServer::run");
    }
}

void RpcServer::requestShutdown() noexcept
{
    if (m_impl)
    {
        m_impl->shutdownRequested.store(true, std::memory_order_release);
        m_impl->workersCv.notify_all();
    }
}

const Transport::Endpoint& RpcServer::endpoint() const noexcept
{
    static const Transport::Endpoint kEmptyEndpoint{};
    return m_impl ? m_impl->server.endpoint() : kEmptyEndpoint;
}

} // namespace Hes::IPC::Rpc

#endif // HES_IPC_HAS_RPC
