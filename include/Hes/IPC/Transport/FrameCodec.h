#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Hes::IPC::Transport
{

inline constexpr std::size_t   kFrameHeaderBytes      = 4u;
inline constexpr std::uint32_t kDefaultMaxFrameBytes  = 1024u * 1024u;       // 1 MiB default
inline constexpr std::uint32_t kHardMaxFrameBytes     = 16u * 1024u * 1024u; // 16 MiB hard ceiling

// Encodes a 4-byte little-endian frame length header, rejecting empty or oversized frames.
[[nodiscard]] HES_IPC_API Result<std::array<std::byte, kFrameHeaderBytes>> encodeFrameLength(
    std::size_t payloadBytes,
    std::uint32_t maxFrameBytes = kDefaultMaxFrameBytes) noexcept;

// Decodes and validates a 4-byte little-endian frame length header against maxFrameBytes.
[[nodiscard]] HES_IPC_API Result<std::uint32_t> decodeFrameLength(
    std::span<const std::byte, kFrameHeaderBytes> headerBytes,
    std::uint32_t maxFrameBytes = kDefaultMaxFrameBytes) noexcept;

} // namespace Hes::IPC::Transport
