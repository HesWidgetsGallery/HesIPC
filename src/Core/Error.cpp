#include <Hes/IPC/Core/Error.h>

namespace Hes::IPC
{

std::string_view errorCodeName(ErrorCode code) noexcept
{
    switch (code)
    {
    case ErrorCode::None:                    return "None";
    case ErrorCode::InvalidArgument:         return "InvalidArgument";
    case ErrorCode::FeatureDisabled:         return "FeatureDisabled";
    case ErrorCode::UnsupportedPlatform:     return "UnsupportedPlatform";
    case ErrorCode::EndpointInUse:           return "EndpointInUse";
    case ErrorCode::ConnectionRefused:       return "ConnectionRefused";
    case ErrorCode::ConnectionReset:         return "ConnectionReset";
    case ErrorCode::PeerDisconnected:        return "PeerDisconnected";
    case ErrorCode::Timeout:                 return "Timeout";
    case ErrorCode::AccessDenied:            return "AccessDenied";
    case ErrorCode::FrameTooLarge:           return "FrameTooLarge";
    case ErrorCode::MalformedFrame:          return "MalformedFrame";
    case ErrorCode::InvalidJson:             return "InvalidJson";
    case ErrorCode::ProtocolVersionMismatch: return "ProtocolVersionMismatch";
    case ErrorCode::MethodNotFound:          return "MethodNotFound";
    case ErrorCode::RemoteError:             return "RemoteError";
    case ErrorCode::SecuritySetupFailed:     return "SecuritySetupFailed";
    case ErrorCode::PeerVerificationFailed:  return "PeerVerificationFailed";
    case ErrorCode::UntrustedPeer:           return "UntrustedPeer";
    case ErrorCode::AlreadyLocked:           return "AlreadyLocked";
    case ErrorCode::MutexAbandoned:          return "MutexAbandoned";
    case ErrorCode::ProcessNotFound:         return "ProcessNotFound";
    case ErrorCode::PidReused:               return "PidReused";
    case ErrorCode::DiagnosticsFailed:       return "DiagnosticsFailed";
    case ErrorCode::IoError:                 return "IoError";
    case ErrorCode::OutOfMemory:             return "OutOfMemory";
    case ErrorCode::Cancelled:               return "Cancelled";
    }
    return "Unknown";
}

std::string_view errorCategoryName(ErrorCategory category) noexcept
{
    switch (category)
    {
    case ErrorCategory::None:            return "None";
    case ErrorCategory::Usage:           return "Usage";
    case ErrorCategory::Transport:       return "Transport";
    case ErrorCategory::Protocol:        return "Protocol";
    case ErrorCategory::Security:        return "Security";
    case ErrorCategory::Synchronization: return "Synchronization";
    case ErrorCategory::Process:         return "Process";
    case ErrorCategory::ResourceOrIo:    return "ResourceOrIo";
    case ErrorCategory::Cancelled:       return "Cancelled";
    }
    return "Unknown";
}

ErrorCategory defaultCategoryFor(ErrorCode code) noexcept
{
    switch (code)
    {
    case ErrorCode::None:
        return ErrorCategory::None;
    case ErrorCode::InvalidArgument:
    case ErrorCode::FeatureDisabled:
    case ErrorCode::UnsupportedPlatform:
        return ErrorCategory::Usage;
    case ErrorCode::EndpointInUse:
    case ErrorCode::ConnectionRefused:
    case ErrorCode::ConnectionReset:
    case ErrorCode::PeerDisconnected:
    case ErrorCode::Timeout:
        return ErrorCategory::Transport;
    case ErrorCode::FrameTooLarge:
    case ErrorCode::MalformedFrame:
    case ErrorCode::InvalidJson:
    case ErrorCode::ProtocolVersionMismatch:
    case ErrorCode::MethodNotFound:
    case ErrorCode::RemoteError:
        return ErrorCategory::Protocol;
    case ErrorCode::AccessDenied:
    case ErrorCode::SecuritySetupFailed:
    case ErrorCode::PeerVerificationFailed:
    case ErrorCode::UntrustedPeer:
        return ErrorCategory::Security;
    case ErrorCode::AlreadyLocked:
    case ErrorCode::MutexAbandoned:
        return ErrorCategory::Synchronization;
    case ErrorCode::ProcessNotFound:
    case ErrorCode::PidReused:
    case ErrorCode::DiagnosticsFailed:
        return ErrorCategory::Process;
    case ErrorCode::IoError:
    case ErrorCode::OutOfMemory:
        return ErrorCategory::ResourceOrIo;
    case ErrorCode::Cancelled:
        return ErrorCategory::Cancelled;
    }
    return ErrorCategory::ResourceOrIo;
}

Error makeError(ErrorCode code, std::string message, std::int64_t osErrorCode) noexcept
{
    try
    {
        return Error{
            .code        = code,
            .category    = defaultCategoryFor(code),
            .osErrorCode = osErrorCode,
            .message     = message.empty() ? std::string(errorCodeName(code)) : std::move(message),
        };
    }
    catch (...)
    {
        return Error{code, defaultCategoryFor(code), osErrorCode, {}};
    }
}

} // namespace Hes::IPC
