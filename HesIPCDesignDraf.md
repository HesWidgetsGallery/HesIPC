# Hes IPC 跨进程本地通信与进程协调库

涵盖能力：Windows Named Pipe（带显式 DACL 防本地劫持） / macOS & Linux Unix Domain Socket（0600）、长度前缀 JSON-RPC 帧协议、跨进程命名互斥锁（单实例锁）、PID+创建时间防复用等待、Windows Restart Manager 占用句柄诊断。


组织复用面：不止 HesUpdaterHost ↔ 主程序，桌面端常见的“应用单实例唤醒传参”“GUI 主进程 ↔ 后台守护进程 / 提权 Helper / 崩溃上报进程 / 插件隔离进程”都会直接用到。
落地节奏：当前不必先建独立仓，可在 HesUpdater 内按无业务耦合的 Ipc 边界实现，待 HesWidgetsGallery 或 HesRepoSync 成为第二个消费者时一键外提。