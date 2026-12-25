#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>

#if HES_IPC_HAS_SYNC

#include <chrono>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>

namespace Hes::IPC::Sync
{

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_PUSH

// Cross-process named exclusive lock:
// - Windows: Local\HesIPC_Lock_<hash> kernel mutex with current-user SID DACL (detects WAIT_ABANDONED)
// - POSIX:   0600 lock file under per-user runtime dir with flock(LOCK_EX) (kernel auto-releases on crash)
class HES_IPC_API NamedMutex
{
public:
    NamedMutex() noexcept;
    ~NamedMutex() noexcept;
    NamedMutex(NamedMutex&&) noexcept;
    NamedMutex& operator=(NamedMutex&&) noexcept;
    NamedMutex(const NamedMutex&)            = delete;
    NamedMutex& operator=(const NamedMutex&) = delete;

    // Non-blocking acquisition. Returns ErrorCode::AlreadyLocked if held by another live process.
    [[nodiscard]] static Result<NamedMutex> tryAcquire(std::string_view lockName) noexcept;

    // Blocking acquisition with timeout & cooperative stop_token cancellation.
    [[nodiscard]] static Result<NamedMutex> acquire(
        std::string_view lockName,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{5000},
        std::stop_token stopToken = {}) noexcept;

    [[nodiscard]] bool isOwned() const noexcept;
    // True on Windows if the previous owning process crashed without releasing the mutex (WAIT_ABANDONED).
    [[nodiscard]] bool wasRecoveredFromAbandoned() const noexcept;
    void               release() noexcept;

    struct Impl;

private:
    explicit NamedMutex(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_impl;
};

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_POP

} // namespace Hes::IPC::Sync

#endif // HES_IPC_HAS_SYNC
