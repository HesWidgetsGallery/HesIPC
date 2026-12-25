cmake_minimum_required(VERSION 3.21)

project(HesIPC
    VERSION 1.0.0
    DESCRIPTION "HesOrg Cross-Platform C++23 Local IPC, Single-Instance Sync, Anti-Reuse Process Watch & Lock Diagnostics Library (Zero Qt)"
    LANGUAGES CXX
)

# Pure C++23 zero-Qt library: never inherit Qt AUTOMOC/AUTOUIC/AUTORCC from parent superprojects.
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR
   AND NOT CMAKE_CONFIGURATION_TYPES
   AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "HesIPC build configuration" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(HesIPCOptions)
include(HesIPCDependencies)

# ---------------------------------------------------------------------------
# Generate Feature Configuration Header (Config.h + Feature-Set Hash)
# ---------------------------------------------------------------------------
set(_hes_ipc_generated_include_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
file(MAKE_DIRECTORY "${_hes_ipc_generated_include_dir}/Hes/IPC")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Config.h.in"
    "${_hes_ipc_generated_include_dir}/Hes/IPC/Config.h"
    @ONLY
)

# ---------------------------------------------------------------------------
# Helper: Layer-Scoped Internal OBJECT Target (Strict Hidden Visibility)
# ---------------------------------------------------------------------------
function(hes_ipc_add_layer_object target_name)
    cmake_parse_arguments(ARG "" "" "SOURCES;PRIVATE_DIRS;PRIVATE_DEFS" ${ARGN})

    add_library(${target_name} OBJECT ${ARG_SOURCES})
    target_compile_features(${target_name} PRIVATE cxx_std_23)
    set_target_properties(${target_name} PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        POSITION_INDEPENDENT_CODE ON
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    target_include_directories(${target_name}
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${_hes_ipc_generated_include_dir}"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    if(ARG_PRIVATE_DIRS)
        target_include_directories(${target_name} SYSTEM PRIVATE ${ARG_PRIVATE_DIRS})
    endif()
    target_compile_definitions(${target_name} PRIVATE ${ARG_PRIVATE_DEFS})
    if(BUILD_SHARED_LIBS)
        target_compile_definitions(${target_name} PRIVATE HES_IPC_EXPORTS)
    else()
        target_compile_definitions(${target_name} PRIVATE HES_IPC_STATIC_DEFINE)
    endif()
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
        target_compile_definitions(${target_name} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
        if(HES_IPC_ENABLE_SANITIZERS)
            target_compile_options(${target_name} PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
        if(APPLE)
            target_compile_definitions(${target_name} PRIVATE _DARWIN_C_SOURCE)
            if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
                target_compile_options(${target_name} PRIVATE -fexperimental-library)
            endif()
        else()
            target_compile_definitions(${target_name} PRIVATE _GNU_SOURCE)
        endif()
        if(HES_IPC_ENABLE_SANITIZERS)
            target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        endif()
    endif()
endfunction()

set(_hes_ipc_all_objects "")

# ---------------------------------------------------------------------------
# Layer 1: Core (Error, Version, ABI Gate, Deterministic Hash & Endpoint Naming)
# ---------------------------------------------------------------------------
hes_ipc_add_layer_object(hes_ipc_core_obj
    SOURCES
        src/Core/Error.cpp
        src/Core/Version.cpp
        src/Internal/HashUtil.cpp
        src/Internal/PlatformSecurity.cpp
)
list(APPEND _hes_ipc_all_objects $<TARGET_OBJECTS:hes_ipc_core_obj>)

# ---------------------------------------------------------------------------
# Layer 2: Local Stream Transport (Windows Named Pipe w/ SID DACL / POSIX UDS)
# ---------------------------------------------------------------------------
if(WIN32)
    set(_hes_ipc_transport_platform_src src/Transport/LocalTransportWin.cpp)
else()
    set(_hes_ipc_transport_platform_src src/Transport/LocalTransportPosix.cpp)
endif()

hes_ipc_add_layer_object(hes_ipc_transport_obj
    SOURCES
        src/Transport/Endpoint.cpp
        src/Transport/FrameCodec.cpp
        ${_hes_ipc_transport_platform_src}
)
list(APPEND _hes_ipc_all_objects $<TARGET_OBJECTS:hes_ipc_transport_obj>)

# ---------------------------------------------------------------------------
# Layer 3: Framed JSON-RPC 2.0 / Structured RPC Server & Client
# ---------------------------------------------------------------------------
if(HES_IPC_WITH_RPC)
    hes_ipc_add_layer_object(hes_ipc_rpc_obj
        SOURCES
            src/Rpc/JsonRpc.cpp
            src/Rpc/RpcClient.cpp
            src/Rpc/RpcServer.cpp
        PRIVATE_DIRS
            "${HES_IPC_JSON_INCLUDE_DIR}"
    )
    list(APPEND _hes_ipc_all_objects $<TARGET_OBJECTS:hes_ipc_rpc_obj>)
endif()

# ---------------------------------------------------------------------------
# Layer 4: Cross-Process Synchronization (NamedMutex & SingleInstanceGuard)
# ---------------------------------------------------------------------------
if(HES_IPC_WITH_SYNC)
    hes_ipc_add_layer_object(hes_ipc_sync_obj
        SOURCES
            src/Sync/NamedMutex.cpp
            src/Sync/SingleInstanceGuard.cpp
    )
    list(APPEND _hes_ipc_all_objects $<TARGET_OBJECTS:hes_ipc_sync_obj>)
endif()

# ---------------------------------------------------------------------------
# Layer 5: Process Inspection & PID+CreateTime Anti-Reuse Watcher
# ---------------------------------------------------------------------------
if(HES_IPC_WITH_PROCESS)
    hes_ipc_add_layer_object(hes_ipc_process_obj
        SOURCES
            src/Process/ProcessWatcher.cpp
    )
    list(APPEND _hes_ipc_all_objects $<TARGET_OBJECTS:hes_ipc_process_obj>)
endif()

# ---------------------------------------------------------------------------
# Layer 6: File Lock Diagnostics (Windows Restart Manager / POSIX /proc)
# ---------------------------------------------------------------------------
if(HES_IPC_WITH_DIAGNOSTICS)
    hes_ipc_add_layer_object(hes_ipc_diag_obj
        SOURCES
            src/Diagnostics/FileLockInspector.cpp
    )
    list(APPEND _hes_ipc_all_objects $<TARGET_OBJECTS:hes_ipc_diag_obj>)
endif()

# ---------------------------------------------------------------------------
# Single Physical Library: HesIPC (Alias: Hes::IPC, EXPORT_NAME: IPC)
# ---------------------------------------------------------------------------
add_library(HesIPC ${_hes_ipc_all_objects})
add_library(Hes::IPC ALIAS HesIPC)

target_compile_features(HesIPC PUBLIC cxx_std_23)
set_target_properties(HesIPC PROPERTIES
    EXPORT_NAME IPC
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR}
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON
    VS_GLOBAL_VcpkgEnabled false
    VS_GLOBAL_VcpkgApplocalDeps false
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
)

if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(HesIPC PUBLIC HES_IPC_STATIC_DEFINE)
endif()

target_include_directories(HesIPC
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${_hes_ipc_generated_include_dir}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

if(WIN32)
    target_link_libraries(HesIPC PRIVATE advapi32)
    if(HES_IPC_WITH_DIAGNOSTICS)
        target_link_libraries(HesIPC PRIVATE rstrtmgr)
    endif()
elseif(APPLE)
    set_target_properties(HesIPC PROPERTIES
        MACOSX_RPATH ON
        INSTALL_RPATH "@loader_path"
    )
    target_compile_options(HesIPC PUBLIC
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:AppleClang>>:-fexperimental-library>
    )
    target_link_options(HesIPC PUBLIC
        $<$<CXX_COMPILER_ID:AppleClang>:-fexperimental-library>
    )
    find_package(Threads REQUIRED)
    target_link_libraries(HesIPC PRIVATE Threads::Threads)
else()
    set_target_properties(HesIPC PROPERTIES
        INSTALL_RPATH "\$ORIGIN"
    )
    if(BUILD_SHARED_LIBS)
        target_link_options(HesIPC PRIVATE -Wl,--exclude-libs,ALL)
    endif()
    find_package(Threads REQUIRED)
    target_link_libraries(HesIPC PRIVATE Threads::Threads)
endif()

if(HES_IPC_ENABLE_SANITIZERS AND NOT MSVC)
    target_link_options(HesIPC PUBLIC -fsanitize=address,undefined)
endif()

# ---------------------------------------------------------------------------
# Automated Tests & Hygiene Gates (GoogleTest)
# ---------------------------------------------------------------------------
if(HES_IPC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install & Package Export Rules
# ---------------------------------------------------------------------------
if(HES_IPC_INSTALL)
    install(TARGETS HesIPC
        EXPORT HesIPCTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include/Hes"
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(FILES "${_hes_ipc_generated_include_dir}/Hes/IPC/Config.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/Hes/IPC"
    )
    install(EXPORT HesIPCTargets
        FILE HesIPCTargets.cmake
        NAMESPACE Hes::
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/HesIPC"
    )
    configure_package_config_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/HesIPCConfig.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/HesIPCConfig.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/HesIPC"
    )
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/HesIPCConfigVersion.cmake"
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMajorVersion
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/HesIPCConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/HesIPCConfigVersion.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/HesIPC"
    )
endif()
