#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace Hes::IPC::Transport
{

enum class EndpointScope : std::uint8_t
{
    CurrentUser = 0, // Strict current-user SID DACL (Win) or 0700/0600 per-user socket dir (POSIX)
    CustomPath  = 1, // Explicit raw pipe name (\\.\pipe\...) or Unix socket filesystem path
};

struct Endpoint
{
    EndpointScope scope{EndpointScope::CurrentUser};
    std::string   nativeAddress; // Windows: \\.\pipe\<name> | POSIX: /path/to/<name>.sock
};

// OS kernel-verified peer process identity attached to every accepted LocalConnection.
struct PeerIdentity
{
    std::uint32_t         processId{0};
    std::uint64_t         processCreateTime100ns{0}; // Anti-PID-reuse creation timestamp (Windows FILETIME / POSIX start ticks/us)
    std::string           userPrincipal;             // Windows: S-1-5-... SID | POSIX: numeric uid string
    std::filesystem::path executablePath;            // Kernel-verified executable image path
    bool                  verified{false};
};

// Builds a deterministic, collision-resistant per-current-user local IPC endpoint:
// - Windows: \\.\pipe\HesIPC_<app>_<channel>_<16-hex-user-sid-hash>
// - POSIX:   <runtimeDir>/hesipc_<uid>/<app>_<channel>.sock
[[nodiscard]] HES_IPC_API Result<Endpoint> makeUserEndpoint(
    std::string_view applicationName,
    std::string_view channelName = "default") noexcept;

// Wraps an explicit platform endpoint path (e.g. \\.\pipe\MyCustomPipe or /tmp/my.sock).
[[nodiscard]] HES_IPC_API Result<Endpoint> makeCustomEndpoint(
    std::string_view nativeAddress) noexcept;

} // namespace Hes::IPC::Transport
