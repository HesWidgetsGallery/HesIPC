#include "Internal/HashUtil.h"

#include <algorithm>
#include <cctype>

namespace Hes::IPC::Internal
{

std::string fnv1a64Hex(std::string_view input)
{
    std::uint64_t h = 14695981039346656037ull;
    for (const unsigned char b : input)
    {
        h ^= static_cast<std::uint64_t>(b);
        h *= 1099511628211ull;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i)
    {
        out[static_cast<std::size_t>(i)] = kHex[h & 0x0Full];
        h >>= 4u;
    }
    return out;
}

std::string sanitizeNameToken(std::string_view input, std::size_t maxLen)
{
    std::string out;
    out.reserve(std::min(input.size(), maxLen));
    for (const char c : input)
    {
        if (out.size() >= maxLen) break;
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '-' || c == '_' || c == '.')
        {
            out.push_back(c);
        }
        else
        {
            out.push_back('_');
        }
    }
    if (out.empty()) out = "default";
    return out;
}

} // namespace Hes::IPC::Internal
