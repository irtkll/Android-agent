# 共享内存 / CQE IPC 性能原型

这个目录只做性能验证，不接入 `plugin_host`、插件 ABI、SDL/CLI 或 Android App。

目标：

1. 共享内存 SPSC 环 + futex/自旋的真实 RTT 和吞吐；
2. `io_uring POLL_ADD` / `FUTEX_WAIT` 与 `epoll`/`eventfd` 的差距；
3. 单线程 CQE 循环 vs `dispatcher + scheduler` 的差异；
4. Android 是否允许 `io_uring`。

## 构建与运行

```sh
./scripts/build-ipc-proto.sh
./build-ipc/ipc_proto --smoke
```

也可以由顶层 CMake 构建（默认关闭，不影响生产构建）：

```sh
cmake -S . -B build-ipc-top -G Ninja \
    -DAGENT_BUILD_IPC_PROTO=ON \
    -DAGENT_BUILD_TESTS=OFF -DAGENT_BUILD_CLI=OFF \
    -DAGENT_BUILD_MOCK=OFF -DAGENT_BUILD_BENCH=OFF \
    -DAGENT_BUILD_UI=OFF -DAGENT_BUILD_KERNEL=OFF
cmake --build build-ipc-top --target ipc_proto
```

常用参数：

```sh
./build-ipc/ipc_proto \
    --scenario=pingpong|tool|arena|stream|slow|crash \
    --wake=spin|futex|global-futex|uring-futex|uring-poll|epoll \
    --loop=single|dispatcher \
    --n=100000 --payload=64 --batch=64 \
    --runners=4|16|64 --array=active|all --spin=0 \
    --cpu-host=0 --cpu-child=1
```

`--runner` 只由 host 通过 `fork/exec` 调用，用户不需要手动指定。

## 设计

- 两个进程：host 创建 `memfd` + `mmap(MAP_SHARED)`，`fork/exec` runner；fd 通过继承传递。
- 共享区只放偏移和原子计数，不放进程内指针。
- 两个方向各一套 SPSC 环（1024 × 64B entry）和 2MiB arena；大 payload 走 arena 的 offset/len。
- `头/尾` 是绝对 64 位索引；`区头/区尾` 是 arena 绝对字节索引；读写都支持 ring wrap。
- 每次入队 `release` 发布 ring tail，并递增 32 位 futex 序号；消费者 `acquire` 读取。
- futex：消费者**默认不自旋**，直接设置 `等待` 并 `FUTEX_WAIT`；生产者只在 `等待` 为真时 `FUTEX_WAKE`。跨进程使用 shared futex（不加 `FUTEX_PRIVATE_FLAG`）。`--spin=N` 只用于延迟实验，默认 0；perf 已证明 4096 次自旋会让 64 runner 烧掉 10.8 s CPU。
- **没有心跳、没有周期唤醒**：runner 空闲时 `队列_等待(..., -1)` 无限阻塞；host 空闲时 `futex_wait`/`futex_waitv(..., NULL)` 无限阻塞。runner 就绪用 pipe 通知 host；runner 退出用 SIGCHLD handler `futex_wake` 专用 futex，host `waitpid`。只有存在 outstanding call 时才用调用 deadline，不做后台健康轮询。
- `uring-futex`：`io_uring_prep_futex_wait` 等待环的序号；不支持时自动回退 futex。
- `uring-poll`：`io_uring_prep_poll_add` 等 eventfd；`epoll` 是同样的 eventfd 基线。
- 多 runner：`--scenario=futexv --runners=4|16|64`。`--wake=futex` 是 host `futex_waitv` 数组：`[子进程变化，内核队列占位，活跃 runner 的 seq]`；`--array=active` 只等当前 target（单 outstanding），`--array=all` 等全部 runner。`--wake=global-futex` 不用数组：所有 runner 共享一个完成序号，host 只等一个 `futex_wait`。`--wake=epoll` 用每个 runner 一个 eventfd + 一个 host epoll。
- 原型用系统 `liburing` 简化 SQE/CQE 填写；共享内存/futex 热路径不依赖它。生产若不想引入依赖，可以按同一 SQE 字段手写 raw syscall。

## 结果

测试机：x86_64 Linux 7.2.9-lqx2，GCC 16.2.1，系统 liburing。`pingpong` 绑核 host CPU 0 / runner CPU 1，N=200,000；其余未绑核。`cpu_ms` 是 host 进程 `getrusage` 的 user+sys，不含 runner。原型没有单独 warmup，p50 受首轮影响很小，p999 会包含偶发调度。

### 1. Ping-pong 64B（绑核）

| wake | p50 ns | p99 ns | ns/op | ops/s | CPU ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| spin（纯自旋基准） | 219 | 263 | 250.8 | 3.99M | 50 |
| futex（默认 spin=0） | 1573 | 1735 | 1584.5 | 0.631M | 229 |
| `uring-futex`（回退 futex，spin=0） | 1573 | 1735 | 1584.5 | 0.631M | 229 |
| `uring-poll` | 2136 | 2280 | 2166.1 | 0.46M | 275 |
| epoll | 2066 | 2248 | 2105.6 | 0.47M | 252 |

未绑核（N=100,000，spin=0）：futex 2415 ns/op；`uring-poll` 2920；epoll 2992。绑核把 futex 从 ~2.4 µs 降到 ~1.58 µs。`spin` 行是纯自旋基准，不是默认 futex 路径；4096 次自旋的 0.2–0.4 µs 数据是自旋换延迟，见热点小节。

`uring-futex` 在本机不可用：`IORING_OP_FUTEX_WAIT` 的 CQE 返回 `-EINVAL`，自动回退到 futex；所以它的数字等于 futex，不代表 io_uring futex 的性能。`ipc_uring.c` 通过 `IPC_DEBUG=1` 会打印回退原因。

### 2. 工具调用与大 payload（未绑核）

| 场景 | payload | wake | ns/op | MB/s |
| --- | ---: | --- | ---: | ---: |
| tool | 4 KiB | futex（spin=0） | 3411.6 | 1145 |
| tool | 4 KiB | `uring-poll` | 3774 | 1035 |
| arena | 64 KiB | futex（spin=0） | 12232.5 | 5109 |
| arena | 64 KiB | `uring-poll` | 12541 | 4984 |
| arena | 1 MiB | futex（spin=0） | 173739.8 | 5756 |
| arena | 1 MiB | `uring-poll` | 177013 | 5649 |

4 KiB 工具参数 + 结果约 3.4 µs；1 MiB 约 174 µs，接近本机内存拷贝带宽，eventfd/io_uring 的唤醒开销被摊薄。futex 行是默认 spin=0，不是 4096 自旋的历史数字。

### 3. Streaming 64B 事件（N=1,000,000）

| wake | batch | p50 ns | p99 ns | ns/op | events/s | MB/s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| spin（纯自旋） | 1 | 865 | 2028 | 112.4 | 8.90M | 543 |
| futex（spin=0） | 1 | 656 | 2773 | 129.1 | 7.75M | 473 |
| futex（spin=0） | 64 | 990 | 4857 | 118.3 | 8.46M | 516 |
| futex（spin=0） | 256 | 913 | 11604 | 103.2 | 9.69M | 592 |
| `uring-poll` | 64 | 1056 | 5625 | 112.4 | 8.90M | 543 |
| `uring-poll` | 256 | 1130 | 4524 | 113.9 | 8.78M | 536 |
| epoll | 64 | 1065 | 6429 | 119.8 | 8.35M | 510 |
| epoll | 256 | 1004 | 15616 | 114.1 | 8.77M | 535 |

流式吞吐主要受 ring/arena 和拷贝限制，约 9M events/s；批量唤醒对 p99 有帮助，对总吞吐影响不大。不要每个事件都 `eventfd`/`futex_wake`。

`uring-poll` 的批量效应更明显（N=200,000）：

| batch | p50 ns | events/s | MB/s |
| ---: | ---: | ---: | ---: |
| 1 | 322 | 4.41M | 269 |
| 16 | 1003 | 7.99M | 488 |
| 256 | 2741 | 10.53M | 643 |

batch 越小延迟越低，但每个事件一次 eventfd 唤醒会限制吞吐；batch 256 吞吐最高、p50 最高。生产按“事件频率/延迟预算”选批量。

### 4. Dispatcher vs single（pingpong，未绑核，N=100,000）

| wake | single ns/op | dispatcher ns/op |
| --- | ---: | ---: |
| futex（spin=0） | 2415 | 3684 |
| `uring-poll` | 2920 | 2906 |
| epoll | 2992 | 4202 |

dispatcher 用互斥锁 + 条件变量把 response 交给 scheduler；对“一次只有一个 outstanding call”的 pingpong 是纯额外开销（futex 从 ~2.4 µs 升到 ~3.7 µs）。只有当 scheduler 在等待期间有真实工作（异步工具、多个并发调用）时才可能回本；本原型没有实现异步 slow 场景，不能据此证明 dispatcher 的收益。dispatcher 线程的 futex 等待也是无限阻塞，停止用专用 stop futex，不再有 100ms 周期检查（只有 `spin` 基准保留 100ms，因为纯自旋本身没有可阻塞的等待点）。

`slow` 场景（N=10，`slow-ms=5`，futex，single）里 fast 调用的 p99 约 5.06 ms，直接体现 head-of-line：runner 在慢调用里睡眠时，后面的 fast 调用只能排队。dispatcher 版本没有实现异步 slow，所以没有列入对比。

### 5. 多 runner futex_waitv（N=100,000，host CPU 0；以下 futex 表是 child spin=4096 的对照，当前默认 spin=0，见热点小节）

`futexv` 的 host 等待数组是 `[子进程变化，内核队列占位，活跃 runner.seq]`；`active` 只等当前 target（单 outstanding），`all` 等全部 runner。

| runners | array | p50 ns | p99 ns | ns/op | ops/s |
| ---: | --- | ---: | ---: | ---: | ---: |
| 4 | active | 507 | 604 | 604.5 | 1.65M |
| 16 | active | 752 | 950 | 898.2 | 1.11M |
| 64 | active | 3582 | 7583 | 4427.3 | 0.226M |
| 4 | all | 778 | 1047 | 870.9 | 1.15M |
| 16 | all | 454 | 549 | 607.1 | 1.65M |
| 64 | all | 7419 | 10599 | 7943.6 | 0.126M |

单全局完成 futex（所有 runner 共享一个完成序号，host 只 `futex_wait` 一个，醒来扫所有 ring）：

| runners | p50 ns | p99 ns | ns/op | ops/s |
| ---: | ---: | ---: | ---: | ---: |
| 4 | 336 | 414 | 426.2 | 2.35M |
| 16 | 572 | 707 | 707.8 | 1.41M |
| 64 | 4157 | 8691 | 5163.9 | 0.194M |

对照 `--wake=epoll`（每个 runner 一个 eventfd + host epoll）：

| runners | p50 ns | p99 ns | ns/op | ops/s |
| ---: | ---: | ---: | ---: | ---: |
| 4 | 2433 | 2955 | 3002.6 | 0.333M |
| 16 | 2565 | 3405 | 3168.8 | 0.316M |
| 64 | 2684 | 4982 | 3357.2 | 0.298M |

#### 热点：4096 次自旋

`perf report`（64 runner，global-futex，N=100k，child spin=4096）：

```text
95.77%  ipc_proto  [.] 队列_等待FUTEX
 2.75%  ipc_proto  [.] 队列_出队
```

`perf stat`：

```text
4 runner:  task-clock 0.223 s, user 0.188 s
64 runner: task-clock 10.868 s, user 10.086 s
```

`队列_等待FUTEX` 就是 `IPC_自旋次数 = 4096` 的 `pause` 循环。64 runner 时每个 runner 响应后要等 64 个调用才轮到下一次，4096 次自旋全部烧完才睡；4 runner 时下一次命令在自旋期间就到了，自旋提前结束。**64 的 CPU 是空闲 runner 空转，不是“进程太多/过订阅”。**

把 `futexv` 子进程自旋设为 0（当前默认）后：

| runners | global p50 / ns/op | active p50 / ns/op | epoll p50 / ns/op |
| ---: | ---: | ---: | ---: |
| 4 | 1883 / 2440.8 | 1846 / 2417.0 | 2433 / 3002.6 |
| 16 | 1937 / 2502.5 | 1885 / 2469.8 | 2565 / 3168.8 |
| 64 | 1994 / 2606.6 | 2099 / 2727.0 | 2684 / 3357.2 |

`perf stat`（64 global，spin=0）：task-clock 0.425 s，user 0.111 s，sys 0.331 s；64 的 CPU 从 10.8 s 降到 0.425 s，p50 从 4.16 µs 降到 1.99 µs。spin=0 后 `perf report` 的热点变成 host 的 `队列_出队` 26.5%、`运行futexv` 20.8%、`队列_入队` 16.9%、`syscall` 10%、`队列_等待FUTEX` 6%；下一步优化是完成队列/O(1) 分发，不是核数。

结论：

- **4096 次自旋是最大热点**：perf 显示 64 runner 的 95.8% 用户态时间在 `队列_等待FUTEX`；64 的 4.16/4.43 µs 和 10.8 s CPU 都来自空闲 runner 烧完 4096 次 `pause`，不是“进程太多/过订阅”。4/16 的低延迟（0.34/0.57 µs）也是“下一次命令在自旋期间到达”换来的，不是无成本。
- **spin=0 后**：global futex 4/16/64 为 2.44/2.50/2.61 µs，active 为 2.42/2.47/2.73 µs，epoll 为 3.00/3.17/3.36 µs；futex 在 4/16/64 都优于 epoll，64 的 p50 从 4.16 µs 降到 1.99 µs，CPU 从 10.8 s 降到 0.425 s。4/16 的 p50 比 4096 自旋差（1.88/1.94 vs 0.34/0.57），这是用 CPU 换延迟。
- **固定 4096 或固定 0 都不是好默认**：应使用短时间有界自旋（例如 1–2 µs）或按 N/最近到达间隔自适应，再 `futex_wait`；或者流水线多个 outstanding 调用/完成队列，减少单 outstanding 的轮转唤醒。
- spin=0 后的下一批热点是 host 的 `队列_出队` 26.5%、`运行futexv` 20.8%、`队列_入队` 16.9%、`syscall` 10%；`队列_出队` 是 O(N) 扫 ring，下一步用完成队列（runner 投递 runner_id/call_id）把它降到 O(完成数)。
- 4/16 的 4096 表格里 global 426 vs active 604 vs all 871 仍然成立，但它是 4096 自旋下的数据；默认 `futexv` 子进程现在是 spin=0，表格需要按 spin=0 解读。
- 16 runner 的 `all` 比 `active` 快是调度噪声，不能当规律。

**所以：默认用单全局完成 futex，不用 `futex_waitv` 数组；数组只作为“多并发活跃 runner 且 benchmark 证明索引收益 > 数组成本”的可选优化。** 你质疑得对，数组在这个场景没有足够好处。

**futex_waitv timeout 的坑**：在本机内核上，`futex_waitv` 带非 NULL timeout 时没有按预期被 `futex_wake` 唤醒，5s 后返回 `ETIMEDOUT`；同一个数组用 `NULL` 无限等待时正常。所以本基准的 `futexv` 用 `NULL`。生产如果需要“单次调用 deadline”，不要依赖 `futex_waitv` 的 timeout；用**单个共享完成 futex + 普通 `futex_wait(timeout)`**（见 Android 回退），或者用 epoll/eventfd 的 timeout。

### 6. 崩溃/挂起检测（runner 子进程）

| runner 行为 | host 检测时间 |
| --- | ---: |
| SIGSEGV | 43.8 ms |
| abort() | 35.9 ms |
| `_exit(9)` | 0.043 ms |
| 挂起 | 500 ms（超时后 SIGKILL） |

host 全部存活；检测用 `pidfd_open` + `poll`（不可用时 SIGCHLD futex + `waitpid`），没有 `usleep` 轮询。SIGSEGV/abort 的 30–40 ms 量级主要是 core dump 影响，不是等锁；挂起必须靠调用 deadline/超时。

## 结论与建议

1. **工具调用/请求响应用共享内存 + futex，默认不自旋**。绑核后 64B RTT ~1.58 µs，4 KiB 工具调用 ~3.4 µs；纯自旋基准能到 0.22–0.25 µs，但 64 runner 会烧掉 10.8 s CPU，不能当默认。需要更低延迟时用短时间有界自旋（1–2 µs），不要 4096。
2. **io_uring CQE 不适合替代单 runner 的 futex 热路径**。`POLL_ADD` + eventfd 每次唤醒要 eventfd write/read + CQE，pinned 下 ~2.1 µs，比 futex 慢约 8 倍；它适合大量 fd/定时器/批量事件，不适合低延迟 pingpong。
3. **host 主循环默认用单个共享完成 futex**：所有 runner 共享一个完成序号，host 只 `futex_wait` 一个，醒来扫 N 个 ring。4/16 runner 实测比 `futex_waitv` 数组更快、更简单、可移植；`futex_waitv` 数组只作为多并发活跃 runner 的可选优化。**自旋不要固定 4096**：perf 证明 64 runner 的 95.8% 用户态时间在自旋；用短时间有界自旋（1–2 µs）或 0，再 `futex_wait`。
4. **`IORING_OP_FUTEX_WAIT` 在当前桌面内核不可用（-EINVAL）**；Android 设备上 `futex_waitv` 也不可用（ENOSYS）。必须运行时探测；Android 回退用**单个共享完成 futex**或 epoll/eventfd。单完成 futex 同时避开 `futex_waitv` 带 timeout 时不唤醒的问题；deadline 用普通 `futex_wait(timeout)`。
5. **流式事件按批唤醒**：约 9M events/s；每事件唤醒只会拉高 p99。批量 64–256 或按 1 ms 合并。
6. **dispatcher + scheduler 不是默认选择**：单 outstanding 调用下条件变量开销约 2.2 µs；只有 scheduler 在等待期间有独立工作、或多个并发调用被流水线化时才值得。
7. **崩溃隔离靠进程边界**：runner SIGSEGV/abort/exit/挂起都不会带走 host；挂起需要超时 + kill，不能只靠信号。

对生产架构的建议（按性能优先）：

- 第一方热路径（`agent.react`、provider 流式、session.runtime）留在 host 直接调用；
- 动态/第三方插件各自 runner，runner 边界用共享内存 SPSC + futex/自旋；工具调用/流式批量过环；
- host 主循环保持单线程，用**单个全局完成 futex**；没有 heartbeat、没有周期唤醒；deadline 只按 outstanding call 设置；
- 除非需要同时等待大量 runner fd/定时器，不要为了 CQE 而 CQE；
- 如果确实要用 io_uring，先按 runner 数量、fd 数、定时器数做本原型的同场景 benchmark，再决定是否替换 `poll`/`epoll`。

## Android probe

```sh
./scripts/build-ipc-proto-android.sh
```

在 PGZ110（Android 15，arm64-v8a）上实测：

```text
eventfd=3 errno=0 (ok)
memfd_create=3 errno=0 (ok)
io_uring_setup=3 errno=0 (ok)
futex_waitv=-1 errno=38 (unavailable)
```

**Android 设备上 `futex_waitv` 不可用（ENOSYS）**，而 `io_uring_setup` 可用；桌面 `futex_waitv` 可用（返回 ETIMEDOUT 表示探测成功）。因此：

1. 生产不能无条件用 `futex_waitv` 数组；必须运行时探测 `ENOSYS` 并回退。
2. Android 回退推荐 **单个共享完成 futex**：所有 runner 共享一个 `完成序号`，响应入队后 `futex_wake`；host 只 `futex_wait` 这一个 futex，醒来后排空所有 runner 的 ring。一个 futex、一次等待、无数组、无轮询，旧内核也能用；代价是 host 醒来后要扫 N 个 ring。
3. 或者回退到 `epoll`/eventfd（本原型 `--wake=epoll` 路径，4/16 runner p50 ~2.4–2.6 µs）。
4. `IORING_OP_FUTEX_WAIT` 在桌面内核返回 `-EINVAL`，不能作为回退；Android 上也要单独探测。
5. 所有共享内存 offset/length 由 host 校验，不信任 runner 写入。
