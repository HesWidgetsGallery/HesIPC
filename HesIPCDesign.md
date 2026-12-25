# HesIPC Architecture & Design Specification (`v1.0.0`)

> **Positioning**: HesOrg Layer-0 standalone cross-platform C++23 local IPC, cross-process synchronization, anti-PID-reuse process watching, and file-lock diagnostics library.  
> **Zero Qt / Zero Boost / Zero HesOrg external dependencies** — reusable by `HesUpdater`, `HesWidgetsGallery`, CLI tools, daemons, and installers without pulling GUI or network stacks.

---

## 1. Design Goals & Hard Constraints

1. **Layer-0 Standalone**: Zero dependency on Qt, Boost, `HesNetwork`, `HesSecurity`, or OpenSSL. Only OS native primitives (`advapi32`, `rstrtmgr` on Windows; POSIX sockets/flock/`proc` on Linux/macOS) and a strictly private vendored MIT `nlohmann/json.hpp` isolated inside `hes_ipc_rpc_obj`.
2. **Single Physical Library + Internal Layer Isolation**:
   - Exposes one physical library target `HesIPC` (CMake alias `Hes::IPC`, `EXPORT_NAME IPC`) while keeping each functional layer in a strictly hidden-visibility `OBJECT` target.
   - Supports compile-time feature trimming (`HES_IPC_WITH_RPC`, `HES_IPC_WITH_SYNC`, `HES_IPC_WITH_PROCESS`, `HES_IPC_WITH_DIAGNOSTICS`) protected by a 64-bit link-time **Feature-Set Hash ABI Gate** (`HES_IPC_FEATURE_SET_HASH`).
3. **Zero Header & Symbol Leakage**:
   - Public headers under `include/Hes/IPC/` include **only** C++23 standard headers and `Hes/IPC/` headers — zero `<windows.h>`, zero `<sys/socket.h>`, zero `nlohmann/json.hpp`.
   - Exported symbols are restricted exclusively to `Hes::IPC::*` public API and the `hes_ipc_abi_features_0x*` link gate.
4. **Security-by-Default Local IPC**:
   - **Windows Named Pipes**: explicit current-user SID DACL (`D:(A;;GA;;;<UserSID>)`), `PIPE_REJECT_REMOTE_CLIENTS`, `FILE_FLAG_FIRST_PIPE_INSTANCE` (blocks local pipe squatting), `FILE_FLAG_OVERLAPPED` (interruptible timeouts & `std::stop_token`), and client `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` (blocks malicious server token impersonation).
   - **POSIX Unix Domain Sockets**: per-user `0700` runtime directory verified for `geteuid()` ownership (rejects symlinks), `0600` socket permissions, safe stale-socket probe-before-unlink, `MSG_NOSIGNAL`/`SO_NOSIGPIPE`, and `poll()`-driven timeouts & `std::stop_token`.
   - **OS Kernel-Verified Peer Identity**: every accepted `LocalConnection` carries `PeerIdentity` (`processId`, `processCreateTime100ns`, `userPrincipal`, `executablePath`, `verified`) obtained directly from kernel APIs (`GetNamedPipeClientProcessId` + `OpenProcess`/`GetProcessTimes`/`QueryFullProcessImageNameW`/`GetTokenInformation` on Windows; `SO_PEERCRED` / `LOCAL_PEERPID` + `/proc` / `proc_pidinfo` on Linux/macOS).

---

## 2. Layered Module Architecture

```
+-----------------------------------------------------------------------+
|  Hes::IPC (Single Physical Library, Hidden Default Visibility)        |
+-----------------------------------------------------------------------+
|  Layer 6 [Optional] Diagnostics  : FileLockInspector (Win RM / /proc) |
|  Layer 5 [Optional] Process      : ProcessWatcher (PID+CreateTime)    |
|  Layer 4 [Optional] Sync         : NamedMutex, SingleInstanceGuard    |
|  Layer 3 [Optional] Rpc          : JsonRpc, RpcServer, RpcClient      |
|  Layer 2 [Required] Transport    : Endpoint, FrameCodec, LocalServer, |
|                                    LocalClient, LocalConnection       |
|  Layer 1 [Required] Core         : Error, Result, Version, ABI Gate,  |
|                                    HashUtil, PlatformSecurity         |
+-----------------------------------------------------------------------+
```

### Dependency Discipline Between Layers
- `Sync` (`SingleInstanceGuard`) depends **only** on `Core + Transport` using a self-contained 8-byte-header binary length-prefixed argument wire format (`HIPA` magic) — so trimming `HES_IPC_WITH_RPC=OFF` does **not** break `HES_IPC_WITH_SYNC=ON`.
- `Process` and `Diagnostics` depend **only** on `Core` (`PlatformSecurity`).
- `Rpc` is the **only** layer that sees private `third_party/nlohmann/json.hpp`.

---

## 3. Protocol & Concurrency Details

### 3.1 Binary Framing (`FrameCodec`)
- Wire format: `[uint32_t little-endian payloadLength][payload bytes]`.
- Enforces `maxFrameBytes` (default `1 MiB`, hard ceiling `16 MiB`) on both encode and decode to prevent memory exhaustion / DoS from malformed peers.

### 3.2 Structured JSON-RPC 2.0 (`RpcServer` / `RpcClient`)
- Envelope fields: `jsonrpc: "2.0"`, `protocolMajor`, `protocolMinor`, `id`, `method`, `params` (or `result` / `error { code, errorKey, message, data }`).
- Enforcement order on `RpcServer`:
  1. Receive bounded text frame with `ioTimeout` + `stop_token`.
  2. Parse & validate JSON-RPC 2.0 envelope.
  3. Execute `PeerAuthorizer(PeerIdentity)` **before** any method dispatch (rejects with `kRpcErrUnauthorized = -32002`).
  4. Verify `protocolMajor` match (rejects with `kRpcErrVersionMismatch = -32001`).
  5. Dispatch to registered handler (or fallback) inside bounded worker pool (`maxConcurrentHandlers`), tracking `lastActivity` for optional `idleExitTimeout` auto-exit (ideal for on-demand `HesUpdaterHost`).

### 3.3 Cross-Process Synchronization (`NamedMutex` & `SingleInstanceGuard`)
- `NamedMutex`:
  - Windows: `Local\HesIPC_Lock_<sanitized>_<fnv1a64>` with current-user SID DACL + `WAIT_ABANDONED` crash recovery reporting (`wasRecoveredFromAbandoned()`).
  - POSIX: `0600` lock file under per-user `0700` runtime directory with `flock(LOCK_EX)`.
  - Process-local non-reentrant registry ensures identical non-reentrant semantics across same-thread, cross-thread, and cross-process calls on both Windows and POSIX.
- `SingleInstanceGuard`:
  - Primary acquires `NamedMutex` + binds `LocalServer` on `makeUserEndpoint(appId, "single_instance")` and listens on a `std::jthread`.
  - Secondary detects `AlreadyLocked` (`isPrimary() == false`) and forwards CLI arguments via `notifyPrimary(args)` with `"OK"` ack.

### 3.4 Anti-PID-Reuse Process Watching (`ProcessWatcher`)
- Pairs `pid` with OS kernel creation timestamp (`createTime100ns`):
  - Windows: 64-bit `FILETIME` from `GetProcessTimes`.
  - Linux: `/proc/<pid>/stat` field 22 (`starttime`).
  - macOS: `proc_pidinfo(PROC_PIDTBSDINFO)` microsecond start time.
- If `token.createTime100ns != 0` and differs from the live PID's timestamp, `isProcessAlive()` returns `false` and `waitForExit()` returns `WaitOutcome::PidReused` immediately — preventing update/launcher handoff deadlocks.

### 3.5 File Lock Diagnostics (`FileLockInspector`)
- Windows: Uses native Windows Restart Manager (`RmStartSession`, `RmRegisterResources`, dynamically resized `RmGetList`, RAII `RmEndSession`) and enriches each `LockingProcessInfo` with `executablePath`.
- Linux: Best-effort current-user `/proc/<pid>/fd` symlink scan.
- macOS: Graceful no-op returning empty vector.

---

## 4. ABI Stability & Release Guarantee (`v1.0.0` Frozen)

- **Same-Toolchain C++23 ABI Freeze (`SOVERSION = 1`)**: Public symbols under `Hes::IPC::*` and the `HES_IPC_FEATURE_SET_HASH` link-time ABI gate are frozen for the `1.x` series within matching C++23 compiler/standard-library toolchains.
- **Zero Third-Party Symbol Leakage**: Exported symbols are strictly whitelisted to `Hes::IPC::*` and `hes_ipc_abi_features_0x*` (verified on Windows `dumpbin /EXPORTS`, Linux `nm -D`, and macOS `nm -gU`).
- **Relationship to Draft**: Consolidates and refines [HesIPCDesignDraf.md](file:///D:/codespace/QtProject/HesWidgetsGallery/HesWidgetsGallery/HesIPC/HesIPCDesignDraf.md) into the production `v1.0.0` architecture aligned with `HesDelta v1.0.0`.
