#include <Hes/IPC/Version.h>

extern "C" void HES_IPC_ABI_GATE_SYMBOL() noexcept
{
}

namespace Hes::IPC
{

std::uint32_t versionMajor() noexcept
{
    return HES_IPC_VERSION_MAJOR;
}

std::uint32_t versionMinor() noexcept
{
    return HES_IPC_VERSION_MINOR;
}

std::uint32_t versionPatch() noexcept
{
    return HES_IPC_VERSION_PATCH;
}

std::string_view versionString() noexcept
{
    return HES_IPC_VERSION_STRING;
}

std::uint64_t featureSetHash() noexcept
{
    return HES_IPC_FEATURE_SET_HASH;
}

} // namespace Hes::IPC
