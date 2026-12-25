#pragma once

#include <Hes/IPC/Core/Error.h>

#include <expected>

namespace Hes::IPC
{

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] inline std::unexpected<Error> makeUnexpected(
    ErrorCode code,
    std::string message = {},
    std::int64_t osErrorCode = 0) noexcept
{
    return std::unexpected(makeError(code, std::move(message), osErrorCode));
}

} // namespace Hes::IPC
