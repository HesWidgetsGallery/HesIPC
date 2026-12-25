#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace Hes::IPC::Internal
{

// Deterministic 64-bit FNV-1a hex digest (16 lowercase hex chars) — zero external crypto deps.
[[nodiscard]] std::string fnv1a64Hex(std::string_view input);

// Sanitizes an app/channel/lock identifier to safe [A-Za-z0-9._-] characters (max 48 chars).
[[nodiscard]] std::string sanitizeNameToken(std::string_view input, std::size_t maxLen = 48u);

} // namespace Hes::IPC::Internal
