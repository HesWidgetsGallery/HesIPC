#include <Hes/IPC/IPC.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace
{

void writeReadyMarker(const std::string& path)
{
    if (path.empty()) return;
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    ofs << "READY\n";
    ofs.flush();
}

[[noreturn]] void abruptCrashExit(int code) noexcept
{
#ifdef _WIN32
    ::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(code));
    std::abort();
#else
    ::_exit(code);
#endif
}

} // namespace

int main(int argc, char** argv)
{
    std::string              mode;
    std::string              lockName;
    std::string              readyFile;
    std::string              appId;
    std::string              endpointAddr;
    int                      holdMs = 250;
    int                      calls  = 1;
    std::vector<std::string> forwardedArgs;

    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        if (arg == "--mode" && i + 1 < argc)            mode         = argv[++i];
        else if (arg == "--lock" && i + 1 < argc)       lockName     = argv[++i];
        else if (arg == "--ready-file" && i + 1 < argc) readyFile    = argv[++i];
        else if (arg == "--app-id" && i + 1 < argc)     appId        = argv[++i];
        else if (arg == "--endpoint" && i + 1 < argc)   endpointAddr = argv[++i];
        else if (arg == "--hold-ms" && i + 1 < argc)    holdMs       = std::stoi(argv[++i]);
        else if (arg == "--calls" && i + 1 < argc)      calls        = std::stoi(argv[++i]);
        else if (arg == "--arg" && i + 1 < argc)        forwardedArgs.emplace_back(argv[++i]);
    }

#if HES_IPC_HAS_SYNC
    if (mode == "mutex-crash")
    {
        auto lockRes = Hes::IPC::Sync::NamedMutex::tryAcquire(lockName);
        if (!lockRes)
        {
            std::cerr << "mutex-crash acquire failed: " << lockRes.error().message << "\n";
            return 2;
        }
        writeReadyMarker(readyFile);
        if (holdMs > 0)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds{holdMs});
        }
        // Intentionally terminate abruptly WITHOUT calling ~NamedMutex() so the OS kernel
        // triggers WAIT_ABANDONED on Windows and automatic flock release on POSIX!
        abruptCrashExit(99);
    }

    if (mode == "mutex-hold")
    {
        auto lockRes = Hes::IPC::Sync::NamedMutex::tryAcquire(lockName);
        if (!lockRes)
        {
            std::cerr << "mutex-hold acquire failed: " << lockRes.error().message << "\n";
            return 2;
        }
        writeReadyMarker(readyFile);
        std::this_thread::sleep_for(std::chrono::milliseconds{holdMs});
        lockRes->release();
        return 0;
    }

    if (mode == "single-instance-notify")
    {
        Hes::IPC::Sync::SingleInstanceOptions opts;
        opts.applicationId = appId;
        auto guard         = Hes::IPC::Sync::SingleInstanceGuard::create(opts);
        if (!guard)
        {
            std::cerr << "single-instance create failed: " << guard.error().message << "\n";
            return 2;
        }
        if (guard->isPrimary())
        {
            std::cerr << "expected secondary instance, got primary\n";
            return 3;
        }
        auto notifyRes = guard->notifyPrimary(forwardedArgs);
        if (!notifyRes)
        {
            std::cerr << "notifyPrimary failed: " << notifyRes.error().message << "\n";
            return 4;
        }
        return 0;
    }
#endif

#if HES_IPC_HAS_RPC
    if (mode == "rpc-client")
    {
        auto epRes = Hes::IPC::Transport::makeCustomEndpoint(endpointAddr);
        if (!epRes)
        {
            std::cerr << "makeCustomEndpoint failed: " << epRes.error().message << "\n";
            return 2;
        }
        for (int i = 0; i < calls; ++i)
        {
            const std::string params = "{\"call\":" + std::to_string(i) + "}";
            auto resp = Hes::IPC::Rpc::RpcClient::callMethod(*epRes, "echo", params);
            if (!resp || !resp->ok)
            {
                std::cerr << "rpc-client call failed at " << i << "\n";
                return 3;
            }
        }
        return 0;
    }
#endif

    std::cerr << "Unknown or disabled helper mode: " << mode << "\n";
    return 1;
}
