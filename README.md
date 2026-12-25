# HesIPC (`v1.0.0`)

**HesIPC** is a production-grade, standalone, zero-Qt, zero-Boost, C++23 cross-platform local IPC & process coordination foundation library (`SOVERSION = 1`, same-toolchain C++23 ABI frozen) for HesOrg applications (`HesUpdater`, `HesWidgetsGallery`, CLI tools, and background services).

> **Verified across Windows MSVC, Linux GCC 14 (ASan + UBSan + LSan), and macOS AppleClang** — 0 third-party symbol leaks, 0 public OS/JSON header leaks, compile-time feature trimming guarded by 64-bit `HES_IPC_FEATURE_SET_HASH`.

## Key Capabilities

- **Local Stream Transport (`Hes::IPC::Transport`)**:
  - Windows Named Pipes with explicit current-user SID DACL, `PIPE_REJECT_REMOTE_CLIENTS`, `FILE_FLAG_FIRST_PIPE_INSTANCE`, overlapped `std::stop_token` / timeout I/O, and client impersonation protection.
  - Linux / macOS Unix Domain Sockets under strict `0700` per-user runtime directories with `0600` socket mode and safe stale-socket probing.
  - Bounded 4-byte length-prefixed binary framing (`FrameCodec`) and OS kernel-verified `PeerIdentity` (`pid`, `createTime100ns`, `userPrincipal`, `executablePath`).
- **Structured JSON-RPC 2.0 (`Hes::IPC::Rpc`)** *(optional: `HES_IPC_WITH_RPC`)*:
  - Multi-client `RpcServer` & `RpcClient` with protocol major-version negotiation, pre-dispatch `PeerAuthorizer`, bounded worker concurrency, and `idleExitTimeout` auto-exit.
  - Private vendored `nlohmann/json.hpp` — zero JSON types leaked in public headers.
- **Cross-Process Sync (`Hes::IPC::Sync`)** *(optional: `HES_IPC_WITH_SYNC`)*:
  - Cross-process `NamedMutex` (Windows `Local\` SID-ACL mutex with `WAIT_ABANDONED` detection; POSIX `0600` `flock`).
  - Desktop `SingleInstanceGuard` with secondary-launch CLI argument forwarding.
- **Anti-PID-Reuse Watcher (`Hes::IPC::Process`)** *(optional: `HES_IPC_WITH_PROCESS`)*:
  - `ProcessWatcher` binding PID + OS creation timestamp (`FILETIME` / `/proc/<pid>/stat` / `proc_pidinfo`) to detect PID reuse immediately during launcher/updater handoffs.
- **File Lock Diagnostics (`Hes::IPC::Diagnostics`)** *(optional: `HES_IPC_WITH_DIAGNOSTICS`)*:
  - `FileLockInspector` powered by Windows Restart Manager (`Rstrtmgr.dll`) and Linux `/proc/<pid>/fd` scanning.

## Build & Test (MSVC Presets)

```powershell
# Full library + GoogleTest suite
cmake --preset dev-msvc
cmake --build --preset dev-msvc-relwithdebinfo --parallel 8
ctest --preset dev-msvc-relwithdebinfo --output-on-failure

# Slim transport-only build (all optional layers trimmed)
cmake --preset slim-transport-msvc
cmake --build --preset slim-transport-relwithdebinfo --parallel 8
ctest --preset slim-transport-relwithdebinfo --output-on-failure

# MSVC AddressSanitizer build & verification
cmake --preset dev-msvc-asan
cmake --build --preset dev-msvc-asan-relwithdebinfo --parallel 8
$env:ASAN_OPTIONS = "windows_hook_legacy_allocators=0"
ctest --preset dev-msvc-asan-relwithdebinfo --output-on-failure
```

## CMake Integration

```cmake
find_package(HesIPC CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE Hes::IPC)
```

## License

MIT License — see [LICENSE](file:///D:/codespace/QtProject/HesWidgetsGallery/HesWidgetsGallery/HesIPC/LICENSE).
