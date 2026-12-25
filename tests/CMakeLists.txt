function(hes_ipc_stage_test_runtime target_name)
    if(WIN32 AND BUILD_SHARED_LIBS)
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:HesIPC>
                $<TARGET_FILE_DIR:${target_name}>
            COMMENT "Staging HesIPC.dll next to ${target_name}"
        )
    endif()

    if(MSVC AND HES_IPC_ENABLE_SANITIZERS)
        get_filename_component(_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(_asan_dll "${_cl_dir}/clang_rt.asan_dynamic-x86_64.dll")
        if(EXISTS "${_asan_dll}")
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_asan_dll}"
                    $<TARGET_FILE_DIR:${target_name}>
                COMMENT "Staging MSVC ASan runtime DLL next to ${target_name}"
            )
        endif()
    endif()
endfunction()

function(hes_ipc_configure_common_exe target_name)
    target_compile_features(${target_name} PRIVATE cxx_std_23)
    set_target_properties(${target_name} PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        VS_GLOBAL_VcpkgEnabled false
        VS_GLOBAL_VcpkgApplocalDeps false
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8 /W4 /permissive- /Zc:__cplusplus)
        target_compile_definitions(${target_name} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
        if(HES_IPC_ENABLE_SANITIZERS)
            target_compile_options(${target_name} PRIVATE /fsanitize=address)
        endif()
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
        if(HES_IPC_ENABLE_SANITIZERS)
            target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
    hes_ipc_stage_test_runtime(${target_name})
endfunction()

function(hes_ipc_configure_test_target target_name)
    target_link_libraries(${target_name} PRIVATE Hes::IPC GTest::gtest_main)
    hes_ipc_configure_common_exe(${target_name})
endfunction()

# Standalone child process helper for genuine cross-process Sync/RPC/PeerIdentity tests
add_executable(hes_ipc_test_helper HesIPCHelperProc.cpp)
target_link_libraries(hes_ipc_test_helper PRIVATE Hes::IPC)
hes_ipc_configure_common_exe(hes_ipc_test_helper)

add_executable(hes_ipc_header_purity_test PublicHeaderPurityTest.cpp)
hes_ipc_configure_test_target(hes_ipc_header_purity_test)
add_test(NAME HesIPC.PublicHeaderPurity COMMAND hes_ipc_header_purity_test)

add_executable(hes_ipc_unit_tests HesIPCTest.cpp)
hes_ipc_configure_test_target(hes_ipc_unit_tests)
add_test(NAME HesIPC.UnitTests COMMAND hes_ipc_unit_tests)

add_executable(hes_ipc_stress_fuzz_tests HesIPCStressFuzzTest.cpp)
hes_ipc_configure_test_target(hes_ipc_stress_fuzz_tests)
add_dependencies(hes_ipc_stress_fuzz_tests hes_ipc_test_helper)
target_compile_definitions(hes_ipc_stress_fuzz_tests PRIVATE
    HES_IPC_TEST_HELPER_EXE_PATH="$<TARGET_FILE:hes_ipc_test_helper>"
)
add_test(NAME HesIPC.StressAndFuzz COMMAND hes_ipc_stress_fuzz_tests)
