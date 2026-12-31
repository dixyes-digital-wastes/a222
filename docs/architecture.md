# a222 项目架构

硬件细节见 [hardware.md](hardware.md)，这里只讲驱动代码怎么组织、为什么这么设计。

---

## 1. 模块分工

整体采用扁平多模块布局：
- `a222/`：HNS3 v2 NIC 驱动（纯 C 协议层 `a222_proto.h` + KMDF 1.33 / NetAdapterCx 2.3 内核适配层）
- `a222pll/`：Hi1620 `NIC_PLL1` 辅助驱动（纯 C 投票/解码逻辑 `a222pll_logic.h` + KMDF 1.33 `a222pll.c`）
- `a222ctl/`：用户态管理员诊断与控制工具（`a222ctl.c` + UAC `requireAdministrator` manifest）
- `include/`：共享 IOCTL 与 SFP 解析头文件（`a222_ioctl.h`、`a222pll_ioctl.h`、`a222_sfp.h`）

| 文件 | 干嘛的 |
| --- | --- |
| `a222/driver.c` | `DriverEntry`、TraceLogging 注册、`EvtDriverDeviceAdd` 创建 `WDFDEVICE` 和 `NETADAPTER` |
| `a222/device.c` | `PrepareHardware` / `ReleaseHardware`：PCI 读取、BAR2 映射、64-bit SG `DmaEnabler`、CSQ / `a222pll` 客户端 / PF 初始化、TQP 分配、MSI-X 创建、`AdapterStart` |
| `a222/adapter.c` | 读 INF 高级参数（含 `FecMode`、`Allow25GWithoutPllHelper`），向 NetAdapterCx 报能力，处理 RSS / filter / checksum / GSO / RSC / 802.1Q 回调 |
| `a222/command.c` | CSQ ring 管理、同步/被动命令提交（`ExecuteCommandsSyncEx` / `ExecuteCommandsPassiveSyncEx`）和基础/reset/TQP/MDIO 封装 |
| `a222/hw_init.c` | PF 完整初始化（`A222InitHardwarePf`）、25G 严格速率策略与 `0x031A` RS-FEC、Packet Buffer/MTU、TM/TC0、RSS/VLAN/MC/GRO、1s link 轮询、D3/D0 suspend-resume、异步 reset 恢复 |
| `a222/pll_client.c` | 发现并跟踪 `GUID_DEVINTERFACE_A222_NIC_PLL` 远程 `WDFIOTARGET`（含 PnP 到达/移除回调与 2G 投票管理） |
| `a222/ioctl.c` | `GUID_DEVINTERFACE_A222_DIAG` 诊断 IOCTL（`SYSTEM`/Administrators ACL + 校验） |
| `a222/interrupt.c` | MSI-X 向量创建（Vector 0 Misc + `1..N` Data）、ISR/DPC、GL0/GL1 配置与 mask |
| `a222/ring.c` | `A222PacketDesc` 布局、TQP TX/RX descriptor ring 与 4KB `DummyRxSink` 分配 |
| `a222/queue.c` | TX/RX 队列启停、zero-copy 与 64KB bounce TX、driver-managed cached RX pool 及延迟回收 |
| `a222/power.c` | `EvtDeviceD0Entry` / `EvtDeviceD0Exit` 入口 |
| `a222/a222_proto.h` | OS 无关纯 C 算法与编解码，和 `tests/test_proto.c` 共用 |
| `a222/a222_magics.h` / `trace.h` | 寄存器/Opcode 常量；TraceLogging + Debug 下 `DbgPrintEx` 镜像 |
| `a222pll/a222pll_logic.h` | 纯 C `NIC_PLL1` 频率解码、TSV110 MIDR 校验与多句柄引用计数状态机，和 `tests/test_pll.c` 共用 |
| `a222pll/a222pll.c` | KMDF 1.33 驱动，绑定 `ACPI\DIXY9201` / `ROOT\A222PLL`，通过 `WDFWAITLOCK` 串行执行 BL1 锁相序列并限制为 `SYSTEM`/Administrators |
| `a222ctl/a222ctl.c` | 管理员命令行工具：`info`、`stats`、`sfp`、`pll`、`pll hold`、`pll install-root`、`pll uninstall-root` |

---

## 2. 生命周期（PnP / 电源 / Reset）

- **启动**：`PrepareHardware` 里按顺序跑完 BAR2 映射 -> MSI-X 创建 -> `DmaEnabler`（最大传输长度 `65536` B）-> CSQ -> 固件/资源/配置查询 -> TQP + `DummyRxSink` -> `ResetWorkItem` / `RxPoolReapWorkItem` -> 读 INF 参数 -> `A222PllClientInit` -> `MacStateLock` 保护下的 `A222InitHardwarePf`（含延迟 `a222pll` 到达补升速）-> 开启 Misc 向量 -> `AdapterStart` -> `LinkTimer`。
- **卸载 / PnP rebalance**：`ReleaseHardware` 先关全部向量并 `KeFlushQueuedDpcs()`、flush `ResetWorkItem`、停 link 定时器，再在 `MacStateLock` 下关 MAC、降速至 `<= 10G`、停 CSQ，随后释放 2G PLL 投票并清理 `PllClient`；最后调 `A222ReapRetiredRxPools(adapter, TRUE)` **等所有 retired RX pool 归还干净、全部 `FreeCommonBuffer` 完**，才删 `DmaEnabler` 和清 shadow state。
- **D3 / D0 suspend-resume**：`D0Exit` 关中断、停 link、关 MAC、降速至 `<= 10G`、触发 PF function reset、禁用 CSQ、释放 2G PLL 投票、等 100 ms 置 `SW_RST_RDY`；`D0Entry` 在 `MacStateLock` 下保存 MC/promisc/RSS shadow state，等 reset 清零后重配 CSQ，重跑 `A222InitHardwarePf` 并把 shadow state 全量刷回硬件。
- **异步 HW reset**：Misc Vector 0 ISR 只做三件事——mask Vector 0、标 `CSQ.disabled = TRUE`、记录 `PendingResetBits`，然后交 DPC -> `PASSIVE_LEVEL` 的 `ResetWorkItem` 完成握手；最后调 `WdfDeviceSetFailed(WdfDeviceFailedAttemptRestart)` 让框架无竞态地把整个设备和队列重建一遍。

---

## 3. 锁与 ARM64 内存序

### 锁顺序（外 -> 内）

1. `adapter->MacStateLock`（`KMUTEX`，`PASSIVE_LEVEL`）：串行化控制面配置、link 轮询、电源、reset 和 RX pool 回收。
2. `adapter->PllClient.Lock`（`WDFWAITLOCK`，`PASSIVE_LEVEL`）：护着 `a222pll` 远程 `WDFIOTARGET` 和投票状态（严格位于 `MacStateLock` 内层）。
3. `adapter->RingStateLock`（`KSPIN_LOCK`，`DISPATCH_LEVEL`）：护着 `TxQueues[]` / `RxQueues[]` 指针数组、`ActiveQueueStartCount` 和 DPC 查找。
4. `tqp->Lock`（`KSPIN_LOCK`，`DISPATCH_LEVEL`）：护着单条 TQP 的共享启停状态（`TxStarted`、`RxStarted`、`RxParked`、`RingEnabled`、`HwTxNextToUse`、`DeferredTxDoorbell`）。
5. `adapter->CSQ.lock`（`KSPIN_LOCK`，`DISPATCH_LEVEL`）：护着 CSQ ring，这样在 `DISPATCH_LEVEL` 的回调（比如 `EvtSetReceiveFilter`）里也能同步发命令。

RX pool 热路径不拿锁，直接用 lock-free `SLIST`（`InterlockedPopEntrySList` / `InterlockedPushEntrySList`）。

### ARM64 弱内存序

- 写完 CSQ / TX / RX descriptor -> `KeMemoryBarrier()` -> 写 doorbell。
- 看到 `CSQ_HEAD == nextToUse` 或 `VLD` 翻转 -> `KeMemoryBarrier()` -> 读回写数据。
- 写 `0` mask 中断向量后紧跟一次 MMIO 回读 flush posted write，再 `KeFlushQueuedDpcs()`。

---

## 4. 数据面核心设计

### 4.1 为什么要自己管 cached RX pool

Multi-BD RX（64KB HW GRO/RSC、9K Jumbo）需要驱动在单个 `NET_PACKET` 上 zero-copy 挂多个 Fragment，而 NetAdapterCx 明确禁止 `(AllocationMode=System, AttachmentMode=Driver)`（`NetAdapterStart` 直接返 `0xC0000001`）。所以切到了 `NET_ADAPTER_RX_CAPABILITIES_INIT_DRIVER_MANAGED`：

- **Cached DMA 内存**：拿到底层 `DMA_ADAPTER` 后用 `AllocateCommonBuffer(..., CacheEnabled = TRUE)` 按 64 KB 分块申请（ARM64 WBWA cache，不走 uncached memory），切成 2 KB 或 4 KB buffer。
- **池大小**：2 KB 模式配 **4× `DescCount`（4096 块 = 8 MB/队列）**（4 KB 模式 2×），对齐 `FragmentRing`。实测配 2× 时多流 64KB GRO 突发容易把池抽干，导致硬件 `FBDNUM == 0` 发 PAUSE 帧掉速。
- **防 lost-wakeup race**：池空时 `EvtRxQueueAdvance` 置 `RefillNeeded = 1` 再复查一次；`A222ReturnRxBuffer` 还回 buffer 后看到 `RefillNeeded != 0` 且通知开着就唤醒队列；`EvtRxQueueSetNotificationEnabled` 同步查 `!Primed` 和 `RefillNeeded`，堵死 initial prime 或高负载下的 lost-wakeup race。
- **延迟回收**：`EvtRxQueueCleanup` 可能跑在 `DISPATCH_LEVEL`（不能调 `FreeCommonBuffer`），且上层可能还捏着没还的包。所以每个 pool 建好就挂进 `adapter->RxPools`，清理时只置 `Retired = 1` 减 `RefCount`；等 `RefCount` 归零由 `A222ReturnRxBuffer` 触发 `RxPoolReapWorkItem` 在 `PASSIVE_LEVEL` 真正释放。

### 4.2 Shared TQP 启停与 RX parking

HNS3 v2 的 TX/RX 共用 `RING_EN`，但 NetAdapterCx 会各自独立启停：

- 首次启动必须等 RX 填满整环才拉高 `RING_EN = 1`；TX 先发来的计数先攒在 `DeferredTxDoorbell`，等 RX 拉高 `RING_EN` 时一起补写 doorbell。
- **RX 先停、TX 还在跑**：不能关 `RING_EN`，也不能缩 `RX_RING_BD_NUM`。把整环 `TQPDescNum` 个 RX BD 全指向共享的 4 KB `DummyRxSinkPa`（`RxParked = TRUE`）吸收残余入站 DMA；之后如果 RX 在 parked 状态下重启，直接触发一次干净的 adapter restart 来 reset TQP。
- **TX cancel**：ring 开着就先 stall 50 us，再在 `PASSIVE_LEVEL` 每次睡 1 ms 最多等 5 ms drain 完 in-flight BD；ring 没开就直接 rollback 未写 doorbell 的 BD 和 `HwTxNextToUse`；RX 还在跑且 drain 超时就触发安全重启。

### 4.3 Multi-queue TX 与 bounce buffer fallback

`ActiveQueueCount = min(TQPNum, ActiveInterruptCount - 1, 8)`，第 `q` 队列绑到 MSI-X 向量 `V = q + 1`。常规包和合规 TSO 包全走 zero-copy；踩到 `< 33B` 短包、非 TSO `> 8 BD`、TSO 8-BD 滑动窗口 erratum、或 UDP `4789/4790/6081` checksum erratum 时，自动拷进每队列预分配的 64 KB DMA bounce buffer 单 BD 发出去。

### 4.4 Offload 与 filter 联动

- **HW GRO / RSC**：`0x0C10` 是全局单 bit 且合并后不重算 TCP checksum，所以只在 `RxRscIPv4 && RxRscIPv6 && RxCsumIPv4 && RxCsumTcp` 全开时才打开 HW GRO。
- **VLAN**：初始化时关掉硬件 RX VLAN drop filter，按 `*PriorityVLANTag` 控制 `0x0F02` 外层 strip，再用 `A222RxVlanFilter` 挡住 priority-only 模式下的跨 VLAN 泄漏并处理静态 `VlanID`。
- **MC overflow**：硬件 multicast 表满了（`resp_code == 3`）自动置 `McTableOverflow` 开 MC promisc，删回容量内再切回精确过滤。

---

## 5. 测试与调试

- **纯 C 单元测试**：CSQ ring、Packet Buffer 分配（带实机 golden vectors）、TM shaper、checksum、TSO 8-BD 窗口、MDIO 协商、VLAN 编解码过滤、HW GRO 解码都在 `a222/a222_proto.h`，`NIC_PLL1` 解码、MIDR 校验与多句柄投票状态机在 `a222pll/a222pll_logic.h`，用 `make -C tests test test-arm64`（`-Wall -Wextra -Werror`，x86_64 + `qemu-aarch64`）回归；驱动里靠 `C_ASSERT` 锁死 descriptor 与 IOCTL 结构体大小。
- **日志**：ETW TraceLogging Provider `A222.Trace.Provider`（`{d48b6e0c-c174-48fa-9570-bdfffbfa59e3}`）；Debug 构建同步打到 `DbgPrintEx(DPFLTR_IHVNETWORK_ID, ...)`。

---

## 6. 后续 RoCEv2 的框架考量

Windows 11 24H2（Build 26100）里 `netadaptercx.sys` 2.5 没有暴露内核 NDKPI，而且 `tcpip.sys` 要求 NDKPI 和以太网 L2 在同一个 NDIS Miniport 上。所以后面做 RoCEv2 打算分两步：
1. 在 `a222` 里把 HIP08 RoCEv2 硬件核心（CMQ / HEM / EQ / QP / MR）写成框架无关模块，复用 BAR2，先走独立 WDF 设备接口 / IOCTL 做 loopback 验证和可选的用户态 NDv2 DLL。
2. 真要原生内核 SMB Direct / NDKPI 时，直接把这套硬件核心和 `a222_proto.h` 搬到 NDIS 6.8x Miniport 壳子里。
