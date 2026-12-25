#include "Internal/PlatformSecurity.h"

#include <vector>

#ifdef _WIN32
#include <sddl.h>
#else
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <limits.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#include <sys/proc.h>
#endif
#endif

namespace Hes::IPC::Internal
{

std::uint32_t currentProcessId() noexcept
{
#ifdef _WIN32
    return static_cast<std::uint32_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint32_t>(::getpid());
#endif
}

#ifdef _WIN32

std::wstring utf8ToWide(std::string_view utf8)
{
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string wideToUtf8(std::wstring_view wide)
{
    if (wide.empty()) return {};
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

namespace
{
std::string queryTokenUserSid(HANDLE hProcess) noexcept
{
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(hProcess, TOKEN_QUERY, &hToken))
    {
        return {};
    }
    DWORD needed = 0;
    GetTokenInformation(hToken, TokenUser, nullptr, 0, &needed);
    std::string sidStr;
    if (needed > 0)
    {
        std::vector<std::byte> buf(needed);
        if (GetTokenInformation(hToken, TokenUser, buf.data(), needed, &needed))
        {
            const auto* tu = reinterpret_cast<const TOKEN_USER*>(buf.data());
            LPSTR rawSid   = nullptr;
            if (ConvertSidToStringSidA(tu->User.Sid, &rawSid) && rawSid != nullptr)
            {
                sidStr = rawSid;
                LocalFree(rawSid);
            }
        }
    }
    CloseHandle(hToken);
    return sidStr;
}
} // namespace

std::string currentUserPrincipal() noexcept
{
    try
    {
        std::string sid = queryTokenUserSid(GetCurrentProcess());
        return sid.empty() ? std::string("default") : sid;
    }
    catch (...)
    {
        return "default";
    }
}

CurrentUserSecurityAttributes::~CurrentUserSecurityAttributes() noexcept
{
    if (m_sd != nullptr)
    {
        LocalFree(m_sd);
        m_sd = nullptr;
    }
    m_initialized = false;
}

Result<void> CurrentUserSecurityAttributes::initialize() noexcept
{
    try
    {
        if (m_sd != nullptr)
        {
            LocalFree(m_sd);
            m_sd = nullptr;
        }
        m_initialized = false;

        const std::string sid = currentUserPrincipal();
        if (sid.empty() || sid == "default")
        {
            return std::unexpected(makeError(
                ErrorCode::SecuritySetupFailed,
                "Failed to resolve current user SID for DACL"));
        }

        // Strict DACL: grant GENERIC_ALL exclusively to current user SID
        const std::string sddl = "D:(A;;GA;;;" + sid + ")";
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(
                sddl.c_str(), SDDL_REVISION_1, &m_sd, nullptr))
        {
            return std::unexpected(makeError(
                ErrorCode::SecuritySetupFailed,
                "ConvertStringSecurityDescriptorToSecurityDescriptorA failed",
                static_cast<std::int64_t>(GetLastError())));
        }

        m_sa.nLength              = sizeof(SECURITY_ATTRIBUTES);
        m_sa.lpSecurityDescriptor = m_sd;
        m_sa.bInheritHandle       = FALSE;
        m_initialized             = true;
        return {};
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::SecuritySetupFailed, ex.what()));
    }
}

Result<RawProcessInfo> queryRawProcessInfo(std::uint32_t pid) noexcept
{
    try
    {
        if (pid == 0)
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "PID must be non-zero"));
        }

        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (hProc == nullptr)
        {
            const DWORD err = GetLastError();
            if (err == ERROR_INVALID_PARAMETER)
            {
                return std::unexpected(makeError(ErrorCode::ProcessNotFound, "Process does not exist", err));
            }
            if (err == ERROR_ACCESS_DENIED)
            {
                return std::unexpected(makeError(ErrorCode::AccessDenied, "Access denied querying process", err));
            }
            return std::unexpected(makeError(ErrorCode::ProcessNotFound, "OpenProcess failed", err));
        }

        RawProcessInfo info{};
        info.pid = pid;

        DWORD exitCode = 0;
        if (GetExitCodeProcess(hProc, &exitCode))
        {
            info.alive = (exitCode == STILL_ACTIVE);
        }

        FILETIME ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
        if (GetProcessTimes(hProc, &ftCreate, &ftExit, &ftKernel, &ftUser))
        {
            info.createTime100ns =
                (static_cast<std::uint64_t>(ftCreate.dwHighDateTime) << 32u) |
                static_cast<std::uint64_t>(ftCreate.dwLowDateTime);
        }

        std::wstring pathBuf(1024, L'\0');
        DWORD        pathLen = static_cast<DWORD>(pathBuf.size());
        if (QueryFullProcessImageNameW(hProc, 0, pathBuf.data(), &pathLen))
        {
            pathBuf.resize(pathLen);
            info.executablePath = std::filesystem::path(pathBuf);
        }

        info.userPrincipal = queryTokenUserSid(hProc);
        CloseHandle(hProc);

        if (!info.alive)
        {
            return std::unexpected(makeError(ErrorCode::ProcessNotFound, "Process has already exited"));
        }
        return info;
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

#else // POSIX (Linux / macOS)

std::string currentUserPrincipal() noexcept
{
    try
    {
        return std::to_string(static_cast<unsigned long>(::geteuid()));
    }
    catch (...)
    {
        return "0";
    }
}

Result<std::filesystem::path> ensureUserRuntimeDir() noexcept
{
    try
    {
        std::filesystem::path base;
        if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg != nullptr && xdg[0] != '\0')
        {
            base = xdg;
        }
        else if (const char* tmp = std::getenv("TMPDIR"); tmp != nullptr && tmp[0] != '\0')
        {
            base = tmp;
        }
        else
        {
            base = "/tmp";
        }
        // Keep base directory short so Unix domain socket paths stay well within macOS 104-byte sun_path limit.
        if (base.string().size() > 48u)
        {
            base = "/tmp";
        }

        const uid_t uid = ::geteuid();
        std::filesystem::path dir = base / ("hesipc_" + std::to_string(static_cast<unsigned long>(uid)));

        if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST)
        {
            return std::unexpected(makeError(
                ErrorCode::SecuritySetupFailed,
                "Failed to create per-user HesIPC runtime directory",
                errno));
        }

        struct stat st{};
        if (::lstat(dir.c_str(), &st) != 0)
        {
            return std::unexpected(makeError(
                ErrorCode::SecuritySetupFailed,
                "Failed to lstat HesIPC runtime directory",
                errno));
        }
        if (!S_ISDIR(st.st_mode) || S_ISLNK(st.st_mode) || st.st_uid != uid)
        {
            return std::unexpected(makeError(
                ErrorCode::SecuritySetupFailed,
                "HesIPC runtime directory ownership/type verification failed (possible symlink hijack)"));
        }
        if ((st.st_mode & 0077) != 0)
        {
            (void)::chmod(dir.c_str(), 0700);
        }
        return dir;
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::SecuritySetupFailed, ex.what()));
    }
}

Result<RawProcessInfo> queryRawProcessInfo(std::uint32_t pid) noexcept
{
    try
    {
        if (pid == 0)
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "PID must be non-zero"));
        }

        if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH)
        {
            return std::unexpected(makeError(ErrorCode::ProcessNotFound, "Process does not exist", ESRCH));
        }

        RawProcessInfo info{};
        info.pid   = pid;
        info.alive = true;

#if defined(__APPLE__)
        struct proc_bsdinfo bsd{};
        const int sz = ::proc_pidinfo(
            static_cast<int>(pid), PROC_PIDTBSDINFO, 0, &bsd, static_cast<int>(sizeof(bsd)));
        if (sz <= 0)
        {
            return std::unexpected(makeError(ErrorCode::ProcessNotFound, "proc_pidinfo failed", errno));
        }
        if (bsd.pbi_status == SZOMB)
        {
            return std::unexpected(makeError(ErrorCode::ProcessNotFound, "Process is a zombie (already exited)"));
        }
        info.createTime100ns =
            static_cast<std::uint64_t>(bsd.pbi_start_tvsec) * 1000000ull +
            static_cast<std::uint64_t>(bsd.pbi_start_tvusec);
        info.userPrincipal = std::to_string(static_cast<unsigned long>(bsd.pbi_uid));

        char pathBuf[PROC_PIDPATHINFO_MAXSIZE]{};
        if (::proc_pidpath(static_cast<int>(pid), pathBuf, sizeof(pathBuf)) > 0)
        {
            info.executablePath = std::filesystem::path(pathBuf);
        }
        return info;
#else
        // Linux: parse /proc/<pid>/stat field 22 (starttime) after last ')'
        const std::string procDir = "/proc/" + std::to_string(pid);
        std::ifstream statFile(procDir + "/stat");
        if (!statFile)
        {
            return std::unexpected(makeError(ErrorCode::ProcessNotFound, "Failed to open /proc/<pid>/stat"));
        }
        std::string line;
        std::getline(statFile, line);
        const std::size_t rparen = line.rfind(')');
        if (rparen != std::string::npos && rparen + 2 < line.size())
        {
            std::istringstream iss(line.substr(rparen + 2));
            std::string tok;
            // Fields after comm start at field 3 (state); field 22 (starttime) is index 19 (0-based)
            for (int idx = 0; idx <= 19 && (iss >> tok); ++idx)
            {
                if (idx == 0 && tok == "Z")
                {
                    // Zombie process has already terminated!
                    return std::unexpected(makeError(ErrorCode::ProcessNotFound, "Process is a zombie (already exited)"));
                }
                if (idx == 19)
                {
                    info.createTime100ns = std::stoull(tok);
                }
            }
        }

        char exeBuf[PATH_MAX]{};
        const ssize_t exeLen = ::readlink((procDir + "/exe").c_str(), exeBuf, sizeof(exeBuf) - 1);
        if (exeLen > 0)
        {
            exeBuf[exeLen] = '\0';
            info.executablePath = std::filesystem::path(exeBuf);
        }

        struct stat st{};
        if (::stat(procDir.c_str(), &st) == 0)
        {
            info.userPrincipal = std::to_string(static_cast<unsigned long>(st.st_uid));
        }
        return info;
#endif
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

#endif

} // namespace Hes::IPC::Internal
