// Deliberately include ONLY the umbrella public HesIPC header first,
// then verify ZERO Win32 / POSIX / nlohmann / Qt / Boost macro leakage!
#include <Hes/IPC/IPC.h>

#if defined(WINAPI) || defined(CreateFileW) || defined(HANDLE) || defined(PIPE_ACCESS_DUPLEX)
#error "HesIPC public headers leaked Win32 SDK macros!"
#endif

#if defined(AF_UNIX) || defined(SOCK_STREAM) || defined(SOL_SOCKET)
#error "HesIPC public headers leaked POSIX socket macros!"
#endif

#if defined(NLOHMANN_JSON_VERSION_MAJOR) || defined(INCLUDE_NLOHMANN_JSON_HPP_)
#error "HesIPC public headers leaked private nlohmann/json!"
#endif

#if defined(QT_VERSION) || defined(Q_OBJECT)
#error "HesIPC public headers leaked Qt macros!"
#endif

#if defined(BOOST_VERSION)
#error "HesIPC public headers leaked Boost macros!"
#endif

#include <gtest/gtest.h>

TEST(PublicHeaderPurityTest, ZeroThirdPartyOrOsHeaderLeakage)
{
    Hes::IPC::Detail::requireMatchingFeatureSetSymbol();
    EXPECT_EQ(Hes::IPC::versionMajor(), static_cast<std::uint32_t>(HES_IPC_VERSION_MAJOR));
    EXPECT_EQ(Hes::IPC::versionMinor(), static_cast<std::uint32_t>(HES_IPC_VERSION_MINOR));
    EXPECT_EQ(Hes::IPC::versionPatch(), static_cast<std::uint32_t>(HES_IPC_VERSION_PATCH));
    EXPECT_FALSE(Hes::IPC::versionString().empty());
    EXPECT_EQ(Hes::IPC::featureSetHash(), static_cast<std::uint64_t>(HES_IPC_FEATURE_SET_HASH));
}
