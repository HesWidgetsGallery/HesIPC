#include <Hes/IPC/Transport/Endpoint.h>

#include "Internal/HashUtil.h"
#include "Internal/PlatformSecurity.h"

namespace Hes::IPC::Transport
{

Result<Endpoint> makeUserEndpoint(
    std::string_view applicationName,
    std::string_view channelName) noexcept
{
    try
    {
        if (applicationName.empty())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "applicationName cannot be empty"));
        }

        const std::string appTok = Internal::sanitizeNameToken(applicationName, 32u);
        const std::string chTok  = Internal::sanitizeNameToken(channelName.empty() ? "default" : channelName, 24u);
        const std::string user   = Internal::currentUserPrincipal();
        const std::string hash   = Internal::fnv1a64Hex(
            std::string(applicationName) + "|" + std::string(channelName) + "|" + user);

#ifdef _WIN32
        Endpoint ep{};
        ep.scope         = EndpointScope::CurrentUser;
        ep.nativeAddress = "\\\\.\\pipe\\HesIPC_" + appTok + "_" + chTok + "_" + hash;
        return ep;
#else
        auto dir = Internal::ensureUserRuntimeDir();
        if (!dir) return std::unexpected(dir.error());

        // Keep Unix domain socket path well below sun_path 104-byte limit (macOS = 104, Linux = 108)
        const std::string fileName = appTok.substr(0, 16u) + "_" + hash.substr(0, 12u) + ".sock";
        const std::filesystem::path fullPath = *dir / fileName;
        const std::string utf8 = fullPath.string();
        if (utf8.size() >= 100u)
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "Unix socket path exceeds 100-byte limit: " + utf8));
        }

        Endpoint ep{};
        ep.scope         = EndpointScope::CurrentUser;
        ep.nativeAddress = utf8;
        return ep;
#endif
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::IoError, ex.what()));
    }
}

Result<Endpoint> makeCustomEndpoint(std::string_view nativeAddress) noexcept
{
    try
    {
        if (nativeAddress.empty())
        {
            return std::unexpected(makeError(ErrorCode::InvalidArgument, "nativeAddress cannot be empty"));
        }
#ifdef _WIN32
        if (!nativeAddress.starts_with("\\\\.\\pipe\\"))
        {
            return std::unexpected(makeError(
                ErrorCode::InvalidArgument,
                "Windows custom pipe address must start with '\\\\.\\pipe\\'"));
        }
#else
        if (nativeAddress.size() >= 104u)
        {
            return std::unexpected(makeError(
                ErrorCode::InvalidArgument,
                "POSIX Unix socket path exceeds 103 bytes"));
        }
#endif
        return Endpoint{
            .scope         = EndpointScope::CustomPath,
            .nativeAddress = std::string(nativeAddress),
        };
    }
    catch (const std::exception& ex)
    {
        return std::unexpected(makeError(ErrorCode::InvalidArgument, ex.what()));
    }
}

} // namespace Hes::IPC::Transport
