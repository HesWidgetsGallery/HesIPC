#pragma once

#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Global.h>

#if HES_IPC_HAS_DIAGNOSTICS

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Hes::IPC::Diagnostics
{

enum class LockingAppType : std::uint8_t
{
    Unknown      = 0,
    MainWindow   = 1,
    OtherWindow  = 2,
    Service      = 3,
    Explorer     = 4,
    Console      = 5,
    Critical     = 6,
};

struct LockingProcessInfo
{
    std::uint32_t         processId{0};
    std::uint64_t         processCreateTime100ns{0};
    std::string           applicationName;
    std::string           serviceShortName;
    std::filesystem::path executablePath;
    LockingAppType        appType{LockingAppType::Unknown};
    bool                  restartable{false};
};

// Diagnoses which processes currently hold open file handles on one or more locked files:
// - Windows: Powered by Windows Restart Manager API (RmStartSession / RmRegisterResources / RmGetList)
// - Linux:   Best-effort current-user /proc/<pid>/fd symlink scan
// - macOS:   Returns empty list (graceful no-op without failure)
class HES_IPC_API FileLockInspector
{
public:
    [[nodiscard]] static Result<std::vector<LockingProcessInfo>> inspectPaths(
        const std::vector<std::filesystem::path>& filePaths) noexcept;

    [[nodiscard]] static Result<std::vector<LockingProcessInfo>> inspectPath(
        const std::filesystem::path& filePath) noexcept;
};

} // namespace Hes::IPC::Diagnostics

#endif // HES_IPC_HAS_DIAGNOSTICS
