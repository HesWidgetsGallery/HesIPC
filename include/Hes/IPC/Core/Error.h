#pragma once

#include <Hes/IPC/Global.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace Hes::IPC
{

enum class ErrorCategory : std::uint8_t
{
    None              = 0,
    Usage             = 1,
    Transport         = 2,
    Protocol          = 3,
    Security          = 4,
    Synchronization   = 5,
    Process           = 6,
    ResourceOrIo      = 7,
    Cancelled         = 8,
};

enum class ErrorCode : std::uint32_t
{
    None = 0,
    InvalidArgument,
    FeatureDisabled,
    UnsupportedPlatform,

    // Transport / Connection
    EndpointInUse,
    ConnectionRefused,
    ConnectionReset,
    PeerDisconnected,
    Timeout,
    AccessDenied,

    // Framing / RPC Protocol
    FrameTooLarge,
    MalformedFrame,
    InvalidJson,
    ProtocolVersionMismatch,
    MethodNotFound,
    RemoteError,

    // Security / Identity
    SecuritySetupFailed,
    PeerVerificationFailed,
    UntrustedPeer,

    // Sync / Single Instance
    AlreadyLocked,
    MutexAbandoned,

    // Process / Diagnostics
    ProcessNotFound,
    PidReused,
    DiagnosticsFailed,

    // Generic / Lifecycle
    IoError,
    OutOfMemory,
    Cancelled,
};

struct Error
{
    ErrorCode     code{ErrorCode::None};
    ErrorCategory category{ErrorCategory::None};
    std::int64_t  osErrorCode{0};
    std::string   message;
};

[[nodiscard]] HES_IPC_API std::string_view errorCodeName(ErrorCode code) noexcept;
[[nodiscard]] HES_IPC_API std::string_view errorCategoryName(ErrorCategory category) noexcept;
[[nodiscard]] HES_IPC_API ErrorCategory    defaultCategoryFor(ErrorCode code) noexcept;

[[nodiscard]] HES_IPC_API Error makeError(
    ErrorCode code,
    std::string message = {},
    std::int64_t osErrorCode = 0) noexcept;

} // namespace Hes::IPC
