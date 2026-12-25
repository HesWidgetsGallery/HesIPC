#include <Hes/IPC/Process/ProcessWatcher.h>

#if HES_IPC_HAS_PROCESS

#include "Internal/PlatformSecurity.h"

#include <algorithm>
#include <chrono>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace Hes::IPC::Process
{

namespace
{
ProcessIdentity toProcessIdentity(Internal::RawProcessInfo raw)
{
    ProcessIdentity id;
    id.token.pid             = raw.pid;
    id.token.createTime100ns = raw.createTime100ns;
    id.executablePath        = std::move(raw.executablePath);
    id.userPrincipal         = std::move(raw.userPrincipal);
    return id;
}

#ifdef _WIN32
std::uint64_t filetimeToUint64(const FILETIME& ft) noexcept
{
    ULARGE_INTEGER uli{};
    uli.LowPart  = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return uli.QuadPart;
}
#endif
} // namespace

Result<ProcessIdentity> ProcessWatcher::currentProcessIdentity() noexcept
{
    return queryProcessIdentity(Internal::currentProcessId());
}

Result<ProcessIdentity> ProcessWatcher::queryProcessIdentity(std::uint32_t pid) noexcept
{
    if (pid == 0)
    {
        return makeUnexpected(ErrorCode::InvalidArgument, "PID must be non-zero");
    }

    auto rawRes = Internal::queryRawProcessInfo(pid);
    if (!rawRes)
    {
        return std::unexpected(rawRes.error());
    }
    return toProcessIdentity(std::move(*rawRes));
}

Result<bool> ProcessWatcher::isProcessAlive(const ProcessToken& token) noexcept
{
    if (token.pid == 0)
    {
        return makeUnexpected(ErrorCode::InvalidArgument, "ProcessToken.pid must be non-zero");
    }

    auto rawRes = Internal::queryRawProcessInfo(token.pid);
    if (!rawRes)
    {
        if (rawRes.error().code == ErrorCode::ProcessNotFound)
        {
            return false;
        }
        return std::unexpected(rawRes.error());
    }

    if (token.createTime100ns != 0 &&
        rawRes->createTime100ns != 0 &&
        rawRes->createTime100ns != token.createTime100ns)
    {
        // PID was reused by a different process -> original target is dead.
        return false;
    }

    return rawRes->alive;
}

Result<WaitOutcome> ProcessWatcher::waitForExit(
    const ProcessToken& token,
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) noexcept
{
    if (token.pid == 0)
    {
        return makeUnexpected(ErrorCode::InvalidArgument, "ProcessToken.pid must be non-zero");
    }
    if (timeout.count() < 0)
    {
        return makeUnexpected(ErrorCode::InvalidArgument, "ProcessWatcher::waitForExit timeout must be non-negative");
    }
    if (stopToken.stop_requested())
    {
        return makeUnexpected(ErrorCode::Cancelled, "ProcessWatcher::waitForExit cancelled");
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;

#ifdef _WIN32
    HANDLE hProc = ::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, token.pid);
    if (hProc == nullptr)
    {
        const DWORD err = ::GetLastError();
        if (err == ERROR_INVALID_PARAMETER)
        {
            return WaitOutcome::AlreadyExited;
        }
        return makeUnexpected(
            err == ERROR_ACCESS_DENIED ? ErrorCode::AccessDenied : ErrorCode::IoError,
            "OpenProcess failed in ProcessWatcher::waitForExit",
            static_cast<std::int64_t>(err));
    }

    struct HandleGuard
    {
        HANDLE h{nullptr};
        ~HandleGuard() noexcept
        {
            if (h != nullptr)
            {
                ::CloseHandle(h);
            }
        }
    } guard{hProc};

    if (token.createTime100ns != 0)
    {
        FILETIME creationTime{};
        FILETIME exitTime{};
        FILETIME kernelTime{};
        FILETIME userTime{};
        if (::GetProcessTimes(hProc, &creationTime, &exitTime, &kernelTime, &userTime) != FALSE)
        {
            const std::uint64_t actualCreateTime = filetimeToUint64(creationTime);
            if (actualCreateTime != 0 && actualCreateTime != token.createTime100ns)
            {
                return WaitOutcome::PidReused;
            }
        }
    }

    // Immediate non-blocking check distinguishes AlreadyExited vs Exited during wait.
    const DWORD initialWait = ::WaitForSingleObject(hProc, 0);
    if (initialWait == WAIT_OBJECT_0)
    {
        return WaitOutcome::AlreadyExited;
    }
    if (initialWait != WAIT_TIMEOUT)
    {
        return makeUnexpected(
            ErrorCode::IoError,
            "WaitForSingleObject failed in ProcessWatcher::waitForExit",
            static_cast<std::int64_t>(::GetLastError()));
    }

    while (true)
    {
        if (stopToken.stop_requested())
        {
            return makeUnexpected(ErrorCode::Cancelled, "ProcessWatcher::waitForExit cancelled");
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
        {
            return makeUnexpected(ErrorCode::Timeout, "Timed out waiting for target process to exit");
        }

        const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const DWORD sliceMs    = static_cast<DWORD>((std::min<long long>)(remainingMs, 25LL));

        const DWORD waitRes = ::WaitForSingleObject(hProc, sliceMs);
        if (waitRes == WAIT_OBJECT_0)
        {
            return WaitOutcome::Exited;
        }
        if (waitRes != WAIT_TIMEOUT)
        {
            return makeUnexpected(
                ErrorCode::IoError,
                "WaitForSingleObject failed in ProcessWatcher::waitForExit",
                static_cast<std::int64_t>(::GetLastError()));
        }
    }
#else
    auto initial = Internal::queryRawProcessInfo(token.pid);
    if (!initial)
    {
        if (initial.error().code == ErrorCode::ProcessNotFound)
        {
            return WaitOutcome::AlreadyExited;
        }
        return std::unexpected(initial.error());
    }
    if (token.createTime100ns != 0 &&
        initial->createTime100ns != 0 &&
        initial->createTime100ns != token.createTime100ns)
    {
        return WaitOutcome::PidReused;
    }
    if (!initial->alive)
    {
        return WaitOutcome::AlreadyExited;
    }

    while (true)
    {
        if (stopToken.stop_requested())
        {
            return makeUnexpected(ErrorCode::Cancelled, "ProcessWatcher::waitForExit cancelled");
        }

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
        {
            return makeUnexpected(ErrorCode::Timeout, "Timed out waiting for target process to exit");
        }

        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        std::this_thread::sleep_for((std::min)(remaining, std::chrono::milliseconds{25}));

        auto probe = Internal::queryRawProcessInfo(token.pid);
        if (!probe)
        {
            if (probe.error().code == ErrorCode::ProcessNotFound)
            {
                return WaitOutcome::Exited;
            }
            return std::unexpected(probe.error());
        }
        if (token.createTime100ns != 0 &&
            probe->createTime100ns != 0 &&
            probe->createTime100ns != token.createTime100ns)
        {
            return WaitOutcome::PidReused;
        }
        if (!probe->alive)
        {
            return WaitOutcome::Exited;
        }
    }
#endif
}

} // namespace Hes::IPC::Process

#endif // HES_IPC_HAS_PROCESS
