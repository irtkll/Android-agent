# 性能说明

## 当前基准

环境：x86_64 Linux，Release，`-O3 -flto`。

```text
scan: asm=6346.8 MB/s  libc=5795.0 MB/s
sse:  49.03 M events/s (2990.7 MB/s)
```

说明：

- `scan` 是 `扫描字节` 对 64 MiB 数据做换行扫描，SSE 行解析的热路径。
- glibc `memchr` 在该 CPU 上使用 AVX2，速度略高于我们的 SSE2 实现；arm64 上走 NEON 实现。
- SSE 基准包含事件切分、data 行拼接和回调，约 3 GB/s。

复现：

```sh
source scripts/env.sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DAGENT_BUILD_CLI=OFF -DAGENT_BUILD_TESTS=OFF -DAGENT_BUILD_UI=OFF
cmake --build build-release --target agent-bench
./build-release/bin/agent-bench
```

## 设计选择

### 网络/解析

- HTTP/1.1 + TLS，SSE 逐行处理，不缓冲整轮响应。
- yyjson in-situ 解析：SSE 数据缓冲解析后即丢弃。
- 文本/推理增量直接回调；UI 侧队列合并连续文本，避免每 token 一次 malloc。
- chunked 解码支持任意 read 边界（逐字节测试覆盖）。
- 每轮只发起一个连接；`Connection: close`。

### UI

- FreeType 字形图集，码点缓存，脏区合并后一次上传。
- 布局缓存：消息文本不变不重排；流式只重排当前消息。
- 每帧固定 60fps 轮询，不阻塞等待；事件队列由 worker 推送。
- 软键盘高度按帧查询 JNI 可见区域；安全区用 `SDL_GetRenderSafeArea`。
- 圆角矩形用 `SDL_RenderGeometry` 三角扇，一次 draw call。

### 汇编

- `core/src/arch/scan_until_byte_x86_64.S`：SSE2，16 字节比较，命中块内标量定位。
- `core/src/arch/scan_until_byte_arm64.S`：NEON `cmeq` + `umaxv`，命中块内标量定位。
- C fallback 在 `util.c`，非 x86_64/arm64 平台仍可用。
- 选择逻辑在 CMake 中根据 `CMAKE_SYSTEM_PROCESSOR` 编译对应 `.S`。
- 单元测试 `test_util` 覆盖 0..300 长度、0/1/换行/0x7f/0xff 等 needle，并与 libc 对照。

### 构建

Release：

```text
-O3 -DNDEBUG -flto -fomit-frame-pointer
```

Android Release 还使用 NDK 默认的 `-fPIC`、`--gc-sections`、 静态 C++ runtime；Debug 用 `-O1 -g` 便于验证。Android Release **关闭 LTO**：API 28 的 bionic 不导出 `__tls_get_addr`，LTO 会把 `_Thread_local` 从 emutls 降级成 general-dynamic TLS，链接失败；保留 `-O3 -DNDEBUG -fomit-frame-pointer`。

## 后续可优化

- CA 链缓存（现在每次请求解析系统 CA；请求频率低，影响小）。
- 文本布局增量重排（当前流式消息每帧 O(n)）。
- 工具结果流式事件（Shell 输出当前先聚合到 64 KiB）。
- 内存 arena（当前使用 per-buffer realloc；事件队列已合并）。
- arm64 上使用 SVE/加密指令做更大的 SSE/JSON 扫描。
- 用 `perf`/simpleperf 在真实设备上按场景采样，而不是只跑微基准。
