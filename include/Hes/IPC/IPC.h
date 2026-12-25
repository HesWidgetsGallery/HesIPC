#pragma once

#include <Hes/IPC/Global.h>
#include <Hes/IPC/Version.h>
#include <Hes/IPC/Core/Error.h>
#include <Hes/IPC/Core/Result.h>
#include <Hes/IPC/Transport/Endpoint.h>
#include <Hes/IPC/Transport/FrameCodec.h>
#include <Hes/IPC/Transport/LocalTransport.h>

#if HES_IPC_HAS_RPC
    #include <Hes/IPC/Rpc/JsonRpc.h>
    #include <Hes/IPC/Rpc/RpcClient.h>
    #include <Hes/IPC/Rpc/RpcServer.h>
#endif

#if HES_IPC_HAS_SYNC
    #include <Hes/IPC/Sync/NamedMutex.h>
    #include <Hes/IPC/Sync/SingleInstanceGuard.h>
#endif

#if HES_IPC_HAS_PROCESS
    #include <Hes/IPC/Process/ProcessWatcher.h>
#endif

#if HES_IPC_HAS_DIAGNOSTICS
    #include <Hes/IPC/Diagnostics/FileLockInspector.h>
#endif
