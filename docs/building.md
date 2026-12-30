# 构建、测试与安装

驱动目标为 **Universal KMDF 1.33 + NetAdapterCx 2.3**（`a222.vcxproj` 编译配置锁在 2.3 头文件，兼容 Build 22621+）。

---

## 1. 构建环境

- **Windows 宿主机**：
  - Visual Studio 2022（勾选 *Desktop development with C++* 和 **MSVC ARM64 build tools**）
  - Windows SDK & WDK `10.0.26100.0`（带 Spectre-mitigated ARM64 库）
- **Linux / WSL（可选，跑纯 C 单测）**：
  - `gcc`、`make`
  - 跑 ARM64 交叉单测再加 `aarch64-linux-gnu-gcc` 和 `qemu-aarch64`

---

## 2. 编译驱动

打开 Visual Studio 的 Developer Command Prompt / PowerShell（或先 `call VsDevCmd.bat`）：

```powershell
# ARM64 Release（日常使用）
msbuild a222.sln /p:Configuration=Release /p:Platform=ARM64

# ARM64 Debug（带 DbgPrintEx 日志输出）
msbuild a222.sln /p:Configuration=Debug /p:Platform=ARM64
```

也可以在 VS IDE 里直接打开 `a222.sln` 选 `Release | ARM64` 构建。

产物目录：`ARM64\Release\a222\`（或 `ARM64\Debug\a222\`），包含：
- `a222.sys` — 驱动二进制
- `a222.inf` — 由 `a222.inx` 经 `StampInf` 生成的安装文件
- `a222.cat` — `Inf2Cat` 生成的 catalog（WDK 默认用本机自动创建的测试证书签名）
- `ARM64\Release\a222.pdb` — 调试符号

---

## 3. 签名与安装

### 开启测试签名

驱动没有 WHQL 签名，目标机需先开测试签名（重启生效）：

```cmd
bcdedit /set testsigning on
```

如果是在另一台机器上编译，需要把编译机的测试证书（或你自己用 `signtool` 签的证书）导出为 `.cer`，在目标机导入到 `Root` 和 `TrustedPublisher`：

```cmd
certutil -addstore Root test.cer
certutil -addstore TrustedPublisher test.cer
```

### 安装 / 更新 / 卸载

常规 Windows：

```cmd
:: 安装
pnputil /add-driver a222.inf /install

:: 查看已安装的 oemXX.inf
pnputil /enum-drivers

:: 卸载（替换 oemXX.inf）
pnputil /delete-driver oemXX.inf /uninstall
```

WinPE（测试签名或无签名校验环境）：

```cmd
drvload a222.inf
```

---

## 4. 运行纯 C 单元测试

`hns3_proto.h` 不依赖 WDK，和 `tests/test_proto.c` 一起用 `-std=c11 -Wall -Wextra -Werror` 编译：

```bash
# 本机架构
make -C tests test

# ARM64 静态编译 + qemu-aarch64 模拟跑
make -C tests test-arm64

# 清理
make -C tests clean
```

---

## 5. 调试日志

- **ETW TraceLogging**（Release / Debug 都有）：
  - Provider 名称：`A222.Trace.Provider`
  - GUID：`{d48b6e0c-c174-48fa-9570-bdfffbfa59e3}`
  - 抓取示例：
    ```cmd
    logman create trace a222 -p {d48b6e0c-c174-48fa-9570-bdfffbfa59e3} 0xffffffff 5 -o a222.etl -ets
    :: 复现问题后停止
    logman stop a222 -ets
    ```
- **内核调试器（KD）**：Debug 构建额外把关键信息打到 `DbgPrintEx(DPFLTR_IHVNETWORK_ID, ...)`，在 KD 里打开过滤即可看到：
  ```text
  ed nt!Kd_IHVNETWORK_Mask 0xF
  ```
