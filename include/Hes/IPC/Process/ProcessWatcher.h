#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>

#if HES_IPC_HAS_PROCESS

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <stop_token>
#include <string>

namespace Hes::IPC::Process
{

// PID + OS creation timestamp token preventing PID-reuse false positives during handoff/restart.
// - Windows: createTime100ns is exact 64-bit FILETIME (100-nanosecond intervals since 1601-01-01 UTC)
// - Linux:   createTime100ns is /proc/<pid>/stat field 22 (starttime clock ticks since boot)
// - macOS:   createTime100ns is proc_bsdinfo start time in microseconds since epoch
struct ProcessToken
{
    std::uint32_t pid{0};
    std::uint64_t createTime100ns{0}; // 0 = skip creation-time match (best-effort PID only)
};

struct ProcessIdentity
{
    ProcessToken          token{};
    std::filesystem::path executablePath;
    std::string           userPrincipal;
};

enum class WaitOutcome : std::uint8_t
{
    Exited          = 0, // Target process exited cleanly or crashed
    AlreadyExited   = 1, // Target process was already gone before wait began
    PidReused       = 2, // PID now belongs to a different process (createTime mismatch -> original already exited!)
};

class HES_IPC_API ProcessWatcher
{
public:
    [[nodiscard]] static Result<ProcessIdentity> currentProcessIdentity() noexcept;
    [[nodiscard]] static Result<ProcessIdentity> queryProcessIdentity(std::uint32_t pid) noexcept;

    // Returns true ONLY if `token.pid` is alive AND (when token.createTime100ns != 0) matches creation time.
    [[nodiscard]] static Result<bool> isProcessAlive(const ProcessToken& token) noexcept;

    // Waits until target process exits (or PID is confirmed reused), with bounded timeout & stop_token.
    [[nodiscard]] static Result<WaitOutcome> waitForExit(
        const ProcessToken& token,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{15000},
        std::stop_token stopToken = {}) noexcept;
};

} // namespace Hes::IPC::Process

#endif // HES_IPC_HAS_PROCESS
