#pragma once

#if defined(HES_IPC_STATIC_DEFINE)
    #define HES_IPC_API
#elif defined(_WIN32) || defined(__CYGWIN__)
    #if defined(HES_IPC_EXPORTS)
        #define HES_IPC_API __declspec(dllexport)
    #else
        #define HES_IPC_API __declspec(dllimport)
    #endif
#else
    #if defined(__GNUC__) || defined(__clang__)
        #define HES_IPC_API __attribute__((visibility("default")))
    #else
        #define HES_IPC_API
    #endif
#endif

#if defined(_MSC_VER)
    #define HES_IPC_DISABLE_DLL_INTERFACE_WARNING_PUSH \
        __pragma(warning(push))                        \
        __pragma(warning(disable: 4251))               \
        __pragma(warning(disable: 4275))
    #define HES_IPC_DISABLE_DLL_INTERFACE_WARNING_POP __pragma(warning(pop))
#else
    #define HES_IPC_DISABLE_DLL_INTERFACE_WARNING_PUSH
    #define HES_IPC_DISABLE_DLL_INTERFACE_WARNING_POP
#endif
