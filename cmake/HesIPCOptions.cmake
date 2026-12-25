# HesIPC component & build options, dependency validation, and Feature-Set Hash

set(_hes_ipc_is_top_level OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(_hes_ipc_is_top_level ON)
endif()

option(BUILD_SHARED_LIBS "Build HesIPC as a shared library" ON)

# --- Logical component trimming switches ---
option(HES_IPC_WITH_RPC         "Enable framed JSON-RPC 2.0 / structured RPC server & client" ON)
option(HES_IPC_WITH_SYNC        "Enable cross-process NamedMutex and SingleInstanceGuard"     ON)
option(HES_IPC_WITH_PROCESS     "Enable PID + creation-time anti-reuse ProcessWatcher"        ON)
option(HES_IPC_WITH_DIAGNOSTICS "Enable locked-file diagnostics (Windows Restart Manager)"    ON)

# --- Auxiliary options ---
option(HES_IPC_BUILD_TESTS       "Build HesIPC GoogleTest suite and hygiene gates" ${_hes_ipc_is_top_level})
option(HES_IPC_ENABLE_SANITIZERS "Enable ASan/UBSan where supported"               OFF)
option(HES_IPC_INSTALL           "Generate CMake install and package config rules" ${_hes_ipc_is_top_level})

# Normalize canonical 0/1 feature flags for Config.h.in & deterministic hash
function(_hes_ipc_norm_bool _in_var _out_var)
    if(${_in_var})
        set(${_out_var} 1 PARENT_SCOPE)
    else()
        set(${_out_var} 0 PARENT_SCOPE)
    endif()
endfunction()

_hes_ipc_norm_bool(HES_IPC_WITH_RPC         HES_IPC_HAS_RPC)
_hes_ipc_norm_bool(HES_IPC_WITH_SYNC        HES_IPC_HAS_SYNC)
_hes_ipc_norm_bool(HES_IPC_WITH_PROCESS     HES_IPC_HAS_PROCESS)
_hes_ipc_norm_bool(HES_IPC_WITH_DIAGNOSTICS HES_IPC_HAS_DIAGNOSTICS)

# Deterministic 64-bit Feature-Set Hash for link-time ABI gate
set(_hes_ipc_feature_spec
    "ABI=${PROJECT_VERSION_MAJOR};"
    "DIAG=${HES_IPC_HAS_DIAGNOSTICS};"
    "PROC=${HES_IPC_HAS_PROCESS};"
    "RPC=${HES_IPC_HAS_RPC};"
    "SYNC=${HES_IPC_HAS_SYNC};"
)
string(JOIN "" _hes_ipc_feature_string ${_hes_ipc_feature_spec})
string(SHA256 _hes_ipc_feature_sha256 "${_hes_ipc_feature_string}")
string(SUBSTRING "${_hes_ipc_feature_sha256}" 0 16 HES_IPC_FEATURE_SET_HASH)
