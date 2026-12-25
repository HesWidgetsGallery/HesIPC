#pragma once

#include <Hes/IPC/Core/Result.h>

#include <cstdint>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace Hes::IPC::Internal
{

struct RawProcessInfo
{
    std::uint32_t         pid{0};
    std::uint64_t         createTime100ns{0};
    std::filesystem::path executablePath;
    std::string           userPrincipal;
    bool                  alive{false};
};

// Returns current user identity string (Windows: S-1-5-... SID; POSIX: numeric uid string).
[[nodiscard]] std::string currentUserPrincipal() noexcept;

// Queries OS kernel for process creation timestamp, image path, and user principal.
[[nodiscard]] Result<RawProcessInfo> queryRawProcessInfo(std::uint32_t pid) noexcept;

// Returns current process ID.
[[nodiscard]] std::uint32_t currentProcessId() noexcept;

#ifdef _WIN32
[[nodiscard]] std::wstring utf8ToWide(std::string_view utf8);
[[nodiscard]] std::string  wideToUtf8(std::wstring_view wide);

// RAII wrapper for explicit current-user SID DACL ("D:(A;;GA;;;<UserSID>)").
class CurrentUserSecurityAttributes
{
public:
    CurrentUserSecurityAttributes() noexcept = default;
    ~CurrentUserSecurityAttributes() noexcept;

    CurrentUserSecurityAttributes(const CurrentUserSecurityAttributes&)            = delete;
    CurrentUserSecurityAttributes& operator=(const CurrentUserSecurityAttributes&) = delete;

    [[nodiscard]] Result<void> initialize() noexcept;
    [[nodiscard]] SECURITY_ATTRIBUTES* get() noexcept { return m_initialized ? &m_sa : nullptr; }

private:
    SECURITY_ATTRIBUTES  m_sa{};
    PSECURITY_DESCRIPTOR m_sd{nullptr};
    bool                 m_initialized{false};
};
#else
// Returns/creates strict 0700 per-user runtime directory owned by geteuid() (never a symlink).
[[nodiscard]] Result<std::filesystem::path> ensureUserRuntimeDir() noexcept;
#endif

} // namespace Hes::IPC::Internal
