#pragma once

#include <Hes/IPC/Global.h>

#include <cstdint>
#include <string_view>

extern "C" HES_IPC_API void HES_IPC_ABI_GATE_SYMBOL() noexcept;

namespace Hes::IPC
{

[[nodiscard]] HES_IPC_API std::uint32_t    versionMajor() noexcept;
[[nodiscard]] HES_IPC_API std::uint32_t    versionMinor() noexcept;
[[nodiscard]] HES_IPC_API std::uint32_t    versionPatch() noexcept;
[[nodiscard]] HES_IPC_API std::string_view versionString() noexcept;
[[nodiscard]] HES_IPC_API std::uint64_t    featureSetHash() noexcept;

namespace Detail
{
// Link-time ABI Feature-Set Hash gate: causes an immediate linker error if consumer headers
// were compiled with different HES_IPC_WITH_* switches than the linked HesIPC binary.
inline void requireMatchingFeatureSetSymbol() noexcept
{
    ::HES_IPC_ABI_GATE_SYMBOL();
}
} // namespace Detail

} // namespace Hes::IPC
