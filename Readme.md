# a222

华为鲲鹏 920（Hi1620 / HNS3 v2）网卡的非官方 Windows ARM64 驱动，基于 KMDF 1.33 + NetAdapterCx 2.3。

## 支持的设备

- 系统：Windows 11 22H2+（Build >= 22621，NetAdapterCx 2.3）。22621 / 23H2 在鲲鹏 920 上不需要 `undefshim`；目前实测环境是 Windows 11 24H2（Build 26100，鲲鹏 920 启动 26100 需要配合 `undefshim`）。
- 设备：目前只管 PF（主要是 HNS3 v2，PCI rev `0x21`），不管 VF。

| Hardware ID | 说明 | 实机状态 |
| --- | --- | --- |
| `PCI\VEN_19E5&DEV_A220` | HNS3 Ge（1G 电口，无 DCB） | INF 已配，未实测 |
| `PCI\VEN_19E5&DEV_A221` | HNS3 25Ge（常见 1G 电口 PHY 如 RTL8211F，无 DCB） | 已验证 |
| `PCI\VEN_19E5&DEV_A222` | HNS3 25Ge RDMA（10G/25G 光口，支持 DCB） | 已验证（10G SFP+） |
| `PCI\VEN_19E5&DEV_A223` | HNS3 25Ge RDMA MACSec | INF 已配，MACSec 未做 |

## Quick Start

没有 WHQL 签名，装之前先开测试签名（重启生效）：

```cmd
bcdedit /set testsigning on
```

安装或临时加载：

```cmd
pnputil /add-driver a222.inf /install
:: WinPE 下直接：
drvload a222.inf
```

自己编译（需要 VS 2022 + WDK 10.0.26100.0）：

```powershell
msbuild a222.sln /p:Configuration=Release /p:Platform=ARM64
```

纯 C 协议单测：

```cmd
:: Windows (Developer Command Prompt, nmake + cl)
cd tests && nmake /nologo /f Makefile.nmake test
```

```bash
# Linux / WSL (gcc + qemu-aarch64)
make -C tests test test-arm64
```

Jumbo 帧（1514 / 4088 / 9014）、RSS、checksum offload、LSOv2、RSC、802.1Q / 802.1p、静态 `VlanID`、Flow Control、Interrupt Moderation / `ITR`、Speed & Duplex 和 `NetworkAddress` 都可以在设备管理器的「高级」页里改。

## 进度与路线图

### 已完成

- **基础与多队列**：PF 初始化（CSQ / Packet Buffer / TC0 TM）、多向量 MSI-X + GL interrupt coalescing、最多 8 队列 RSS + multi-queue TX、shared TQP 启停与 RX parking 加固
- **数据面与 offload**：driver-managed cached DMA zero-copy RX pool、IPv4/TCP/UDP TX/RX checksum offload（含 v2 UDP tunnel 端口 erratum 软件 fallback）、TCPv4/v6 LSOv2（含 8-BD 窗口 erratum bounce linearize）、HW GRO/RSC（`0x0C10`）、9K Jumbo 与 multi-BD RX
- **过滤与 VLAN**：32 项 PF 硬件 multicast MAC 表（溢出自动 fallback 到 MC promisc）、IEEE 802.1Q VLAN / 802.1p tagging 与静态 `VlanID`
- **介质、电源与诊断**：光口 SFP 速率/EEPROM/SFF-8472 DDM、电口 Clause-22 MDIO PHY 协商、D3/D0 suspend-resume、Misc vector 异步 reset 恢复、硬件 MAC/TQP stats 与 WDF IOCTL 诊断工具 `tools/a222diag.exe`

### 还没做 / 后续计划

- **RoCEv2（HIP08）**：Windows 11 24H2 的 NetAdapterCx 2.5 没开放内核 NDKPI，原路做不了原生 SMB Direct。打算先写一套框架无关的 HIP08 RoCEv2 核心，走 WDF IOCTL / 用户态 NDv2；后面真需要 SMB Direct 再套 NDIS 6.8x Miniport
- **其他缺失特性**：SR-IOV VF 与 CRQ、多 TC / DCB / PFC、RAS 硬件错误解码、PTP 时间戳、MACSec、Wake-on-LAN、HNS3 v3（rev `0x30`）适配、Driver Verifier 长期压测

## 文档

- [构建、测试与安装](docs/building.md)
- [硬件细节](docs/hardware.md)
- [项目架构](docs/architecture.md)

## 开源协议

`AGPL-3.0-or-later`，详见 [LICENSE](LICENSE)。
