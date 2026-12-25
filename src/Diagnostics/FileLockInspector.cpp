#include <Hes/IPC/Diagnostics/FileLockInspector.h>

#if HES_IPC_HAS_DIAGNOSTICS

#include "Internal/PlatformSecurity.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <restartmanager.h>
#elif defined(__linux__)
#include <algorithm>
#include <cctype>
#endif

namespace Hes::IPC::Diagnostics
{

namespace
{
#ifdef _WIN32
std::uint64_t filetimeToUint64(const FILETIME& ft) noexcept
{
    ULARGE_INTEGER uli{};
    uli.LowPart  = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    return uli.QuadPart;
}

LockingAppType mapRmAppType(RM_APP_TYPE rmType) noexcept
{
    switch (rmType)
    {
    case RmMainWindow:
        return LockingAppType::MainWindow;
    case RmOtherWindow:
        return LockingAppType::OtherWindow;
    case RmService:
        return LockingAppType::Service;
    case RmExplorer:
        return LockingAppType::Explorer;
    case RmConsole:
        return LockingAppType::Console;
    case RmCritical:
        return LockingAppType::Critical;
    case RmUnknownApp:
    default:
        return LockingAppType::Unknown;
    }
}
#endif
} // namespace

Result<std::vector<LockingProcessInfo>> FileLockInspector::inspectPath(
    const std::filesystem::path& filePath) noexcept
{
    try
    {
        if (filePath.empty())
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "FileLockInspector::inspectPath path must not be empty");
        }
        std::vector<std::filesystem::path> single;
        single.push_back(filePath);
        return inspectPaths(single);
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to allocate path vector");
    }
}

Result<std::vector<LockingProcessInfo>> FileLockInspector::inspectPaths(
    const std::vector<std::filesystem::path>& filePaths) noexcept
{
    try
    {
        if (filePaths.empty())
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "FileLockInspector::inspectPaths requires at least one path");
        }

#ifdef _WIN32
        DWORD sessionHandle = 0;
        WCHAR sessionKey[CCH_RM_SESSION_KEY + 1]{};
        const DWORD startErr = ::RmStartSession(&sessionHandle, 0, sessionKey);
        if (startErr != ERROR_SUCCESS)
        {
            return makeUnexpected(
                ErrorCode::DiagnosticsFailed,
                "RmStartSession failed",
                static_cast<std::int64_t>(startErr));
        }

        struct RmSessionGuard
        {
            DWORD handle{0};
            ~RmSessionGuard() noexcept
            {
                ::RmEndSession(handle);
            }
        } sessionGuard{sessionHandle};

        std::vector<std::wstring> widePaths;
        widePaths.reserve(filePaths.size());
        std::vector<LPCWSTR> rawPointers;
        rawPointers.reserve(filePaths.size());

        for (const auto& p : filePaths)
        {
            if (p.empty())
            {
                return makeUnexpected(ErrorCode::InvalidArgument, "FileLockInspector::inspectPaths contains empty path");
            }
            std::error_code       ec;
            std::filesystem::path normalized = std::filesystem::weakly_canonical(p, ec);
            if (ec || normalized.empty())
            {
                normalized = std::filesystem::absolute(p, ec);
                if (ec || normalized.empty())
                {
                    normalized = p;
                }
            }
            widePaths.push_back(normalized.wstring());
            rawPointers.push_back(widePaths.back().c_str());
        }

        const DWORD regErr = ::RmRegisterResources(
            sessionHandle,
            static_cast<UINT>(rawPointers.size()),
            rawPointers.data(),
            0,
            nullptr,
            0,
            nullptr);
        if (regErr != ERROR_SUCCESS)
        {
            return makeUnexpected(
                ErrorCode::DiagnosticsFailed,
                "RmRegisterResources failed",
                static_cast<std::int64_t>(regErr));
        }

        UINT                        nProcInfoNeeded = 0;
        UINT                        nProcInfo       = 0;
        DWORD                       dwRebootReasons = RmRebootReasonNone;
        std::vector<RM_PROCESS_INFO> rmInfos;

        DWORD listErr = ::RmGetList(sessionHandle, &nProcInfoNeeded, &nProcInfo, nullptr, &dwRebootReasons);
        for (int attempt = 0; attempt < 8 && listErr == ERROR_MORE_DATA; ++attempt)
        {
            nProcInfo = nProcInfoNeeded + 4u;
            rmInfos.resize(nProcInfo);
            listErr = ::RmGetList(sessionHandle, &nProcInfoNeeded, &nProcInfo, rmInfos.data(), &dwRebootReasons);
        }

        if (listErr != ERROR_SUCCESS)
        {
            return makeUnexpected(
                ErrorCode::DiagnosticsFailed,
                "RmGetList failed",
                static_cast<std::int64_t>(listErr));
        }

        std::vector<LockingProcessInfo> results;
        results.reserve(nProcInfo);
        std::unordered_set<std::uint64_t> seenKeys;

        for (UINT i = 0; i < nProcInfo; ++i)
        {
            const RM_PROCESS_INFO& rmInfo = rmInfos[i];
            const std::uint32_t    pid    = static_cast<std::uint32_t>(rmInfo.Process.dwProcessId);
            const std::uint64_t    ctime  = filetimeToUint64(rmInfo.Process.ProcessStartTime);
            const std::uint64_t    dedup  = (static_cast<std::uint64_t>(pid) << 32u) ^ ctime;
            if (!seenKeys.insert(dedup).second)
            {
                continue;
            }

            LockingProcessInfo out;
            out.processId              = pid;
            out.processCreateTime100ns = ctime;
            out.applicationName        = Internal::wideToUtf8(rmInfo.strAppName);
            out.serviceShortName       = Internal::wideToUtf8(rmInfo.strServiceShortName);
            out.appType                = mapRmAppType(rmInfo.ApplicationType);
            out.restartable            = (rmInfo.bRestartable != FALSE);

            if (auto procInfo = Internal::queryRawProcessInfo(pid))
            {
                out.executablePath = std::move(procInfo->executablePath);
                if (out.processCreateTime100ns == 0)
                {
                    out.processCreateTime100ns = procInfo->createTime100ns;
                }
            }

            results.push_back(std::move(out));
        }

        return results;
#elif defined(__linux__)
        std::unordered_set<std::string> targets;
        for (const auto& p : filePaths)
        {
            if (p.empty())
            {
                return makeUnexpected(ErrorCode::InvalidArgument, "FileLockInspector::inspectPaths contains empty path");
            }
            std::error_code ec;
            auto canon = std::filesystem::weakly_canonical(p, ec);
            targets.insert((ec || canon.empty()) ? p.string() : canon.string());
        }

        std::vector<LockingProcessInfo> results;
        std::unordered_set<std::uint32_t> seenPids;
        std::error_code procEc;

        for (const auto& entry : std::filesystem::directory_iterator("/proc", procEc))
        {
            if (procEc)
            {
                break;
            }
            const std::string name = entry.path().filename().string();
            if (name.empty() || !std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isdigit(c) != 0; }))
            {
                continue;
            }

            std::uint32_t pid = 0;
            try
            {
                pid = static_cast<std::uint32_t>(std::stoul(name));
            }
            catch (...)
            {
                continue;
            }

            std::error_code fdEc;
            const auto fdDir = entry.path() / "fd";
            for (const auto& fdEntry : std::filesystem::directory_iterator(fdDir, fdEc))
            {
                if (fdEc)
                {
                    break;
                }
                std::error_code linkEc;
                const auto target = std::filesystem::read_symlink(fdEntry.path(), linkEc);
                if (linkEc)
                {
                    continue;
                }
                if (targets.contains(target.string()))
                {
                    if (seenPids.insert(pid).second)
                    {
                        LockingProcessInfo out;
                        out.processId = pid;
                        if (auto procInfo = Internal::queryRawProcessInfo(pid))
                        {
                            out.processCreateTime100ns = procInfo->createTime100ns;
                            out.executablePath         = std::move(procInfo->executablePath);
                            out.applicationName        = out.executablePath.filename().string();
                        }
                        results.push_back(std::move(out));
                    }
                    break;
                }
            }
        }

        return results;
#else
        // macOS and other POSIX systems: graceful no-op returning empty list.
        return std::vector<LockingProcessInfo>{};
#endif
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::DiagnosticsFailed, "Unexpected exception in FileLockInspector::inspectPaths");
    }
}

} // namespace Hes::IPC::Diagnostics

#endif // HES_IPC_HAS_DIAGNOSTICS
