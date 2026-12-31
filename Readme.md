# a222

华为鲲鹏 920（Hi1620 / HNS3 v2）网卡的非官方 Windows ARM64 驱动，基于 KMDF 1.33 + NetAdapterCx 2.3。

## 支持的设备

- 系统：Windows 11 22H2+（Build >= 22621，NetAdapterCx 2.3）。22621 / 23H2 在鲲鹏 920 上不需要 `undefshim`；目前实测环境是 Windows 11 24H2（Build 26100，鲲鹏 920 启动 26100 需要配合 `undefshim`）。
- 设备：目前只管 PF（主要是 HNS3 v2，PCI rev `0x21`），不管 VF。

| Hardware ID | 说明 | 实机状态 |
| --- | --- | --- |
| `PCI\VEN_19E5&DEV_A220` | HNS3 Ge（1G 电口，无 DCB） | INF 已配，未实测 |
| `PCI\VEN_19E5&DEV_A221` | HNS3 25Ge（常见 1G 电口 PHY 如 RTL8211F，无 DCB） | 已验证 |
| `PCI\VEN_19E5&DEV_A222` | HNS3 25Ge RDMA（10G/25G 光口，支持 DCB） | 已验证（10G SFP+ / 25G SFP28 RS-FEC） |
| `PCI\VEN_19E5&DEV_A223` | HNS3 25Ge RDMA MACSec | INF 已配，MACSec 未做 |

## Quick Start

没有 WHQL 签名，装之前先开测试签名（重启生效）：

```cmd
bcdedit /set testsigning on
```

安装或临时加载：

```cmd
pnputil /add-driver a222\a222.inf /install
pnputil /add-driver a222pll\a222pll.inf /install
:: WinPE 下直接：
drvload a222pll\a222pll.inf
drvload a222\a222.inf
```

自己编译（需要 VS 2022/2026 + WDK 10.0.26100/28000）：

```powershell
msbuild a222.sln /p:Configuration=Release /p:Platform=ARM64
```

纯 C 协议与驱动逻辑单测（`test_proto` + `test_pll` + `test_dim` + `test_ras` + `test_selftest`）：

```cmd
:: Windows (Developer Command Prompt, nmake + cl)
cd tests && nmake /nologo /f Makefile.nmake test
```

```bash
# Linux / WSL (gcc + qemu-aarch64)
make -C tests test test-arm64
```

Jumbo 帧（1514 / 4088 / 9014）、RSS、checksum offload、LSOv2、RSC、802.1Q / 802.1p、静态 `VlanID`、Flow Control、Interrupt Moderation / `ITR`（默认 `Adaptive` 动态 DIM）、Speed & Duplex（含 25G）、`FecMode`（25G 默认自动 RS-FEC）、`NetworkAddress` 和 `Allow25GWithoutPllHelper` 都可以在设备管理器的「高级」页里改。

## 仓库目录与模块

- `a222/` — HNS3 v2 NIC 主驱动（KMDF 1.33 + NetAdapterCx 2.3，`AGPL-3.0-or-later`）
- `a222pll/` — Hi1620 `NIC_PLL1` 1G/2G 辅助驱动（KMDF 1.33，绑定 `ACPI\DIXY9201` 与强制回退 `ROOT\A222PLL`，`AGPL-3.0-or-later`）
- `a222ctl/` — 管理员诊断与控制工具（`info` / `stats` / `sfp` / `ras` / `led` / `selftest` / `pll` / `pll hold` / `pll install-root` / `pll uninstall-root`，`MIT`）
- `include/` — 共享 IOCTL 与 SFP 解析头文件 `a222_ioctl.h` / `a222pll_ioctl.h` / `a222_sfp.h`（`MIT`）
- `tests/` — 纯 C 离线单元测试（`test_proto` + `test_pll` + `test_dim` + `test_ras` + `test_selftest`）

### 25GbE 严格策略（`a222pll`）

鲲鹏 920 桌面主板（如 D920L11）原厂 BIOS 会把 `NIC_PLL1` 降频到 1000 MHz，直接跑 25GbE 会产生高误码率。因此 `a222.sys` 默认执行严格策略：
- 检测到 `a222pll.sys` 时，切 25G 前自动投票升频到 2000 MHz，降回 ≤10G / 休眠 / 卸载后释放投票回落 1000 MHz。
- 未检测到 `a222pll.sys` 且 `Allow25GWithoutPllHelper = 0`（默认）时，严格封顶 10G。
- 已通过 BIOS 补丁固化 `NIC_PLL1 = 2000 MHz` 且不装 `a222pll.sys` 的机器，可在高级属性里手动启用 `Allow25GWithoutPllHelper = 1`。

## 进度与路线图

### 已完成

- **基础与多队列**：PF 初始化（CSQ / Packet Buffer / TC0 TM）、多向量 MSI-X + 动态中断聚合 DIM（默认 `ITR = Adaptive`，按队列自动调优 `GL0`/`GL1`）、最多 8 队列 RSS + multi-queue TX、shared TQP 启停与 RX parking 加固
- **数据面与 offload**：driver-managed cached DMA zero-copy RX pool、IPv4/TCP/UDP TX/RX checksum offload（含 v2 UDP tunnel 端口 `4789`/`4790`/`6081` 软件校验和 fallback + 65B 最小帧长 padding erratum）、TCPv4/v6 LSOv2（含 8-BD 窗口 erratum bounce linearize）、HW GRO/RSC（`0x0C10`）、9K Jumbo 与 multi-BD RX
- **过滤与 VLAN**：32 项 PF 硬件 multicast MAC 表（溢出自动 fallback 到 MC promisc）、IEEE 802.1Q VLAN / 802.1p tagging 与静态 `VlanID`
- **介质、电源、可靠性与诊断**：光口 SFP 速率/EEPROM/SFF-8472 DDM、电口 Clause-22 MDIO PHY 协商、D3/D0 suspend-resume、Misc vector 异步 reset 恢复、RAS & MSI-X 硬件错误上报/解码与分级恢复（`a222ctl ras`）、端口定位 LED 闪烁与句柄自动释放（`a222ctl led`）、离线环回自检（APP / SerDes / Copper PHY，`a222ctl selftest`）、`a222pll` Hi1620 `NIC_PLL1` 1G/2G 投票切换、硬件 MAC/TQP stats 与管理员命令行工具 `a222ctl.exe`

### 还没做 / 后续计划

- **RoCEv2（HIP08）**：Windows 11 24H2 的 NetAdapterCx 2.5 没开放内核 NDKPI，原路做不了原生 SMB Direct。打算先写一套框架无关的 HIP08 RoCEv2 核心，走 WDF IOCTL / 用户态 NDv2；后面真需要 SMB Direct 再套 NDIS 6.8x Miniport
- **其他缺失特性**：SR-IOV VF 与 CRQ、多 TC / DCB / PFC、PTP 时间戳、MACSec、HNS3 v3（rev `0x30`）适配、Driver Verifier 长期压测
- **已验证硬件/框架边界（HNS3 v2 & NetAdapterCx 2.3/2.5 不支持）**：HNS3 v2（rev `0x21`）硬件不具备 TX USO、RX URO、硬件 Wake-on-LAN（WoL）及 D3 ARP/NS offload；NetAdapterCx 2.3/2.5 未公开 `OID_QOS_*` 与封装隧道（VXLAN/NVGRE）offload 接口

## 文档

- [构建、测试与安装](docs/building.md)
- [硬件细节](docs/hardware.md)
- [项目架构](docs/architecture.md)

## 开源协议

- 内核驱动（`a222/`、`a222pll/`）：`AGPL-3.0-or-later`，详见 [LICENSE](LICENSE)。
- 公共 IOCTL 头文件（`include/`）与用户态工具（`a222ctl/`）：`MIT`。
