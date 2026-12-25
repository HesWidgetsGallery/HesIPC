# Changelog

All notable changes to **HesIPC** are documented in this file.

## [0.1.0] - 2026-12-25

### Added
- **Build & Packaging Architecture**:
  - Single physical C++23 library `HesIPC` (`Hes::IPC`, `EXPORT_NAME IPC`) with hidden-visibility internal `OBJECT` layer targets (`core`, `transport`, `rpc`, `sync`, `process`, `diagnostics`).
  - Compile-time feature trimming (`HES_IPC_WITH_RPC`, `HES_IPC_WITH_SYNC`, `HES_IPC_WITH_PROCESS`, `HES_IPC_WITH_DIAGNOSTICS`) guarded by 64-bit link-time `HES_IPC_FEATURE_SET_HASH` ABI gate.
  - CMake presets for full MSVC, slim transport-only MSVC, and MSVC AddressSanitizer (`dev-msvc`, `slim-transport-msvc`, `dev-msvc-asan`).
- **Core & Local Transport**:
  - `Result<T>` (`std::expected`), structured `Error` / `ErrorCode` / `ErrorCategory`, deterministic FNV-1a endpoint naming (`makeUserEndpoint`, `makeCustomEndpoint`), and bounded 4-byte length-prefixed `FrameCodec`.
  - Cross-platform `LocalServer`, `LocalClient`, and `LocalConnection` over Windows Named Pipes (SID DACL, `PIPE_REJECT_REMOTE_CLIENTS`, `FILE_FLAG_FIRST_PIPE_INSTANCE`, overlapped `std::stop_token` I/O) and POSIX Unix Domain Sockets (`0700`/`0600` per-user runtime dir, stale-socket probe-before-unlink, `poll()`).
  - OS kernel-verified `PeerIdentity` (`processId`, `processCreateTime100ns`, `userPrincipal`, `executablePath`).
- **Framed JSON-RPC 2.0 (`Hes::IPC::Rpc`)**:
  - `serializeRpcRequest` / `parseRpcRequest` / `serializeRpcResponse` / `parseRpcResponse` backed by strictly private vendored `nlohmann/json.hpp`.
  - Multi-client `RpcServer` and `RpcClient` with pre-dispatch `PeerAuthorizer`, `protocolMajor` negotiation, bounded concurrency, and `idleExitTimeout` auto-shutdown.
- **Cross-Process Sync (`Hes::IPC::Sync`)**:
  - Non-reentrant cross-process `NamedMutex` (Windows `Local\` SID-ACL mutex with `WAIT_ABANDONED` detection; POSIX `flock`).
  - `SingleInstanceGuard` with primary activation listener and binary-encoded secondary CLI argument forwarding (zero JSON dependency).
- **Process Watcher & File Lock Diagnostics (`Hes::IPC::Process`, `Hes::IPC::Diagnostics`)**:
  - `ProcessWatcher` (`currentProcessIdentity`, `queryProcessIdentity`, `isProcessAlive`, `waitForExit`) with PID + OS creation timestamp anti-PID-reuse verification.
  - `FileLockInspector` backed by Windows Restart Manager (`Rstrtmgr.dll`) and Linux `/proc/<pid>/fd`.
- **Verification**:
  - Public header purity test asserting zero Win32 / POSIX / `nlohmann/json` / Qt / Boost macro leakage.
  - Full GoogleTest suite covering all 6 layers.
