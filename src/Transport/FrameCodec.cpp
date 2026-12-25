#include <Hes/IPC/Transport/FrameCodec.h>

#include <algorithm>

namespace Hes::IPC::Transport
{

Result<std::array<std::byte, kFrameHeaderBytes>> encodeFrameLength(
    std::size_t payloadBytes,
    std::uint32_t maxFrameBytes) noexcept
{
    const std::uint32_t effectiveMax = std::clamp(maxFrameBytes, 1u, kHardMaxFrameBytes);
    if (payloadBytes == 0)
    {
        return std::unexpected(makeError(ErrorCode::MalformedFrame, "IPC frame payload cannot be empty"));
    }
    if (payloadBytes > effectiveMax)
    {
        return std::unexpected(makeError(ErrorCode::FrameTooLarge, "IPC frame payload exceeds maxFrameBytes limit"));
    }

    const auto len = static_cast<std::uint32_t>(payloadBytes);
    std::array<std::byte, kFrameHeaderBytes> hdr{
        static_cast<std::byte>(len & 0xFFu),
        static_cast<std::byte>((len >> 8u) & 0xFFu),
        static_cast<std::byte>((len >> 16u) & 0xFFu),
        static_cast<std::byte>((len >> 24u) & 0xFFu),
    };
    return hdr;
}

Result<std::uint32_t> decodeFrameLength(
    std::span<const std::byte, kFrameHeaderBytes> headerBytes,
    std::uint32_t maxFrameBytes) noexcept
{
    const std::uint32_t effectiveMax = std::clamp(maxFrameBytes, 1u, kHardMaxFrameBytes);
    const std::uint32_t len =
        static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(headerBytes[0])) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(headerBytes[1])) << 8u) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(headerBytes[2])) << 16u) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(headerBytes[3])) << 24u);

    if (len == 0)
    {
        return std::unexpected(makeError(ErrorCode::MalformedFrame, "Zero-length IPC frame rejected"));
    }
    if (len > effectiveMax)
    {
        return std::unexpected(makeError(ErrorCode::FrameTooLarge, "Incoming IPC frame length exceeds maxFrameBytes limit"));
    }
    return len;
}

} // namespace Hes::IPC::Transport
