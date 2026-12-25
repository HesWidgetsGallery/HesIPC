#include <Hes/IPC/Sync/NamedMutex.h>

#if HES_IPC_HAS_SYNC

#include "Internal/HashUtil.h"
#include "Internal/PlatformSecurity.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace Hes::IPC::Sync
{

namespace
{
// Process-local lock registry ensures consistent non-reentrant semantics across threads
// and even on the same thread (Win32 kernel mutexes are otherwise re-entrant per thread).
struct LocalLockRegistry
{
    std::mutex                      mutex;
    std::condition_variable         cv;
    std::unordered_set<std::string> heldKeys;

    bool tryReserve(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return heldKeys.insert(key).second;
    }

    enum class WaitResult
    {
        Acquired,
        Timeout,
        Cancelled,
    };

    WaitResult waitReserve(
        const std::string& key,
        std::chrono::steady_clock::time_point deadline,
        std::stop_token stopToken)
    {
        std::unique_lock<std::mutex> lock(mutex);
        std::stop_callback onStop(stopToken, [this]() noexcept {
            cv.notify_all();
        });

        while (true)
        {
            if (stopToken.stop_requested())
            {
                return WaitResult::Cancelled;
            }
            if (heldKeys.insert(key).second)
            {
                return WaitResult::Acquired;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline)
            {
                return WaitResult::Timeout;
            }
            const auto slice = (std::min)(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now),
                std::chrono::milliseconds{25});
            cv.wait_for(lock, slice);
        }
    }

    void release(const std::string& key) noexcept
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            heldKeys.erase(key);
        }
        cv.notify_all();
    }
};

LocalLockRegistry& localRegistry() noexcept
{
    static LocalLockRegistry registry;
    return registry;
}

std::string makeCanonicalLockKey(std::string_view lockName)
{
    const std::string clean = Internal::sanitizeNameToken(lockName, 40u);
    const std::string hash  = Internal::fnv1a64Hex(lockName);
    return "HesIPC_Lock_" + clean + "_" + hash;
}

#ifdef _WIN32
Result<std::unique_ptr<NamedMutex::Impl>> acquirePlatformMutex(
    const std::string& canonicalKey,
    bool blocking,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept;
#else
Result<std::unique_ptr<NamedMutex::Impl>> acquirePlatformMutex(
    const std::string& canonicalKey,
    bool blocking,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept;
#endif
} // namespace

struct NamedMutex::Impl
{
    std::string canonicalKey;
    bool        owned{false};
    bool        recoveredFromAbandoned{false};
#ifdef _WIN32
    HANDLE handle{nullptr};
#else
    int fd{-1};
#endif

    void release() noexcept
    {
        if (!owned)
        {
#ifdef _WIN32
            if (handle != nullptr)
            {
                ::CloseHandle(handle);
                handle = nullptr;
            }
#else
            if (fd >= 0)
            {
                ::close(fd);
                fd = -1;
            }
#endif
            return;
        }

#ifdef _WIN32
        if (handle != nullptr)
        {
            ::ReleaseMutex(handle);
            ::CloseHandle(handle);
            handle = nullptr;
        }
#else
        if (fd >= 0)
        {
            ::flock(fd, LOCK_UN);
            ::close(fd);
            fd = -1;
        }
#endif
        owned                  = false;
        recoveredFromAbandoned = false;
        if (!canonicalKey.empty())
        {
            localRegistry().release(canonicalKey);
        }
    }

    ~Impl() noexcept { release(); }
};

namespace
{
#ifdef _WIN32
Result<std::unique_ptr<NamedMutex::Impl>> acquirePlatformMutex(
    const std::string& canonicalKey,
    bool blocking,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    try
    {
        Internal::CurrentUserSecurityAttributes sa;
        if (auto saRes = sa.initialize(); !saRes)
        {
            return std::unexpected(saRes.error());
        }

        const std::wstring nativeName = Internal::utf8ToWide("Local\\" + canonicalKey);
        HANDLE h = ::CreateMutexW(sa.get(), FALSE, nativeName.c_str());
        if (h == nullptr)
        {
            const DWORD err = ::GetLastError();
            return makeUnexpected(
                err == ERROR_ACCESS_DENIED ? ErrorCode::AccessDenied : ErrorCode::IoError,
                "CreateMutexW failed for lock '" + canonicalKey + "'",
                static_cast<std::int64_t>(err));
        }

        while (true)
        {
            if (stopToken.stop_requested())
            {
                ::CloseHandle(h);
                return makeUnexpected(ErrorCode::Cancelled, "NamedMutex::acquire cancelled");
            }

            DWORD waitMs = 0;
            if (blocking)
            {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                {
                    ::CloseHandle(h);
                    return makeUnexpected(ErrorCode::Timeout, "NamedMutex::acquire timed out");
                }
                const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                waitMs = static_cast<DWORD>((std::min<long long>)(rem, 25LL));
            }

            const DWORD waitRes = ::WaitForSingleObject(h, waitMs);
            if (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_ABANDONED)
            {
                auto impl = std::make_unique<NamedMutex::Impl>();
                impl->canonicalKey           = canonicalKey;
                impl->handle                 = h;
                impl->owned                  = true;
                impl->recoveredFromAbandoned = (waitRes == WAIT_ABANDONED);
                return impl;
            }
            if (waitRes == WAIT_TIMEOUT)
            {
                if (!blocking)
                {
                    ::CloseHandle(h);
                    return makeUnexpected(ErrorCode::AlreadyLocked, "NamedMutex is already held");
                }
                continue;
            }

            const DWORD err = ::GetLastError();
            ::CloseHandle(h);
            return makeUnexpected(
                ErrorCode::IoError,
                "WaitForSingleObject failed on NamedMutex",
                static_cast<std::int64_t>(err));
        }
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to allocate NamedMutex::Impl");
    }
}
#else
Result<std::unique_ptr<NamedMutex::Impl>> acquirePlatformMutex(
    const std::string& canonicalKey,
    bool blocking,
    std::chrono::steady_clock::time_point deadline,
    std::stop_token stopToken) noexcept
{
    try
    {
        auto dirRes = Internal::ensureUserRuntimeDir();
        if (!dirRes)
        {
            return std::unexpected(dirRes.error());
        }

        const std::filesystem::path lockFile = (*dirRes) / (canonicalKey + ".lock");
        const int fd = ::open(lockFile.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd < 0)
        {
            const int err = errno;
            return makeUnexpected(
                err == EACCES ? ErrorCode::AccessDenied : ErrorCode::IoError,
                "open() failed for lock file: " + lockFile.string(),
                err);
        }
        (void)::fchmod(fd, 0600);

        while (true)
        {
            if (stopToken.stop_requested())
            {
                ::close(fd);
                return makeUnexpected(ErrorCode::Cancelled, "NamedMutex::acquire cancelled");
            }

            if (::flock(fd, LOCK_EX | LOCK_NB) == 0)
            {
                auto impl = std::make_unique<NamedMutex::Impl>();
                impl->canonicalKey           = canonicalKey;
                impl->fd                     = fd;
                impl->owned                  = true;
                impl->recoveredFromAbandoned = false;
                return impl;
            }

            const int err = errno;
            if (err == EINTR)
            {
                continue;
            }
            if (err == EWOULDBLOCK || err == EAGAIN)
            {
                if (!blocking)
                {
                    ::close(fd);
                    return makeUnexpected(ErrorCode::AlreadyLocked, "NamedMutex is already held");
                }
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                {
                    ::close(fd);
                    return makeUnexpected(ErrorCode::Timeout, "NamedMutex::acquire timed out");
                }
                const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
                std::this_thread::sleep_for((std::min)(rem, std::chrono::milliseconds{20}));
                continue;
            }

            ::close(fd);
            return makeUnexpected(ErrorCode::IoError, "flock() failed on NamedMutex", err);
        }
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to allocate NamedMutex::Impl");
    }
}
#endif
} // namespace

NamedMutex::NamedMutex() noexcept = default;

NamedMutex::NamedMutex(std::unique_ptr<Impl> impl) noexcept
    : m_impl(std::move(impl))
{
}

NamedMutex::~NamedMutex() noexcept = default;
NamedMutex::NamedMutex(NamedMutex&&) noexcept            = default;
NamedMutex& NamedMutex::operator=(NamedMutex&&) noexcept = default;

Result<NamedMutex> NamedMutex::tryAcquire(std::string_view lockName) noexcept
{
    try
    {
        if (lockName.empty())
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "NamedMutex lockName must not be empty");
        }

        const std::string key = makeCanonicalLockKey(lockName);
        if (!localRegistry().tryReserve(key))
        {
            return makeUnexpected(ErrorCode::AlreadyLocked, "NamedMutex is already held in this process");
        }

        auto implRes = acquirePlatformMutex(key, false, std::chrono::steady_clock::now(), {});
        if (!implRes)
        {
            localRegistry().release(key);
            return std::unexpected(implRes.error());
        }

        return NamedMutex(std::move(*implRes));
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to acquire NamedMutex");
    }
}

Result<NamedMutex> NamedMutex::acquire(
    std::string_view lockName,
    std::chrono::milliseconds timeout,
    std::stop_token stopToken) noexcept
{
    try
    {
        if (lockName.empty())
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "NamedMutex lockName must not be empty");
        }
        if (timeout.count() < 0)
        {
            return makeUnexpected(ErrorCode::InvalidArgument, "NamedMutex timeout must be non-negative");
        }

        const std::string key = makeCanonicalLockKey(lockName);
        const auto deadline   = std::chrono::steady_clock::now() + timeout;

        const auto localWait = localRegistry().waitReserve(key, deadline, stopToken);
        if (localWait == LocalLockRegistry::WaitResult::Cancelled)
        {
            return makeUnexpected(ErrorCode::Cancelled, "NamedMutex::acquire cancelled");
        }
        if (localWait == LocalLockRegistry::WaitResult::Timeout)
        {
            return makeUnexpected(ErrorCode::Timeout, "NamedMutex::acquire timed out");
        }

        auto implRes = acquirePlatformMutex(key, true, deadline, stopToken);
        if (!implRes)
        {
            localRegistry().release(key);
            return std::unexpected(implRes.error());
        }

        return NamedMutex(std::move(*implRes));
    }
    catch (...)
    {
        return makeUnexpected(ErrorCode::OutOfMemory, "Failed to acquire NamedMutex");
    }
}

bool NamedMutex::isOwned() const noexcept
{
    return m_impl && m_impl->owned;
}

bool NamedMutex::wasRecoveredFromAbandoned() const noexcept
{
    return m_impl && m_impl->owned && m_impl->recoveredFromAbandoned;
}

void NamedMutex::release() noexcept
{
    if (m_impl)
    {
        m_impl->release();
    }
}

} // namespace Hes::IPC::Sync

#endif // HES_IPC_HAS_SYNC
