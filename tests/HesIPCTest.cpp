#include <Hes/IPC/IPC.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{

std::uint32_t testCurrentPid() noexcept
{
#ifdef _WIN32
    return static_cast<std::uint32_t>(::GetCurrentProcessId());
#else
    return static_cast<std::uint32_t>(::getpid());
#endif
}

std::string uniqueTag(std::string_view prefix)
{
    static std::atomic<std::uint64_t> s_seq{1};
    const auto nowTicks = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::string(prefix) + "_" + std::to_string(testCurrentPid()) + "_" +
           std::to_string(s_seq.fetch_add(1, std::memory_order_relaxed)) + "_" +
           std::to_string(static_cast<std::uint64_t>(nowTicks) & 0xFFFFFu);
}

std::vector<std::byte> bytesFromString(std::string_view text)
{
    std::vector<std::byte> out(text.size());
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        out[i] = static_cast<std::byte>(static_cast<unsigned char>(text[i]));
    }
    return out;
}

std::string stringFromBytes(std::span<const std::byte> data)
{
    std::string out(data.size(), '\0');
    for (std::size_t i = 0; i < data.size(); ++i)
    {
        out[i] = static_cast<char>(std::to_integer<unsigned char>(data[i]));
    }
    return out;
}

// ============================================================================
// 1. Core, Version, Error & FrameCodec
// ============================================================================

TEST(CoreAndFrameTest, VersionAndFeatureHashGate)
{
    EXPECT_EQ(Hes::IPC::versionString(), "1.0.0");
    EXPECT_NE(Hes::IPC::featureSetHash(), 0ULL);
    EXPECT_EQ(Hes::IPC::featureSetHash(), static_cast<std::uint64_t>(HES_IPC_FEATURE_SET_HASH));
    EXPECT_EQ(Hes::IPC::errorCodeName(Hes::IPC::ErrorCode::EndpointInUse), "EndpointInUse");
    EXPECT_EQ(
        Hes::IPC::errorCategoryName(Hes::IPC::defaultCategoryFor(Hes::IPC::ErrorCode::EndpointInUse)),
        "Transport");
}

TEST(CoreAndFrameTest, FrameCodecRoundTripAndBounds)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Transport;

    const auto payload = bytesFromString("HesIPC-Frame-Payload-0123456789");
    auto encoded       = encodeFrameLength(payload.size());
    ASSERT_TRUE(encoded.has_value()) << encoded.error().message;

    auto lenRes = decodeFrameLength(*encoded);
    ASSERT_TRUE(lenRes.has_value()) << lenRes.error().message;
    EXPECT_EQ(*lenRes, payload.size());

    // Zero-length frame header is rejected
    auto zeroEncoded = encodeFrameLength(0u);
    ASSERT_FALSE(zeroEncoded.has_value());
    EXPECT_EQ(zeroEncoded.error().code, ErrorCode::MalformedFrame);

    std::array<std::byte, kFrameHeaderBytes> zeroHdr{};
    auto zeroDecoded = decodeFrameLength(zeroHdr);
    ASSERT_FALSE(zeroDecoded.has_value());
    EXPECT_EQ(zeroDecoded.error().code, ErrorCode::MalformedFrame);

    // Oversized payload is rejected on both encode and decode
    auto tooBig = encodeFrameLength(payload.size(), 8u);
    ASSERT_FALSE(tooBig.has_value());
    EXPECT_EQ(tooBig.error().code, ErrorCode::FrameTooLarge);

    auto decodeTooBig = decodeFrameLength(*encoded, 8u);
    ASSERT_FALSE(decodeTooBig.has_value());
    EXPECT_EQ(decodeTooBig.error().code, ErrorCode::FrameTooLarge);
}

// ============================================================================
// 2. LocalTransport (Named Pipe / Unix Domain Socket + Kernel PeerIdentity)
// ============================================================================

TEST(LocalTransportTest, RoundTripAndKernelPeerIdentity)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Transport;

    auto epRes = makeUserEndpoint(uniqueTag("transport_rt"), "echo");
    ASSERT_TRUE(epRes.has_value()) << epRes.error().message;

    auto srvRes = LocalServer::listen(*epRes);
    ASSERT_TRUE(srvRes.has_value()) << srvRes.error().message;
    ASSERT_TRUE(srvRes->isListening());

#ifndef _WIN32
    {
        struct stat sockSt{};
        ASSERT_EQ(::lstat(epRes->nativeAddress.c_str(), &sockSt), 0);
        EXPECT_TRUE(S_ISSOCK(sockSt.st_mode));
        EXPECT_EQ(sockSt.st_mode & 0777, 0600u);

        const auto parentDir = std::filesystem::path(epRes->nativeAddress).parent_path();
        struct stat dirSt{};
        ASSERT_EQ(::lstat(parentDir.c_str(), &dirSt), 0);
        EXPECT_TRUE(S_ISDIR(dirSt.st_mode));
        EXPECT_EQ(dirSt.st_mode & 0077, 0u);
    }
#endif

    PeerIdentity observedPeer{};
    std::string  serverError;
    std::jthread serverThread([&srv = *srvRes, &observedPeer, &serverError]() {
        auto connRes = srv.accept(std::chrono::milliseconds{3000});
        if (!connRes)
        {
            serverError = connRes.error().message;
            return;
        }
        observedPeer = connRes->peerIdentity();

        auto textRes = connRes->receiveTextFrame(std::chrono::milliseconds{3000});
        if (!textRes)
        {
            serverError = textRes.error().message;
            return;
        }
        (void)connRes->sendTextFrame("echo:" + *textRes, std::chrono::milliseconds{3000});

        auto binRes = connRes->receiveFrame(std::chrono::milliseconds{3000});
        if (!binRes)
        {
            serverError = binRes.error().message;
            return;
        }
        (void)connRes->sendFrame(*binRes, std::chrono::milliseconds{3000});
    });

    auto cliRes = LocalClient::connect(*epRes);
    ASSERT_TRUE(cliRes.has_value()) << cliRes.error().message;

    ASSERT_TRUE(cliRes->sendTextFrame("hello-hes-ipc").has_value());
    auto replyText = cliRes->receiveTextFrame();
    ASSERT_TRUE(replyText.has_value()) << replyText.error().message;
    EXPECT_EQ(*replyText, "echo:hello-hes-ipc");

    const auto binMsg = bytesFromString("\x01\x02\x03\x04\x05");
    ASSERT_TRUE(cliRes->sendFrame(binMsg).has_value());
    auto replyBin = cliRes->receiveFrame();
    ASSERT_TRUE(replyBin.has_value()) << replyBin.error().message;
    EXPECT_EQ(stringFromBytes(*replyBin), stringFromBytes(binMsg));

    cliRes->close();
    serverThread.join();

    EXPECT_TRUE(serverError.empty()) << serverError;
    EXPECT_TRUE(observedPeer.verified);
    EXPECT_EQ(observedPeer.processId, testCurrentPid());
    EXPECT_NE(observedPeer.processCreateTime100ns, 0ULL);
    EXPECT_FALSE(observedPeer.userPrincipal.empty());
    EXPECT_FALSE(observedPeer.executablePath.empty());
}

TEST(LocalTransportTest, DuplicateListenRejectedWithEndpointInUse)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Transport;

    auto epRes = makeUserEndpoint(uniqueTag("dup_listen"), "pipe");
    ASSERT_TRUE(epRes.has_value());

    auto first = LocalServer::listen(*epRes);
    ASSERT_TRUE(first.has_value()) << first.error().message;

    auto second = LocalServer::listen(*epRes);
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code, ErrorCode::EndpointInUse);
}

TEST(LocalTransportTest, AcceptTimeoutAndStopTokenCancellation)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Transport;

    auto epRes = makeUserEndpoint(uniqueTag("accept_cancel"), "chan");
    ASSERT_TRUE(epRes.has_value());

    auto srvRes = LocalServer::listen(*epRes);
    ASSERT_TRUE(srvRes.has_value());

    // Timeout
    auto timedOut = srvRes->accept(std::chrono::milliseconds{60});
    ASSERT_FALSE(timedOut.has_value());
    EXPECT_EQ(timedOut.error().code, ErrorCode::Timeout);

    // Cooperative stop_token cancellation
    std::stop_source stopSource;
    std::jthread     canceller([&stopSource]() {
        std::this_thread::sleep_for(std::chrono::milliseconds{60});
        stopSource.request_stop();
    });

    const auto start = std::chrono::steady_clock::now();
    auto cancelled   = srvRes->accept(std::chrono::milliseconds{5000}, stopSource.get_token());
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    ASSERT_FALSE(cancelled.has_value());
    EXPECT_EQ(cancelled.error().code, ErrorCode::Cancelled);
    EXPECT_LT(elapsed.count(), 1500);
}

TEST(LocalTransportTest, OversizedFrameRejected)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Transport;

    auto epRes = makeUserEndpoint(uniqueTag("oversize"), "chan");
    ASSERT_TRUE(epRes.has_value());

    ServerOptions opts;
    opts.maxFrameBytes = 32u;
    auto srvRes        = LocalServer::listen(*epRes, opts);
    ASSERT_TRUE(srvRes.has_value());

    std::jthread serverThread([&srv = *srvRes]() {
        auto connRes = srv.accept(std::chrono::milliseconds{2000});
        if (connRes)
        {
            auto r = connRes->receiveFrame(std::chrono::milliseconds{1000});
            (void)r;
        }
    });

    ConnectOptions cliOpts;
    cliOpts.maxFrameBytes = 32u;
    auto cliRes           = LocalClient::connect(*epRes, cliOpts);
    ASSERT_TRUE(cliRes.has_value());

    const std::string huge(128u, 'X');
    auto sendRes = cliRes->sendTextFrame(huge);
    ASSERT_FALSE(sendRes.has_value());
    EXPECT_EQ(sendRes.error().code, ErrorCode::FrameTooLarge);

    cliRes->close();
    serverThread.join();
}

// ============================================================================
// 3. Framed JSON-RPC 2.0 Server & Client
// ============================================================================

#if HES_IPC_HAS_RPC

TEST(JsonRpcTest, CodecRoundTripAndMalformedRejection)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Rpc;

    RpcRequest req;
    req.protocolMajor = 1;
    req.protocolMinor = 2;
    req.requestId     = "abc-42";
    req.method        = "updater.check";
    req.paramsJson    = R"({"channel":"stable","force":true})";

    auto wireReq = serializeRpcRequest(req);
    ASSERT_TRUE(wireReq.has_value()) << wireReq.error().message;

    auto parsedReq = parseRpcRequest(*wireReq);
    ASSERT_TRUE(parsedReq.has_value()) << parsedReq.error().message;
    EXPECT_EQ(parsedReq->protocolMajor, 1u);
    EXPECT_EQ(parsedReq->protocolMinor, 2u);
    EXPECT_EQ(parsedReq->requestId, "abc-42");
    EXPECT_EQ(parsedReq->method, "updater.check");
    EXPECT_NE(parsedReq->paramsJson.find("\"stable\""), std::string::npos);

    RpcResponse errResp;
    errResp.requestId      = "abc-42";
    errResp.ok             = false;
    errResp.error.code     = kRpcErrUnauthorized;
    errResp.error.errorKey = "Unauthorized";
    errResp.error.message  = "Denied";
    errResp.error.dataJson = R"({"reason":"path_mismatch"})";

    auto wireResp = serializeRpcResponse(errResp);
    ASSERT_TRUE(wireResp.has_value()) << wireResp.error().message;

    auto parsedResp = parseRpcResponse(*wireResp);
    ASSERT_TRUE(parsedResp.has_value()) << parsedResp.error().message;
    EXPECT_FALSE(parsedResp->ok);
    EXPECT_EQ(parsedResp->requestId, "abc-42");
    EXPECT_EQ(parsedResp->error.code, kRpcErrUnauthorized);
    EXPECT_EQ(parsedResp->error.errorKey, "Unauthorized");
    EXPECT_NE(parsedResp->error.dataJson.find("path_mismatch"), std::string::npos);

    EXPECT_FALSE(parseRpcRequest("{not valid json").has_value());
    EXPECT_FALSE(parseRpcRequest(R"({"jsonrpc":"1.0","method":"x"})").has_value());
    EXPECT_FALSE(parseRpcResponse(R"({"jsonrpc":"2.0","id":"1"})").has_value());
}

TEST(JsonRpcTest, MultiClientConcurrentCallsAndPeerContext)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Rpc;

    auto epRes = Transport::makeUserEndpoint(uniqueTag("rpc_multi"), "ctl");
    ASSERT_TRUE(epRes.has_value());

    RpcServerOptions opts;
    opts.maxConcurrentHandlers = 4;
    auto srvRes                = RpcServer::create(*epRes, opts);
    ASSERT_TRUE(srvRes.has_value()) << srvRes.error().message;

    std::atomic<int> callCount{0};
    srvRes->registerMethod("ping", [&callCount](const RpcRequest& req, const RpcContext& ctx) {
        callCount.fetch_add(1, std::memory_order_relaxed);
        RpcResponse resp;
        resp.ok         = true;
        resp.requestId  = ctx.requestId;
        resp.resultJson = "{\"verified\":" + std::string(ctx.peer.verified ? "true" : "false") +
                          ",\"pid\":" + std::to_string(ctx.peer.processId) +
                          ",\"echoParams\":" + req.paramsJson + "}";
        return resp;
    });

    std::jthread serverThread([&srv = *srvRes](std::stop_token token) {
        auto runRes = srv.run(token);
        EXPECT_TRUE(runRes.has_value()) << runRes.error().message;
    });

    constexpr int            kClients = 8;
    std::vector<std::thread> clients;
    std::atomic<int>         successes{0};
    for (int i = 0; i < kClients; ++i)
    {
        clients.emplace_back([&, i]() {
            const std::string params = "{\"seq\":" + std::to_string(i) + "}";
            auto resp = RpcClient::callMethod(*epRes, "ping", params);
            ASSERT_TRUE(resp.has_value()) << resp.error().message;
            EXPECT_TRUE(resp->ok) << resp->error.message;
            EXPECT_NE(resp->resultJson.find("\"verified\":true"), std::string::npos);
            EXPECT_NE(resp->resultJson.find("\"pid\":" + std::to_string(testCurrentPid())), std::string::npos);
            EXPECT_NE(resp->resultJson.find("\"seq\":" + std::to_string(i)), std::string::npos);
            successes.fetch_add(1, std::memory_order_relaxed);
        });
    }
    for (auto& t : clients)
    {
        t.join();
    }

    serverThread.request_stop();
    serverThread.join();

    EXPECT_EQ(successes.load(), kClients);
    EXPECT_EQ(callCount.load(), kClients);
}

TEST(JsonRpcTest, PeerAuthorizerVersionMismatchAndUnknownMethod)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Rpc;

    auto epRes = Transport::makeUserEndpoint(uniqueTag("rpc_policy"), "ctl");
    ASSERT_TRUE(epRes.has_value());

    std::atomic<bool> allowPeer{false};
    std::atomic<int>  handlerCalls{0};

    RpcServerOptions opts;
    opts.protocolMajor  = 1;
    opts.protocolMinor  = 0;
    opts.peerAuthorizer = [&allowPeer](const Transport::PeerIdentity& peer) {
        return peer.verified && allowPeer.load(std::memory_order_acquire);
    };

    auto srvRes = RpcServer::create(*epRes, opts);
    ASSERT_TRUE(srvRes.has_value());

    srvRes->registerMethod("secret", [&handlerCalls](const RpcRequest&, const RpcContext&) {
        handlerCalls.fetch_add(1, std::memory_order_relaxed);
        RpcResponse resp;
        resp.ok         = true;
        resp.resultJson = R"({"status":"granted"})";
        return resp;
    });

    std::jthread serverThread([&srv = *srvRes](std::stop_token token) {
        (void)srv.run(token);
    });

    // 1. PeerAuthorizer rejects BEFORE method dispatch
    auto denied = RpcClient::callMethod(*epRes, "secret", "{}");
    ASSERT_TRUE(denied.has_value()) << denied.error().message;
    EXPECT_FALSE(denied->ok);
    EXPECT_EQ(denied->error.code, kRpcErrUnauthorized);
    EXPECT_EQ(denied->error.errorKey, "Unauthorized");
    EXPECT_EQ(handlerCalls.load(), 0);

    // 2. Allow peer -> protocolMajor mismatch returns kRpcErrVersionMismatch
    allowPeer.store(true, std::memory_order_release);
    RpcCallOptions badVerOpts;
    badVerOpts.protocolMajor = 99;
    auto badVer              = RpcClient::callMethod(*epRes, "secret", "{}", badVerOpts);
    ASSERT_TRUE(badVer.has_value()) << badVer.error().message;
    EXPECT_FALSE(badVer->ok);
    EXPECT_EQ(badVer->error.code, kRpcErrVersionMismatch);
    EXPECT_EQ(badVer->error.errorKey, "ProtocolVersionMismatch");
    EXPECT_EQ(handlerCalls.load(), 0);

    // 3. Unknown method returns kRpcErrMethodNotFound
    auto unknown = RpcClient::callMethod(*epRes, "no.such.method", "{}");
    ASSERT_TRUE(unknown.has_value()) << unknown.error().message;
    EXPECT_FALSE(unknown->ok);
    EXPECT_EQ(unknown->error.code, kRpcErrMethodNotFound);
    EXPECT_EQ(unknown->error.errorKey, "MethodNotFound");

    // 4. Authorized valid request succeeds
    auto okResp = RpcClient::callMethod(*epRes, "secret", "{}");
    ASSERT_TRUE(okResp.has_value()) << okResp.error().message;
    EXPECT_TRUE(okResp->ok);
    EXPECT_EQ(handlerCalls.load(), 1);

    serverThread.request_stop();
    serverThread.join();
}

TEST(JsonRpcTest, IdleExitTimeoutAutoShutdown)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Rpc;

    auto epRes = Transport::makeUserEndpoint(uniqueTag("rpc_idle"), "ctl");
    ASSERT_TRUE(epRes.has_value());

    RpcServerOptions opts;
    opts.idleExitTimeout = std::chrono::milliseconds{180};
    auto srvRes          = RpcServer::create(*epRes, opts);
    ASSERT_TRUE(srvRes.has_value());

    srvRes->registerMethod("noop", [](const RpcRequest&, const RpcContext&) {
        RpcResponse r;
        r.ok         = true;
        r.resultJson = R"({"ok":true})";
        return r;
    });

    const auto   start = std::chrono::steady_clock::now();
    std::jthread serverThread([&srv = *srvRes]() {
        auto runRes = srv.run();
        EXPECT_TRUE(runRes.has_value()) << runRes.error().message;
    });

    auto ping = RpcClient::callMethod(*epRes, "noop", "{}");
    ASSERT_TRUE(ping.has_value()) << ping.error().message;
    EXPECT_TRUE(ping->ok);

    // Wait for idle auto-exit (no stop_source needed!)
    serverThread.join();
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    EXPECT_GE(elapsed.count(), 140);
    EXPECT_LT(elapsed.count(), 3000);
}

#endif // HES_IPC_HAS_RPC

// ============================================================================
// 4. Cross-Process NamedMutex & Desktop SingleInstanceGuard
// ============================================================================

#if HES_IPC_HAS_SYNC

TEST(SyncTest, NamedMutexExclusivityTimeoutAndHandOff)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Sync;

    const std::string lockName = uniqueTag("named_mutex");

    auto first = NamedMutex::tryAcquire(lockName);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    EXPECT_TRUE(first->isOwned());

    // Non-reentrant even on same thread -> AlreadyLocked
    auto second = NamedMutex::tryAcquire(lockName);
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code, ErrorCode::AlreadyLocked);

    // Blocking acquire times out while held
    auto timedOut = NamedMutex::acquire(lockName, std::chrono::milliseconds{60});
    ASSERT_FALSE(timedOut.has_value());
    EXPECT_EQ(timedOut.error().code, ErrorCode::Timeout);

    // Blocking acquire cancelled via stop_token
    std::stop_source stopSource;
    std::jthread     canceller([&stopSource]() {
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
        stopSource.request_stop();
    });
    auto cancelled = NamedMutex::acquire(lockName, std::chrono::milliseconds{3000}, stopSource.get_token());
    ASSERT_FALSE(cancelled.has_value());
    EXPECT_EQ(cancelled.error().code, ErrorCode::Cancelled);

    // Release from another thread unblocks waiter cleanly
    std::atomic<bool> waiterAcquired{false};
    std::jthread      waiter([&lockName, &waiterAcquired]() {
        auto acquired = NamedMutex::acquire(lockName, std::chrono::milliseconds{3000});
        ASSERT_TRUE(acquired.has_value()) << acquired.error().message;
        waiterAcquired.store(true, std::memory_order_release);
    });

    std::this_thread::sleep_for(std::chrono::milliseconds{60});
    first->release();
    EXPECT_FALSE(first->isOwned());
    waiter.join();
    EXPECT_TRUE(waiterAcquired.load(std::memory_order_acquire));
}

TEST(SyncTest, SingleInstanceGuardPrimaryAndSecondaryArgForwarding)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Sync;

    const std::string appId = uniqueTag("com.hes.single_inst");

    std::mutex              evMutex;
    std::condition_variable evCv;
    bool                    received{false};
    ActivationEvent         receivedEvent{};

    SingleInstanceOptions primaryOpts;
    primaryOpts.applicationId        = appId;
    primaryOpts.onSecondaryActivated = [&](const ActivationEvent& ev) {
        {
            std::lock_guard<std::mutex> lock(evMutex);
            receivedEvent = ev;
            received      = true;
        }
        evCv.notify_all();
    };

    auto primary = SingleInstanceGuard::create(primaryOpts);
    ASSERT_TRUE(primary.has_value()) << primary.error().message;
    EXPECT_TRUE(primary->isPrimary());

    SingleInstanceOptions secondaryOpts;
    secondaryOpts.applicationId = appId;
    auto secondary              = SingleInstanceGuard::create(secondaryOpts);
    ASSERT_TRUE(secondary.has_value()) << secondary.error().message;
    EXPECT_FALSE(secondary->isPrimary());

    const std::vector<std::string> forwardedArgs{"--open", "C:/demo/test.hes", "utf8-中文参数"};
    auto notifyRes = secondary->notifyPrimary(forwardedArgs);
    ASSERT_TRUE(notifyRes.has_value()) << notifyRes.error().message;

    {
        std::unique_lock<std::mutex> lock(evMutex);
        ASSERT_TRUE(evCv.wait_for(lock, std::chrono::milliseconds{3000}, [&]() { return received; }));
    }

    EXPECT_EQ(receivedEvent.arguments, forwardedArgs);
    EXPECT_TRUE(receivedEvent.sender.verified);
    EXPECT_EQ(receivedEvent.sender.processId, testCurrentPid());

    primary->close();
}

#endif // HES_IPC_HAS_SYNC

// ============================================================================
// 5. ProcessWatcher (PID + OS CreateTime Anti-Reuse)
// ============================================================================

#if HES_IPC_HAS_PROCESS

TEST(ProcessWatcherTest, CurrentIdentityAndPidReuseDetection)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Process;

    auto self = ProcessWatcher::currentProcessIdentity();
    ASSERT_TRUE(self.has_value()) << self.error().message;
    EXPECT_EQ(self->token.pid, testCurrentPid());
    EXPECT_NE(self->token.createTime100ns, 0ULL);
    EXPECT_FALSE(self->executablePath.empty());
    EXPECT_FALSE(self->userPrincipal.empty());

    auto alive = ProcessWatcher::isProcessAlive(self->token);
    ASSERT_TRUE(alive.has_value());
    EXPECT_TRUE(*alive);

    // Deliberately tamper createTime100ns to simulate PID reuse!
    ProcessToken staleToken = self->token;
    staleToken.createTime100ns += 1ULL;

    auto staleAlive = ProcessWatcher::isProcessAlive(staleToken);
    ASSERT_TRUE(staleAlive.has_value());
    EXPECT_FALSE(*staleAlive);

    auto waitRes = ProcessWatcher::waitForExit(staleToken, std::chrono::milliseconds{3000});
    ASSERT_TRUE(waitRes.has_value()) << waitRes.error().message;
    EXPECT_EQ(*waitRes, WaitOutcome::PidReused);
}

TEST(ProcessWatcherTest, WaitForRealChildProcessExit)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Process;

    std::uint32_t childPid = 0;

#ifdef _WIN32
    STARTUPINFOW        si{};
    PROCESS_INFORMATION pi{};
    si.cb = sizeof(si);
    std::wstring cmdLine = L"cmd.exe /c ping -n 2 127.0.0.1 >nul";
    ASSERT_NE(
        ::CreateProcessW(
            nullptr,
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &si,
            &pi),
        FALSE);
    childPid = static_cast<std::uint32_t>(pi.dwProcessId);
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
#else
    const pid_t pid = ::fork();
    ASSERT_GE(pid, 0);
    if (pid == 0)
    {
        ::execl("/bin/sh", "sh", "-c", "sleep 0.2", static_cast<char*>(nullptr));
        ::_exit(127);
    }
    childPid = static_cast<std::uint32_t>(pid);
#endif

    auto childId = ProcessWatcher::queryProcessIdentity(childPid);
    ProcessToken token;
    token.pid = childPid;
    if (childId)
    {
        token = childId->token;
    }

    auto waitRes = ProcessWatcher::waitForExit(token, std::chrono::milliseconds{10000});
    ASSERT_TRUE(waitRes.has_value()) << waitRes.error().message;
    EXPECT_TRUE(*waitRes == WaitOutcome::Exited || *waitRes == WaitOutcome::AlreadyExited);

#ifndef _WIN32
    int status = 0;
    (void)::waitpid(static_cast<pid_t>(childPid), &status, 0);
#endif
}

#endif // HES_IPC_HAS_PROCESS

// ============================================================================
// 6. FileLockInspector (Windows Restart Manager / Linux /proc/<pid>/fd)
// ============================================================================

#if HES_IPC_HAS_DIAGNOSTICS

TEST(FileLockInspectorTest, DetectsCurrentProcessOpenFileHandle)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Diagnostics;

    const std::filesystem::path tempFile =
        std::filesystem::temp_directory_path() / (uniqueTag("hes_ipc_lock_probe") + ".tmp");

    struct CleanupGuard
    {
        std::filesystem::path path;
        ~CleanupGuard()
        {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    } cleanup{tempFile};

#ifdef _WIN32
    HANDLE hFile = ::CreateFileW(
        tempFile.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    ASSERT_NE(hFile, INVALID_HANDLE_VALUE);
    const char payload[] = "locked-by-hes-ipc-test";
    DWORD      written   = 0;
    ASSERT_NE(::WriteFile(hFile, payload, static_cast<DWORD>(sizeof(payload) - 1), &written, nullptr), FALSE);

    auto inspectRes = FileLockInspector::inspectPath(tempFile);
    ::CloseHandle(hFile);

    ASSERT_TRUE(inspectRes.has_value()) << inspectRes.error().message;
    const auto selfPid = testCurrentPid();
    const auto it      = std::find_if(inspectRes->begin(), inspectRes->end(), [selfPid](const LockingProcessInfo& info) {
        return info.processId == selfPid;
    });
    ASSERT_NE(it, inspectRes->end()) << "Restart Manager did not report current process locking the file";
    EXPECT_FALSE(it->applicationName.empty());
    EXPECT_FALSE(it->executablePath.empty());
#else
    {
        std::ofstream ofs(tempFile, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(ofs.is_open());
        ofs << "locked-by-hes-ipc-test";
        ofs.flush();

        auto inspectRes = FileLockInspector::inspectPath(tempFile);
        ASSERT_TRUE(inspectRes.has_value()) << inspectRes.error().message;
#ifdef __linux__
        const auto selfPid = testCurrentPid();
        const auto it      = std::find_if(inspectRes->begin(), inspectRes->end(), [selfPid](const LockingProcessInfo& info) {
            return info.processId == selfPid;
        });
        ASSERT_NE(it, inspectRes->end());
#endif
    }
#endif
}

#endif // HES_IPC_HAS_DIAGNOSTICS

} // namespace
