# A222

Unofficial Windows driver for PCI\VEN_19E5&DEV_A222

## details

**没有文档，以下都是从linux驱动源码读出来的，不保真**

目前先只支持PF（Physical Function），VF（Virtual Function）暂且不考虑

### PCI BAR

- BAR2: 配置寄存器空间，在Windows中是第2个memory resource

### CSQ/CRQ

A222的大部分配置通过命令队列配置，命令队列分为CSQ（Command Send Queue）和CRQ（Command Receive Queue）。其中CRQ用于PF和VF之间的通信，因此暂且不使用

#### 命令队列

CSQ的配置基址在`BAR2IOBASE + 0x27000`，CRQ的配置基址在`BAR2IOBASE + 0x28018`:

- +0x0: SQ队列基址低32位
- +0x4: SQ队列基址高32位
- +0x8: SQ队列深度，位1<<16表示开启队列，0-15位是队列深度（左移3就是队列元素数量）
- +0x10: SQ队列头指针（指向下一个NIC要接受的命令描述符）
- +0x14: SQ队列尾指针（指向NIC要接受的命令描述符结尾）

命令队列的命令描述符长这样：

```C
typedef struct _A222CmdDesc
{
    USHORT opcode;
    USHORT flags;
    USHORT ret;
    USHORT reserved;
    ULONG data[6];
} A222CmdDesc;
```

命令结果一个描述符不够用可能会返回多个

### PF，VF和VPORT

每个function对应一个vport_id，其中PF固定为0，VF的vport_id从1开始。

### TQP

源码中未找到TQP的缩写来源，猜测是Transmission Queue Pair。每个TQP包含一个发送队列和一个接收队列。

### 中断

第0个向量是misc中断，网卡PF通过CRQ通知VF链路变化之类的东西后触发

第1个向量开始是Vport的TQP（可能是transmission(i.e. tx+rx) queue pair）对应的中断

需要设置寄存器来开启中断：

中断配置基址为HCLGE_VECTOR_REG_BASE`0x20000` + (向量序号-1) * 4 + HCLGE_VECTOR_VF_OFFSET`0x100000` * vport_id

- +0x0: 中断使能 1为开启
- +0x100(HNS3_VECTOR_GL0_OFFSET): GL0 配置 `GL defines inter interrupt gap.`
- +0x200(HNS3_VECTOR_GL1_OFFSET): GL1 配置
- +0x300(HNS3_VECTOR_GL2_OFFSET): GL2 配置
- +0x900(HNS3_VECTOR_RL_OFFSET): `RL (Interrupt Rate Limiter)`
- +0xe00(HNS3_VECTOR_TX_QL_OFFSET): 只读 不知道是啥limit
- +0xf00(HNS3_VECTOR_RX_QL_OFFSET)

