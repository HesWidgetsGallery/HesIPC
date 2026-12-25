#include <Hes/IPC/IPC.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <random>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{

std::uint32_t selfPid() noexcept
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
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::string(prefix) + "_" + std::to_string(selfPid()) + "_" +
           std::to_string(s_seq.fetch_add(1, std::memory_order_relaxed)) + "_" +
           std::to_string(static_cast<std::uint64_t>(ticks) & 0xFFFFFu);
}

#ifdef HES_IPC_TEST_HELPER_EXE_PATH
struct ChildProcess
{
    std::uint32_t pid{0};
#ifdef _WIN32
    HANDLE handle{nullptr};
#else
    pid_t rawPid{-1};
#endif

    ~ChildProcess() noexcept { close(); }

    void close() noexcept
    {
#ifdef _WIN32
        if (handle != nullptr)
        {
            ::CloseHandle(handle);
            handle = nullptr;
        }
#endif
    }

    int waitForExit(int timeoutMs = 10000) noexcept
    {
#ifdef _WIN32
        if (handle == nullptr) return -1;
        const DWORD w = ::WaitForSingleObject(handle, static_cast<DWORD>(timeoutMs));
        if (w != WAIT_OBJECT_0)
        {
            ::TerminateProcess(handle, 999);
            close();
            return -2;
        }
        DWORD code = 0;
        ::GetExitCodeProcess(handle, &code);
        close();
        return static_cast<int>(code);
#else
        if (rawPid <= 0) return -1;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};
        while (true)
        {
            int         status = 0;
            const pid_t r      = ::waitpid(rawPid, &status, WNOHANG);
            if (r == rawPid)
            {
                rawPid = -1;
                if (WIFEXITED(status)) return WEXITSTATUS(status);
                if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
                return -3;
            }
            if (r < 0)
            {
                rawPid = -1;
                return -1;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                return -2;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
#endif
    }
};

#ifdef _WIN32
std::wstring utf8ToWide(std::string_view s)
{
    if (s.empty()) return {};
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring quoteArg(const std::wstring& arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (wchar_t c : arg)
    {
        if (c == L'"') out += L"\\\"";
        else out.push_back(c);
    }
    out.push_back(L'"');
    return out;
}
#endif

bool spawnHelper(const std::vector<std::string>& args, ChildProcess& out)
{
    const std::string helperExe = HES_IPC_TEST_HELPER_EXE_PATH;
#ifdef _WIN32
    std::wstring cmdLine = quoteArg(utf8ToWide(helperExe));
    for (const auto& a : args)
    {
        cmdLine.push_back(L' ');
        cmdLine += quoteArg(utf8ToWide(a));
    }
    STARTUPINFOW        si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (::CreateProcessW(
            nullptr,
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            nullptr,
            &si,
            &pi) == FALSE)
    {
        return false;
    }
    ::CloseHandle(pi.hThread);
    out.pid    = static_cast<std::uint32_t>(pi.dwProcessId);
    out.handle = pi.hProcess;
    return true;
#else
    std::vector<std::string> argvStore;
    argvStore.reserve(args.size() + 1);
    argvStore.push_back(helperExe);
    for (const auto& a : args) argvStore.push_back(a);

    std::vector<char*> argvPtrs;
    argvPtrs.reserve(argvStore.size() + 1);
    for (auto& s : argvStore) argvPtrs.push_back(s.data());
    argvPtrs.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0)
    {
        ::execv(helperExe.c_str(), argvPtrs.data());
        ::_exit(127);
    }
    out.pid    = static_cast<std::uint32_t>(pid);
    out.rawPid = pid;
    return true;
#endif
}

bool waitForFile(const std::filesystem::path& path, int timeoutMs = 5000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{timeoutMs};
    while (std::chrono::steady_clock::now() < deadline)
    {
        std::error_code ec;
        if (std::filesystem::exists(path, ec) && std::filesystem::file_size(path, ec) > 0)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{15});
    }
    return false;
}
#endif

// ============================================================================
// 1. 200-Case FrameCodec & JSON-RPC Fuzz Suite
// ============================================================================

TEST(StressAndFuzzTest, FrameCodecAdversarialAndRandom200Cases)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Transport;

    std::mt19937 rng(0x48455349u);

    // Explicit boundary headers: 0, 1, max, max+1, hardMax, hardMax+1, UINT32_MAX
    const std::vector<std::uint32_t> edgeLens{
        0u, 1u, kDefaultMaxFrameBytes, kDefaultMaxFrameBytes + 1u,
        kHardMaxFrameBytes, kHardMaxFrameBytes + 1u, 0xFFFFFFFFu};
    for (const auto len : edgeLens)
    {
        std::array<std::byte, kFrameHeaderBytes> hdr{
            static_cast<std::byte>(len & 0xFFu),
            static_cast<std::byte>((len >> 8u) & 0xFFu),
            static_cast<std::byte>((len >> 16u) & 0xFFu),
            static_cast<std::byte>((len >> 24u) & 0xFFu),
        };
        auto dec = decodeFrameLength(hdr, kDefaultMaxFrameBytes);
        if (len == 0u)
        {
            ASSERT_FALSE(dec.has_value());
            EXPECT_EQ(dec.error().code, ErrorCode::MalformedFrame);
        }
        else if (len > kDefaultMaxFrameBytes)
        {
            ASSERT_FALSE(dec.has_value());
            EXPECT_EQ(dec.error().code, ErrorCode::FrameTooLarge);
        }
        else
        {
            ASSERT_TRUE(dec.has_value());
            EXPECT_EQ(*dec, len);
        }
    }

    for (int i = 0; i < 200; ++i)
    {
        std::array<std::byte, kFrameHeaderBytes> hdr{};
        for (auto& b : hdr) b = static_cast<std::byte>(rng() & 0xFFu);
        auto res = decodeFrameLength(hdr);
        if (res.has_value())
        {
            EXPECT_GT(*res, 0u);
            EXPECT_LE(*res, kDefaultMaxFrameBytes);
        }
    }
}

#if HES_IPC_HAS_RPC
TEST(StressAndFuzzTest, JsonRpcParser200AdversarialFuzzInputs)
{
    using namespace Hes::IPC::Rpc;

    const std::vector<std::string> adversarial{
        "",
        "null",
        "[]",
        "123",
        "\"hello\"",
        "{",
        "}",
        "{}",
        R"({"jsonrpc":"2.0"})",
        R"({"jsonrpc":"1.0","method":"a"})",
        R"({"jsonrpc":"2.0","method":""})",
        R"({"jsonrpc":"2.0","method":123})",
        R"({"jsonrpc":"2.0","method":"x","id":{"bad":true}})",
        R"({"jsonrpc":"2.0","method":"x","protocolMajor":-1})",
        R"({"jsonrpc":"2.0","method":"x","protocolMajor":99999999999999})",
        R"({"jsonrpc":"2.0","method":"x","protocolMinor":"bad"})",
        R"({"jsonrpc":"2.0","id":"1","result":{},"error":{"code":-1,"message":"both"}})",
        R"({"jsonrpc":"2.0","id":"1","error":"not_object"})",
        R"({"jsonrpc":"2.0","id":"1","error":{"code":"nan"}})",
        std::string(2048, '['),
        std::string("{\"jsonrpc\":\"2.0\",\"method\":\"a\0b\"}", 32),
    };

    for (const auto& sample : adversarial)
    {
        EXPECT_FALSE(parseRpcRequest(sample).has_value());
        EXPECT_FALSE(parseRpcResponse(sample).has_value());
    }

    std::mt19937 rng(0x52504346u);
    for (int i = 0; i < 200; ++i)
    {
        const std::size_t len = static_cast<std::size_t>(rng() % 512u);
        std::string       fuzz(len, '\0');
        for (char& c : fuzz) c = static_cast<char>(rng() & 0xFFu);
        (void)parseRpcRequest(fuzz);
        (void)parseRpcResponse(fuzz);
    }
}

// ============================================================================
// 2. Malformed Wire & Abrupt-Disconnect Server Resilience
// ============================================================================

TEST(StressAndFuzzTest, RpcServerSurvivesMalformedFramesAndAbruptDisconnects)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Rpc;
    using namespace Hes::IPC::Transport;

    auto epRes = makeUserEndpoint(uniqueTag("rpc_resilience"), "srv");
    ASSERT_TRUE(epRes.has_value());

    RpcServerOptions opts;
    opts.ioTimeout             = std::chrono::milliseconds{400};
    opts.maxConcurrentHandlers = 4;
    auto srvRes                = RpcServer::create(*epRes, opts);
    ASSERT_TRUE(srvRes.has_value()) << srvRes.error().message;

    srvRes->registerMethod("health", [](const RpcRequest&, const RpcContext&) {
        RpcResponse r;
        r.ok         = true;
        r.resultJson = R"({"alive":true})";
        return r;
    });

    std::jthread serverThread([&srv = *srvRes](std::stop_token token) {
        auto r = srv.run(token);
        EXPECT_TRUE(r.has_value()) << r.error().message;
    });

    // Attack 1: Connect and close immediately without sending anything
    for (int i = 0; i < 5; ++i)
    {
        auto c = LocalClient::connect(*epRes);
        ASSERT_TRUE(c.has_value());
        c->close();
    }

    // Attack 2: Send malformed JSON frame -> server must reply ParseError and stay healthy
    {
        auto c = LocalClient::connect(*epRes);
        ASSERT_TRUE(c.has_value());
        ASSERT_TRUE(c->sendTextFrame("{{{not-json-at-all").has_value());
        auto errFrame = c->receiveTextFrame(std::chrono::milliseconds{2000});
        ASSERT_TRUE(errFrame.has_value()) << errFrame.error().message;
        auto parsed = parseRpcResponse(*errFrame);
        ASSERT_TRUE(parsed.has_value());
        EXPECT_FALSE(parsed->ok);
        EXPECT_EQ(parsed->error.code, kRpcErrParseError);
    }

    // Attack 3: Send valid JSON-RPC request for non-existent method, then close abruptly without reading
    {
        auto c = LocalClient::connect(*epRes);
        ASSERT_TRUE(c.has_value());
        (void)c->sendTextFrame(R"({"jsonrpc":"2.0","id":"drop","method":"nope","params":{}})");
        c->close();
    }

    // Verify server immediately handles legitimate RPC cleanly afterward!
    auto okResp = RpcClient::callMethod(*epRes, "health", "{}");
    ASSERT_TRUE(okResp.has_value()) << okResp.error().message;
    EXPECT_TRUE(okResp->ok);
    EXPECT_NE(okResp->resultJson.find("\"alive\":true"), std::string::npos);

    serverThread.request_stop();
    serverThread.join();
}

// ============================================================================
// 3. High-Concurrency Multi-Client RPC Stress (16 Threads x 16 Calls = 256 RPCs)
// ============================================================================

TEST(StressAndFuzzTest, HighConcurrency256RpcCallsAcross16Threads)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Rpc;
    using namespace Hes::IPC::Transport;

    auto epRes = makeUserEndpoint(uniqueTag("rpc_stress256"), "srv");
    ASSERT_TRUE(epRes.has_value());

    RpcServerOptions opts;
    opts.maxConcurrentHandlers = 8;
    opts.ioTimeout             = std::chrono::milliseconds{5000};
    auto srvRes                = RpcServer::create(*epRes, opts);
    ASSERT_TRUE(srvRes.has_value()) << srvRes.error().message;

    std::atomic<int> served{0};
    srvRes->registerMethod("echo", [&served](const RpcRequest& req, const RpcContext& ctx) {
        served.fetch_add(1, std::memory_order_relaxed);
        RpcResponse r;
        r.ok         = true;
        r.requestId  = ctx.requestId;
        r.resultJson = req.paramsJson;
        return r;
    });

    std::jthread serverThread([&srv = *srvRes](std::stop_token token) {
        auto r = srv.run(token);
        EXPECT_TRUE(r.has_value()) << r.error().message;
    });

    constexpr int            kThreads        = 16;
    constexpr int            kCallsPerThread = 16;
    std::vector<std::thread> clients;
    std::atomic<int>         okCount{0};

    for (int t = 0; t < kThreads; ++t)
    {
        clients.emplace_back([&, t]() {
            RpcCallOptions callOpts;
            callOpts.connectTimeout = std::chrono::milliseconds{8000};
            callOpts.ioTimeout      = std::chrono::milliseconds{8000};
            for (int c = 0; c < kCallsPerThread; ++c)
            {
                const int         idVal  = t * 100 + c;
                const std::string params = "{\"id\":" + std::to_string(idVal) + "}";
                auto              resp   = RpcClient::callMethod(*epRes, "echo", params, callOpts);
                ASSERT_TRUE(resp.has_value()) << "t=" << t << " c=" << c << " err=" << resp.error().message;
                ASSERT_TRUE(resp->ok) << resp->error.message;
                ASSERT_NE(resp->resultJson.find("\"id\":" + std::to_string(idVal)), std::string::npos);
                okCount.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (auto& th : clients) th.join();

    serverThread.request_stop();
    serverThread.join();

    EXPECT_EQ(okCount.load(), kThreads * kCallsPerThread);
    EXPECT_EQ(served.load(), kThreads * kCallsPerThread);
}
#endif // HES_IPC_HAS_RPC

// ============================================================================
// 4. Real Cross-Process Tests (NamedMutex Crash Recovery, SingleInstance, RPC PeerIdentity)
// ============================================================================

#ifdef HES_IPC_TEST_HELPER_EXE_PATH

#if HES_IPC_HAS_SYNC
TEST(CrossProcessTest, NamedMutexContentionAndCrashRecoveryAbandoned)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Sync;

    // 4a. Live cross-process contention + clean release handoff
    {
        const std::string           lockName  = uniqueTag("xproc_hold");
        const std::filesystem::path readyFile = std::filesystem::temp_directory_path() / (lockName + ".ready");
        std::error_code             ec;
        std::filesystem::remove(readyFile, ec);

        ChildProcess child;
        ASSERT_TRUE(spawnHelper(
            {"--mode", "mutex-hold", "--lock", lockName, "--ready-file", readyFile.string(), "--hold-ms", "250"},
            child));
        ASSERT_TRUE(waitForFile(readyFile, 5000));

        // While child holds lock, parent tryAcquire MUST return AlreadyLocked
        auto blocked = NamedMutex::tryAcquire(lockName);
        ASSERT_FALSE(blocked.has_value());
        EXPECT_EQ(blocked.error().code, ErrorCode::AlreadyLocked);

        // Blocking acquire MUST wait until child releases and then succeed
        auto acquired = NamedMutex::acquire(lockName, std::chrono::milliseconds{5000});
        ASSERT_TRUE(acquired.has_value()) << acquired.error().message;
        EXPECT_TRUE(acquired->isOwned());
        EXPECT_FALSE(acquired->wasRecoveredFromAbandoned());

        EXPECT_EQ(child.waitForExit(5000), 0);
        std::filesystem::remove(readyFile, ec);
    }

    // 4b. Abrupt child process crash while holding NamedMutex -> WAIT_ABANDONED (Win) / kernel flock release (POSIX)
    {
        const std::string           lockName  = uniqueTag("xproc_crash");
        const std::filesystem::path readyFile = std::filesystem::temp_directory_path() / (lockName + ".ready");
        std::error_code             ec;
        std::filesystem::remove(readyFile, ec);

        ChildProcess child;
        ASSERT_TRUE(spawnHelper(
            {"--mode", "mutex-crash", "--lock", lockName, "--ready-file", readyFile.string(), "--hold-ms", "150"},
            child));
        ASSERT_TRUE(waitForFile(readyFile, 5000));

        // Parent blocks in acquire() WHILE child still holds the mutex; 150ms later child
        // terminates abruptly via TerminateProcess/_exit -> Windows delivers WAIT_ABANDONED,
        // POSIX kernel auto-releases flock!
        auto recovered = NamedMutex::acquire(lockName, std::chrono::milliseconds{5000});
        ASSERT_TRUE(recovered.has_value()) << recovered.error().message;
        EXPECT_TRUE(recovered->isOwned());
#ifdef _WIN32
        EXPECT_TRUE(recovered->wasRecoveredFromAbandoned());
#endif
        const int exitCode = child.waitForExit(5000);
        EXPECT_EQ(exitCode, 99);
        std::filesystem::remove(readyFile, ec);
    }
}

TEST(CrossProcessTest, SingleInstanceGuardRealChildForwardingAndPeerPid)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Sync;

    const std::string appId = uniqueTag("com.hes.xproc_si");

    std::mutex              mtx;
    std::condition_variable cv;
    bool                    received = false;
    ActivationEvent         event{};

    SingleInstanceOptions opts;
    opts.applicationId        = appId;
    opts.onSecondaryActivated = [&](const ActivationEvent& ev) {
        {
            std::lock_guard<std::mutex> lk(mtx);
            event    = ev;
            received = true;
        }
        cv.notify_all();
    };

    auto primary = SingleInstanceGuard::create(opts);
    ASSERT_TRUE(primary.has_value()) << primary.error().message;
    ASSERT_TRUE(primary->isPrimary());

    ChildProcess child;
    ASSERT_TRUE(spawnHelper(
        {"--mode", "single-instance-notify", "--app-id", appId, "--arg", "--open", "--arg", "cross_proc_payload.hes"},
        child));
    const std::uint32_t childPid = child.pid;
    EXPECT_EQ(child.waitForExit(8000), 0);

    {
        std::unique_lock<std::mutex> lk(mtx);
        ASSERT_TRUE(cv.wait_for(lk, std::chrono::milliseconds{3000}, [&]() { return received; }));
    }

    EXPECT_TRUE(event.sender.verified);
    EXPECT_EQ(event.sender.processId, childPid);
    EXPECT_NE(event.sender.processId, selfPid());
    EXPECT_NE(event.sender.executablePath.filename().string().find("hes_ipc_test_helper"), std::string::npos);
    ASSERT_EQ(event.arguments.size(), 2u);
    EXPECT_EQ(event.arguments[0], "--open");
    EXPECT_EQ(event.arguments[1], "cross_proc_payload.hes");

    primary->close();
}
#endif // HES_IPC_HAS_SYNC

#if HES_IPC_HAS_RPC
TEST(CrossProcessTest, RpcServerVerifiesRealChildProcessKernelIdentity)
{
    using namespace Hes::IPC;
    using namespace Hes::IPC::Rpc;
    using namespace Hes::IPC::Transport;

    auto epRes = makeUserEndpoint(uniqueTag("xproc_rpc"), "srv");
    ASSERT_TRUE(epRes.has_value());

    auto srvRes = RpcServer::create(*epRes);
    ASSERT_TRUE(srvRes.has_value()) << srvRes.error().message;

    std::mutex            peerMtx;
    PeerIdentity          observedPeer{};
    std::atomic<int>      callCount{0};

    srvRes->registerMethod("echo", [&](const RpcRequest& req, const RpcContext& ctx) {
        {
            std::lock_guard<std::mutex> lk(peerMtx);
            observedPeer = ctx.peer;
        }
        callCount.fetch_add(1, std::memory_order_relaxed);
        RpcResponse r;
        r.ok         = true;
        r.requestId  = ctx.requestId;
        r.resultJson = req.paramsJson;
        return r;
    });

    std::jthread serverThread([&srv = *srvRes](std::stop_token token) {
        (void)srv.run(token);
    });

    ChildProcess child;
    ASSERT_TRUE(spawnHelper(
        {"--mode", "rpc-client", "--endpoint", epRes->nativeAddress, "--calls", "5"},
        child));
    const std::uint32_t childPid = child.pid;
    EXPECT_EQ(child.waitForExit(10000), 0);

    serverThread.request_stop();
    serverThread.join();

    EXPECT_EQ(callCount.load(), 5);
    EXPECT_TRUE(observedPeer.verified);
    EXPECT_EQ(observedPeer.processId, childPid);
    EXPECT_NE(observedPeer.processId, selfPid());
    EXPECT_NE(observedPeer.processCreateTime100ns, 0ULL);
    EXPECT_FALSE(observedPeer.userPrincipal.empty());
    EXPECT_NE(observedPeer.executablePath.filename().string().find("hes_ipc_test_helper"), std::string::npos);
}
#endif // HES_IPC_HAS_RPC

#endif // HES_IPC_TEST_HELPER_EXE_PATH

} // namespace
