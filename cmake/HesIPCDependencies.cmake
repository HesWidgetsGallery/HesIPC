# =============================================================================
# HesIPC Dependency Resolution (Zero external HesOrg dependencies!)
#   1. Private vendored nlohmann/json.hpp (MIT, strictly PRIVATE for RPC layer)
#   2. GoogleTest (only when HES_IPC_BUILD_TESTS=ON)
# =============================================================================

set(HES_IPC_JSON_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
if(HES_IPC_WITH_RPC AND NOT EXISTS "${HES_IPC_JSON_INCLUDE_DIR}/nlohmann/json.hpp")
    message(FATAL_ERROR "HesIPC: vendored nlohmann/json.hpp missing at '${HES_IPC_JSON_INCLUDE_DIR}/nlohmann/json.hpp'")
endif()

# ---------------------------------------------------------------------------
# GoogleTest (only when HES_IPC_BUILD_TESTS=ON)
# ---------------------------------------------------------------------------
if(HES_IPC_BUILD_TESTS)
    find_package(GTest CONFIG QUIET)
    if(NOT TARGET GTest::gtest_main)
        set(_sibling_gtest "")
        foreach(_cand
            "${CMAKE_CURRENT_SOURCE_DIR}/../HesNetwork/build/dev-msvc/_deps/hes_googletest-src"
            "${CMAKE_CURRENT_SOURCE_DIR}/../HesSecurity/build/dev-msvc/_deps/hes_googletest-src"
            "${CMAKE_CURRENT_SOURCE_DIR}/../HesUpdater/build/dev-msvc/_deps/hes_googletest-src"
        )
            if(EXISTS "${_cand}/CMakeLists.txt")
                set(_sibling_gtest "${_cand}")
                break()
            endif()
        endforeach()

        set(_saved_shared ${BUILD_SHARED_LIBS})
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
        set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)

        if(NOT _sibling_gtest STREQUAL "")
            message(STATUS "HesIPC: Reusing local GoogleTest sources from '${_sibling_gtest}'")
            add_subdirectory("${_sibling_gtest}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/hes_googletest" EXCLUDE_FROM_ALL)
        else()
            include(FetchContent)
            FetchContent_Declare(
                hes_ipc_googletest
                GIT_REPOSITORY https://github.com/google/googletest.git
                GIT_TAG        v1.17.0
                GIT_SHALLOW    TRUE
            )
            FetchContent_MakeAvailable(hes_ipc_googletest)
        endif()

        set(BUILD_SHARED_LIBS ${_saved_shared} CACHE BOOL "" FORCE)
    endif()

    foreach(_gt IN ITEMS gtest gtest_main)
        if(TARGET ${_gt})
            set_target_properties(${_gt} PROPERTIES
                VS_GLOBAL_VcpkgEnabled false
                VS_GLOBAL_VcpkgApplocalDeps false
            )
            if(HES_IPC_ENABLE_SANITIZERS)
                if(MSVC)
                    target_compile_options(${_gt} PRIVATE /fsanitize=address)
                else()
                    target_compile_options(${_gt} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
                endif()
            endif()
        endif()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Helper: Stage Windows runtime DLLs (HesIPC.dll + compiler-matched ASan DLL)
# ---------------------------------------------------------------------------
function(hes_ipc_stage_runtime_dlls target_name)
    if(WIN32 AND BUILD_SHARED_LIBS AND TARGET HesIPC)
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:HesIPC>"
                "$<TARGET_FILE_DIR:${target_name}>"
        )
    endif()
    if(MSVC AND HES_IPC_ENABLE_SANITIZERS)
        get_filename_component(_hes_msvc_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(_hes_asan_dll "${_hes_msvc_bin_dir}/clang_rt.asan_dynamic-x86_64.dll")
        if(EXISTS "${_hes_asan_dll}")
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_hes_asan_dll}"
                    "$<TARGET_FILE_DIR:${target_name}>"
            )
        endif()
    endif()
endfunction()
