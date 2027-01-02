# agent-container

独立的 Android 容器运行时软件包，不是 Agent 插件，不实现 `ag_plugin_v2`，也不由插件宿主加载。

**这里不打包 Wayondroid 的 APK、UI、gfxstream、Mesa 或 guest 镜像。** 只取它 MIT 许可的用户态 binder 驱动（`binderd`）和线路协议，接到我们自己的 PRoot 容器里。

## 当前内容

- `binder/binderd.c`：用户态 binder 驱动，处理 `binder` / `hwbinder` / `vndbinder` 三个上下文、节点/引用计数、事务栈、oneway、死亡通知和 fd 传递。
- `binder/binder_wire.h`：guest 侧 shim 与 binderd 的线路协议，原始来源和提交见 `binder/来源.md`。
- `Makefile`：`binderd-arm64`、`binderd-x86_64` 两个独立编译目标。

```sh
make binderd-arm64
make binderd-x86_64
```

## 接下来要实现

### 1. PRoot 的 binder 扩展

binderd 已经能独立运行；缺的是 guest 侧的 binder 客户端。它不能直接复用 tawcroot 的 shim，
因为那份 shim 绑在 tawcroot 的 seccomp/SIGSYS 运行时上。PRoot 版按下面的方式接：

- guest `open("/dev/binder*")` 改写成 tracee 内的 `socketpair(AF_UNIX, SOCK_SEQPACKET)`。
- PRoot 通过 `/proc/<pid>/fd/<n>` 复制一端，把另一端用 `SCM_RIGHTS` 交给 binderd；guest 保留的
  那一端就是它的 binder fd，poll/epoll 直接可用。
- 每个 guest 线程建立独立的 thread socket + staging memfd，按 `binder_wire.h` 发 `BW_NEW_THREAD`。
- PRoot 拦截 `ioctl(BINDER_WRITE_READ)`，在 tracee 内存和 thread socket 之间搬运 BC/BR、
  transaction 段、PTR buffer 和 fd fixup。
- PRoot 拦截 binder fd 的 `mmap`，映射 binderd 在 `BW_HELLO` 时给的 receive buffer memfd，只读共享。
- binder fd 的 `close`、进程 fork/exec、线程退出要同步清理 binderd 连接。

这部分是纯 PRoot 扩展，不依赖 Wayondroid 的运行时代码。

### 2. Android 镜像

不再使用 Waydroid LineageOS 20。目标是自己选一个最新 Android arm64 GSI（Android 16 / API 36），
准备 `system.img` + `vendor.img`（或 GSI 的 system-as-root 布局），由 PRoot 挂成 guest 根。

### 3. GPU

不走 Wayondroid 的 `libvine_kumquat` / `libgfxstream_backend`。宿主侧由我们自己实现：
guest 只暴露一个 Vulkan ICD / gralloc 接口，通过我们自己的 Unix socket 把资源创建、提交、
同步和 AHardwareBuffer/dmabuf 交给宿主进程，宿主再调用本机 Vulkan。

## 已删除

旧的 `broker/`（rsbinder 原型）已移除；它解决的是“把 binder 流量转给 broker”，而现在的方向是
直接用 binderd + PRoot 扩展。

## 许可证

本包整体随仓库 GPL-3.0。`binder/` 下的 binderd 和线路协议是 MIT，见 `binder/LICENSE.MIT`。
