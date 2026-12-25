#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>
#include <Hes/IPC/Transport/Endpoint.h>

#if HES_IPC_HAS_SYNC

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Hes::IPC::Sync
{

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_PUSH

struct ActivationEvent
{
    Transport::PeerIdentity  sender;
    std::vector<std::string> arguments;
};

using ActivationCallback = std::function<void(const ActivationEvent&)>;

struct SingleInstanceOptions
{
    std::string               applicationId; // Unique app identifier (e.g. "com.hes.gallery")
    ActivationCallback        onSecondaryActivated; // Invoked on background thread when a secondary launch sends args
    std::chrono::milliseconds handoffTimeout{std::chrono::milliseconds{3000}};
};

// Desktop single-instance guard with secondary-launch CLI argument forwarding:
// - Primary instance acquires NamedMutex and starts a local IPC listener for incoming activation args.
// - Secondary instance detects existing lock (isPrimary() == false) and can call notifyPrimary(args).
class HES_IPC_API SingleInstanceGuard
{
public:
    SingleInstanceGuard() noexcept;
    ~SingleInstanceGuard() noexcept;
    SingleInstanceGuard(SingleInstanceGuard&&) noexcept;
    SingleInstanceGuard& operator=(SingleInstanceGuard&&) noexcept;
    SingleInstanceGuard(const SingleInstanceGuard&)            = delete;
    SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;

    [[nodiscard]] static Result<SingleInstanceGuard> create(SingleInstanceOptions options) noexcept;

    [[nodiscard]] bool isPrimary() const noexcept;

    // For secondary instances (isPrimary() == false): forwards CLI arguments to the live primary instance.
    [[nodiscard]] Result<void> notifyPrimary(const std::vector<std::string>& arguments) const noexcept;

    void close() noexcept;

    struct Impl;

private:
    explicit SingleInstanceGuard(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> m_impl;
};

HES_IPC_DISABLE_DLL_INTERFACE_WARNING_POP

} // namespace Hes::IPC::Sync

#endif // HES_IPC_HAS_SYNC
