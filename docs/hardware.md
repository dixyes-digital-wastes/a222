# HNS3 v2（Hi1620 / 鲲鹏 920）硬件细节

**没有公开文档，以下都是从 Linux `hns3` 源码读出来 + 鲲鹏 920 实机摸出来的，不保真。**

---

## 1. PCI ID、BAR 与 v2 基线

Vendor ID 是 `0x19E5`。目前只在意 PF（`vport_id = 0`），VF（`0xA22E`/`0xA22F`，`vport_id >= 1`）暂不管。

- **DCB 能力按 Device ID 写死**（不是看固件标志）：`0xA220`/`0xA221` 无 DCB（`tc_max = 1`）；`0xA222`–`0xA226` 支持 DCB（`tc_max = cfg.tc_count`）。
- **BAR2（`0x100000` = 1 MB）**：Windows 里是主内存资源，覆盖 NIC 寄存器、CSQ/CRQ、MSI-X、TQP，以及 HIP08 RoCE 寄存器（HIP08 不用 BAR4）。
- **HNS3 v2（PCI rev `0x21`）硬限制**：
  - 没有 `TQP_TXRX_INDEP`：一个 TQP 的 TX/RX 共用同一个 `RING_EN_REG (+0x90)`，不能单独开关。
  - 没有 `TX_PUSH`、没有 `INT_QL`（别写 QL 寄存器，也无 CQE-mode DIM）、没有 `HW_TX_CSUM`（TX checksum offload 必须主机预填伪首部和，`mss_hw_csum` bit 14 保持 0）。
  - 硬件不支持 TX USO、RX URO、硬件 Wake-on-LAN（WoL）和 D3 ARP/NS offload。
  - RSS indirection table 固定 `512` 项，Toeplitz key `40` 字节；最大帧长 `9728` B；GL 单位 **2 us**。
  - TX 最小帧长 **33 B**（发往 UDP `4789`/`4790`/`6081` 端口时为 **65 B**）；非 TSO 最多 **8 BD**；TSO 最多 **63 BD**，单 BD 最大 `65535` B。

---

## 2. 命令队列（CSQ / CRQ）

绝大部分配置走 DMA 命令队列发给板载 IMP 固件：
- **CSQ（主机 -> 固件）**：`BAR2 + 0x27000`
- **CRQ（固件/VF -> 主机）**：`BAR2 + 0x27018`（目前不用）

### 寄存器（相对 `0x27000` / `0x27018`）

- `+0x00` / `+0x04`：队列物理基址低/高 32 位
- `+0x08`：`DEPTH`，低 16 位写 `desc_num >> 3`（1024 项写 `128`）；**bit 16 是 `SW_RST_RDY` 握手位，平时写 DEPTH 必须保留原值，别顺手清掉**
- `+0x10`：`TAIL`（主机写，推进提交）
- `+0x14`：`HEAD`（硬件写，追上 `TAIL` 表示跑完）

### 32 字节命令描述符（小端）

```c
#pragma pack(push, 1)
typedef struct _A222CmdDesc {
    USHORT opcode;
    USHORT flags;
    USHORT ret;
    USHORT reserved;
    ULONG  data[6];
} A222CmdDesc;
#pragma pack(pop)
```

- **Flags**：写固件用 `0x0011`（`IN | NO_INTR`），读固件用 `0x0019`（`IN | WR | NO_INTR`）；多描述符 chained 命令除了最后一条，前面都要加 `NEXT (BIT(2))`。
- **返回值 `ret`**：`0` 成功，`2` 是 `NOT_SUPPORTED`。chained 命令里固件可能会把中间条目的 `flags`/`ret` 改脏（比如写成 4），**只看最后一条的 `ret`**。
- **`0x0025`（`GET_CFG_PARAM`）解析坑**：双描述符 32 字节，`cfgParam2` 的 `ExtSpeedAbility`（6 bit）要 `<< 8` 拼进 `SpeedAbility`（不是 `NUMANodeMap`）；`PFRSSSizeMax = shift ? (1 << shift) : VFRSSSizeMax`。

### 常用 Opcode 速查

| 分组 | Opcode | 干嘛的 |
| --- | --- | --- |
| 基础 / reset | `0x0001` / `0x700B` | 查固件版本 / 清残留资源（允许 `ret=2`） |
| | `0x0022` / `0x0023` / `0x0025` | 查 PF 状态、资源（TQP/Buffer/MSI-X）、配置参数 |
| | `0x0020` / `0x0026` | 触发 TQP 批量 reset 或 PF function reset（`0x80`） / 报 `PF_RST_DONE` |
| MAC / 介质 | `0x0301` / `0x0307` / `0x0308` / `0x0309` / `0x0315` | MAC 开关（`0x007E18C0`）、查 link、最大帧长、速率双工、关 loopback |
| | `0x7104` / `0x1900` | 光口查 SFP 活动速率（**只给 FIBER 用**） / 电口同步 Clause-22 MDIO（写 `0x0B` 读 `0x13`） |
| Buffer / TM | `0x0901`–`0x0905` | 片上 TX/RX private & shared packet buffer 及水位，单位 128 B，编码 `(bytes >> 7) \| 0x8000` |
| | `0x0701`–`0x0703`, `0x0709`, `0x0804`–`0x0815`, `0x0843` | MAC/PFC Pause、TC0 调度拓扑（PG/PRI/QS/NQ、权重、shaper、BP 映射） |
| TQP | `0x0A01` / `0x0B20` / `0x0B22` | 绑 TQP 到 PF（`tqp_flag=0x02`）/ 通用开关 / 单队列 reset（`req=1` -> 等 `ready` -> `req=0`） |
| Offload / RSS | `0x0C01` / `0x0C10` | TSO MSS 范围（`256..9668`） / HW GRO 全局开关 |
| | `0x0D01` / `0x0D02` / `0x0D07` / `0x0D08` | RSS 40B Toeplitz key、hash tuple、512 项 indirection table（32×16）、TC mode |
| 过滤 / VLAN | `0x0E01` / `0x1000` / `0x1001` / `0x1004` | promisc、UC(1 desc)/MC(3 desc 含 256-bit vport bitmap) MAC 表、UMV 空间 |
| | `0x0F01` / `0x0F02` / `0x1002` / `0x1003` / `0x1100`–`0x1102` | Vport TX/RX VLAN（`0x0F02` `0x02` 开外层 strip）、TPID `0x8100`、过滤开关与表 |
| 中断 / RAS | `0x1503` / `0x1504` | 把 TQP TX/RX ring 绑到或解绑自数据向量 `V`（1-based） |
| | `0x1510`–`0x1515` / `0x0B4A` / `0x1580`–`0x1581` | RAS & MSI-X 批量状态 BD 数查询与查询/W1C 清除（`0x1511`/`0x1512`/`0x1514`/`0x1515` 为 special bulk opcode，仅检查 `desc[0].ret`）、PPU `over_8bd_no_fe` DFX、RoCEE RAS |
| 诊断 / 环回 | `0xB000` / `0x1033` | 端口定位 LED 开关（`data` byte 3：`0`=OFF，`1`=ON） / SSU switch 参数（`BIT(1) ALW_LPBK`） |

---

## 3. 片上 Packet Buffer 分配

`0x0023` 返回的 `BufSize`、`TxBufSize`、`DvBufSize` 都是 128 B 单位（`<< 7` 变字节，`TxBuf`/`DvBuf` 为 0 时默认 `0x4000`/`0xA000` 向上 256B 对齐），`rx_all = pkt_buf - tx_buf`，`mps = clamp(mtu + 26, 1526, 9728)`：

- **非 DCB（`A220`/`A221`）**：全塞 shared buffer（`priv[0..7]=0`），不发 `0x0903`/`0x0904`。
- **DCB（`A222`+，单 TC0）**：优先拿 `rx_all * 90%`（向下 256B 对齐）当 TC0 private buffer 并配水位；空间不够再退回 private + shared 组合。改 MTU 时必须重算并重新下发 `0x0308` + `0x0901`–`0x0905`。

---

## 4. TQP 寄存器与几个坑

TQP（Transmit Queue Pair，每个含 1 TX + 1 RX）寄存器在 `BAR2 + 0x80000 + i * 0x200`：

- **RX**：`+0x00/+0x04` 基址，`+0x08` `BD_NUM`（写 `desc_num / 8 - 1`，72..32760 且 8 的倍数），`+0x0C` `BD_LEN`（`0=512, 1=1K, 2=2K, 3=4K`），`+0x18` `TAIL`，`+0x1C` `HEAD`（refill doorbell），`+0x20` `FBDNUM`
- **TX**：`+0x40/+0x44` 基址，`+0x48` `BD_NUM`，`+0x50` `TC`（单 TC 写 0），`+0x58` `TAIL`（TX doorbell），`+0x5C` `HEAD`，`+0x60` `FBDNUM`
- **共用使能**：`+0x90` `RING_EN`（bit 0 同时开关 TX 和 RX）

**几个大坑**：
1. **Doorbell 写增量**：`TX_RING_TAIL` 和 `RX_RING_HEAD` 写的是**这次新填了几个 BD（delta）**，不是绝对下标。
2. **初始化别写 `RX_RING_HEAD`**：reset 完硬件默认 `FBDNUM == BD_NUM`（以为你整环都填好了）。所以在全部 RX BD 填上有效 DMA 地址前**不能开 `RING_EN`**，不然硬件直接往物理地址 0 写。
3. **别热缩 `RX_RING_BD_NUM`**：没做 `0x0B22` reset 前缩小 `BD_NUM`，硬件现有的 `RX_RING_TAIL` 可能已经超出新长度，会导致越界 DMA。

---

## 5. 32 字节 TX / RX 描述符与 v2 Errata

### TX 描述符（`A222PacketDesc.tx`）

- 所有 offload 元数据（`vlanTag`、`typeCSVLANTSOLen`、`outerVLANTag`、`olTypeVLANLenMSec`、`paylenOL4Checksum`、`mssHWChecksum`）**只写在首 BD**，后续 BD 只填 `addr`、`sendSize` 和 `VLD`。
- `bdtp_fe_sc_vld_ra_ri`：每个 BD 置 `VLD (BIT(8)=0x0100)`，**最后一个 BD 再置 `FE (BIT(4)=0x0010)`**。发完后硬件清 `VLD`，回收直接轮询 `VLD == 0`（别靠 `TX_RING_HEAD`）。
- `typeCSVLANTSOLen`：`[1:0] L3T`（**`1=IPv6, 2=IPv4`**）、`[3:2] L4T`（**`1=TCP, 2=UDP`**，跟 RX 是反的！）、`[4] L3CS`、`[5] L4CS`、`[6] VLAN`、`[7] TSO`、`[15:8] L2LEN>>1`、`[23:16] L3LEN>>2`、`[31:24] L4LEN>>2`。
- `paylenOL4Checksum`：非 TSO 写整帧长度，**TSO 写纯 TCP payload 长度**；`mssHWChecksum`：TSO 写 `mss & 0x3FFF`，非 TSO 写 0。
- 开启 offload 时，IPv4 头里的 `check` 必须清 0，TCP/UDP 头里要放未取反的 pseudo-header sum（TSO 下 TCP 长度按 0 算，正好和 Windows NetAdapterCx 给的一样）。

**v2 TX Errata 清单**：
1. `< 33` 字节的帧硬件发不正常，必须软件 pad 到 33 字节。
2. 非 TSO 单包 `> 8` BD 会触发 `over_8bd_no_fe` 直接干出 PF reset。
3. **TSO 8-BD 滑动窗口 erratum**：`bd_count > 8` 时，必须同时满足 `bd_count <= 63`、`sum(bd[0..7]) >= hdr + mss`，以及所有 `i ∈ [0, bd_count - 9]` 满足 `sum(bd[i+1..i+7]) >= mss`，不满足就得 linearize；且 `l2+l3+l4 <= 480`。
4. **UDP tunnel 端口 checksum & 65B 最小长度 erratum**：普通非封装 UDP 发往 `4789`（VXLAN）/ `4790`（VXLAN-GPE）/ `6081`（Geneve）端口时，v2 硬件不仅会算错校验和（需软件计算），还要求线缆帧长 **>= 65 B**（短帧必须软件零填充到 65 B）。

### RX 描述符（`A222PacketDesc.rx`）

- 投递空缓冲时填 `addr` 并清 `BDBaseInfo = 0`。**硬件写回时会覆写 `0x00..0x07`（把 `addr` 盖掉）**，所以驱动必须自己留 shadow array。
- **Multi-BD（Jumbo / HW GRO）**：一包最多跨 64 个 BD。只有**末 BD（`FE = BDBaseInfo[8] == 1`）**里的 `pktLen`、`l234Info`、`rssHash`、`vlanTag`、`olInfo`、`L3L4P` 和 GRO 字段有效；收包前要先往后 peek 一整链，确认到 `FE=1` 为止每个 BD 都 `VLD=1` 再消费。
- **字段编码**：`L3ID = l234Info[7:4]`（`0=IPv4, 1=IPv6, 4=IPv4_OPT, 5=IPv6_EXT`）；`L4ID = l234Info[11:8]`（`0=UDP, 1=TCP`）；`FRAG = bit 12`；`L2E(16) | TRUNCAT(19)` 或 `pktLen==0` 直接丢；`L3L4P(11)` 置位且 `olInfo[11:8](OL4ID)==0` 才看 `L3E(17)`/`L4E(18)`/`UDP0(5)`。
- **VLAN strip**：看 `STRP_TAGP = l234Info[14:13]`（`1=outer, 2=inner, 3=both`），outer/both 的 TCI 在 `olInfo[31:16]`，inner 在 `rx.vlanTag`——这样不会把 `VID=0, PCP!=0` 的纯 802.1p 帧误判为无 tag。
- **HW GRO（`0x0C10`）**：`GRO_SIZE = BDBaseInfo[29:16]`，`GRO_COUNT = l234Info[29:24]`，`FIXID = l234Info[30]`，`ECN = l234Info[31]`，`GRO_SIZE > 0 && GRO_COUNT > 1` 即 coalesced 包。注意硬件合并后**不会重算 TCP 头里的校验和**，所以必须绑着硬件 RX IPv4/TCP checksum offload 一起开。

---

## 6. 中断（MSI-X）

- **Vector 0（Misc）**：使能在 `BAR2 + 0x20400`（1 开 0 关），**硬件不会 auto-mask**，ISR 里必须手动写 0，DPC 跑完再写 1。相关状态：`0x20800`（RO：bit 0 PTP，bit 5/6/7 Global/Core/IMP Reset，bits `[16:8]` MSI-X 硬件错误）、`0x20B00`（RAS PF/MPF NFE bits `[15:8]` 与 RoCEE RAS bits `[25:24]`）、`0x20700`（W1C）、`0x20600`（PF 其他中断，bit 6 使能全部 MSI-X 错误）、`0x27100`（CMDQ RX 源，写 0 清 bit 1）。
- **Data Vectors `V = 1..N`（v2 最多 64 个）**：
  - mask 寄存器：`base = BAR2 + 0x20000 + (V - 1) * 4`（1 开 0 关），**触发后硬件自动清 0 auto-mask**。
  - 相对 `base` 偏移：`+0x100` `GL0`（RX coalescing 间隔，2 us 单位，如 `0x0A`=20 us）、`+0x200` `GL1`（TX 间隔）、`+0x300` `GL2`、`+0x900` `RL`（Rate Limiter，禁用写 0）、`+0xE00/+0xF00` `QL`（v2 别写）。
  - **动态 DIM（`ITR = 6 / Adaptive`）**：因 v2 无 `INT_QL` / CQE-mode，驱动在 Data DPC 中基于 EQE-mode 每队列独立调节 `GL0`（RX 档位 `0/8/64/128/256 us`）和 `GL1`（TX 档位 `8/16/32/64/128 us`），仅在档位变化时写 MMIO。
- **绑定**：`0x1503` 用 1-based 向量号 `V`，每项 `(type & 3) | ((tqp_id & 0x7FF) << 2) | ((gl_idx & 3) << 13)`（`type`: `0=TX, 1=RX`；`gl_idx`: `0=GL0, 1=GL1`）。

---

## 7. 介质、Reset 与 HIP08 RoCEv2 备忘

- **光口 vs 电口**：光口轮询 `0x0307` + `0x7104`；电口走 `0x1900` 同步读 Clause-22 PHY（`BMSR` 需双读，PHY 和 MAC 同时 UP 才算 link up，协商出速率/双工/Pause 后同步写 `0x0309`/`0x0701`/`0x0810`）。
- **Reset 状态与握手**：`0x20A00`（Global/Core/IMP Reset 进行中）、`0x20C00`（`FUN_RST_ING`）。收到 Vector 0 reset 后：关 Vector 0 & 停 CSQ -> IMP reset 等 5 ms -> 清 `0x20700`（IMP 再清 `0x20600`）-> 等 100 ms -> 置 `0x27008` bit 16 (`SW_RST_RDY`) -> 轮询 `0x20A00 == 0 && 0x20C00 == 0` -> 重配 CSQ -> 发 `0x0026` -> 清 `SW_RST_RDY`。
- **RAS & MSI-X 硬件错误**：初始化时用 `0x1510`/`0x1513` 查 MPF/PF 状态 BD 数，并开启 COMMON/IGU_EGU/PPP/PPU/SSU/TM/MAC/NCSI/RoCEE 错误上报。中断到来后在 passive work item 中用 `0x1511`/`0x1512`/`0x1514`/`0x1515`（special bulk opcode，原始寄存器值平铺在 `desc[1..N-1]`）读出解码并原样清 `WR` 位回写 W1C；按严重级别执行非致命日志、PF function reset（`0x0020` bit 7）或 Global reset（`0x20A00` bit 0）。
- **LED 定位与离线环回自检**：`0xB000` 控制端口定位 LED（按打开的 `\diag` 文件对象引用计数并在 `IRP_MJ_CLEANUP` / 休眠 / 卸载时自动关灯）。离线环回自检暂停生产队列并在隔离的临时 TQP0 DMA 环上收发 142B 校验帧：APP 环回用 `0x0301` `BIT(15)`；SerDes serial/parallel 用 `0x0315`（`mask=0x01`/`0x04`）并在测试期间通过 `0x1033` 临时关闭 SSU `ALW_LPBK`（测试结束强制恢复 ON）；电口 PHY 环回通过 Clause-22 MDIO `BMCR` `0x4140`（1000M Full + Loopback）实现。
- **HIP08 RoCEv2（如 `A222`）**：RoCE CMQ（`0x07000`，初始化先写 `HEAD=0` 再写 `TAIL=0`）、Doorbell（`0x230`/`0x238`）、IRQ（`0x13000`）都在 BAR2；MSI-X 向量紧排在 `NICMSICount` 后面（`+0` 异常、`+1` AEQ、`+2..` CEQ，以后接 RoCE 中断时要放宽 `a222.inx` 里的 `MessageNumberLimit = 16`）。核心命令：`0x8000`/`0x8407`/`0x8001`/`0x8408`（HIP08 是 5 个 chained 描述符）/`0x8400`/`0x8406`/`0x8401`/`0x8506`，再配 Mailbox（`0x8504`/`0x8505`）、ExtDB（`0x850D`）、HEM、`EXT_LLM`（`0x8403`）、SMAC（`0x8501`）和 SGID（`0x8500`）。
