# 构建、测试与安装

驱动目标为 **Universal KMDF 1.33 + NetAdapterCx 2.3**（`a222.vcxproj` 编译配置锁在 2.3 头文件，兼容 Build 22621+）。

---

## 1. 构建环境

- **Windows 宿主机**：
  - Visual Studio 2026（或 2022，勾选 *Desktop development with C++* 和 **MSVC ARM64 build tools** + ARM64 Spectre-mitigated libs）
  - WDK `10.0.28000`（VS 2026）/ `10.0.26100`（VS 2022）：装独立 WDK 安装包，或者直接用 NuGet 拉（`packages.config` 默认锁在 `10.0.28000.3231`）
- **Linux / WSL（可选，跑纯 C 单测）**：
  - `gcc`、`make`
  - 跑 ARM64 交叉单测再加 `aarch64-linux-gnu-gcc` 和 `qemu-aarch64`

---

## 2. 编译驱动

打开 Visual Studio 的 Developer Command Prompt / PowerShell（或先 `call VsDevCmd.bat`）。

如果本机没装独立 WDK，先用 NuGet 拉一份（`Directory.Build.props` 会自动接管）：

```cmd
nuget restore packages.config -PackagesDirectory packages
```

编译整个解决方案（同时构建 `a222`、`a222pll` 和 `a222ctl`）：

```powershell
# ARM64 Release（日常使用）
msbuild a222.sln /p:Configuration=Release /p:Platform=ARM64

# ARM64 Debug（带 DbgPrintEx 日志输出）
msbuild a222.sln /p:Configuration=Debug /p:Platform=ARM64

# 生成未签名产物（CI 默认方式，跳过 SignTool 和 Inf2Cat）
msbuild a222.sln /p:Configuration=Release /p:Platform=ARM64 /p:SignMode=Off /p:EnableInf2Cat=false
```

也可以在 VS IDE 里直接打开 `a222.sln` 选 `Release | ARM64` 构建，或单独用 `nmake` 编译 `a222ctl`：

```cmd
cd a222ctl && nmake /nologo /f Makefile.nmake all
```

产物目录：`ARM64\Release\`（或 `ARM64\Debug\`），包含：
- `a222\a222.sys` / `a222.inf` / `a222.cat` 及 `a222.pdb` — HNS3 v2 NIC 驱动
- `a222pll\a222pll.sys` / `a222pll.inf` / `a222pll.cat` 及 `a222pll.pdb` — Hi1620 `NIC_PLL1` 辅助驱动
- `a222ctl.exe` 及 `a222ctl.pdb` — 诊断与控制工具（内嵌 UAC `requireAdministrator` manifest）

---

## 3. 签名与安装

### 开启测试签名

驱动没有 WHQL 签名，目标机需先开测试签名（重启生效）：

```cmd
bcdedit /set testsigning on
```

### 给未签名产物（含 CI 下载包）自签

CI 产出的 `a222-ARM64-*-unsigned` 包含未签名的 `a222\a222.sys` + `a222.inf`（及 `a222.pdb`）、`a222pll\a222pll.sys` + `a222pll.inf`（及 `a222pll.pdb`）与 `a222ctl.exe`（及 `a222ctl.pdb`），用户自行用测试证书签名后安装：

```powershell
# 1. 生成本机代码签名测试证书（首次）
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject "CN=a222 Test" -CertStoreLocation Cert:\CurrentUser\My
Export-Certificate -Cert $cert -FilePath a222-test.cer

# 2. 分别给 a222 与 a222pll 生成 catalog 并签名（需 WDK 的 inf2cat / signtool）
inf2cat /driver:a222 /os:10_VB_ARM64
signtool sign /v /s My /n "a222 Test" /fd SHA256 a222\a222.sys a222\a222.cat
inf2cat /driver:a222pll /os:10_VB_ARM64
signtool sign /v /s My /n "a222 Test" /fd SHA256 a222pll\a222pll.sys a222pll\a222pll.cat
```

在目标机导入证书到 `Root` 和 `TrustedPublisher`：

```cmd
certutil -addstore Root a222-test.cer
certutil -addstore TrustedPublisher a222-test.cer
```

### 安装 / 更新 / 卸载

常规 Windows：

```cmd
:: 安装 NIC 驱动与 PLL 辅助驱动（ACPI\DIXY9201 存在时自动绑定）
pnputil /add-driver a222pll\a222pll.inf /install
pnputil /add-driver a222\a222.inf /install

:: 若主板无 ACPI\DIXY9201，可手动安装强制根枚举模式（需管理员）
a222ctl pll install-root a222pll\a222pll.inf
:: 卸载强制根枚举节点
a222ctl pll uninstall-root

:: 查看已安装的 oemXX.inf
pnputil /enum-drivers

:: 卸载（替换 oemXX.inf）
pnputil /delete-driver oemXX.inf /uninstall
```

WinPE（测试签名或无签名校验环境）：

```cmd
drvload a222pll\a222pll.inf
drvload a222\a222.inf
```

---

## 4. 运行纯 C 单元测试

`a222/a222_proto.h` 和 `a222pll/a222pll_logic.h` 不依赖 WDK，Windows 和 Linux 下都能直接编跑：

```cmd
:: Windows (Developer Command Prompt, nmake + cl, /std:c11 /W4 /WX)
cd tests
nmake /nologo /f Makefile.nmake test
nmake /nologo /f Makefile.nmake clean
```

```bash
# Linux / WSL (gcc, -std=c11 -Wall -Wextra -Werror)
make -C tests test
make -C tests test-arm64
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
- **内核调试器（KD）**：Debug 构建额外把关键信息打到 `DbgPrintEx(DPFLTR_IHVNETWORK_ID, ...)`（`a222pll` 使用 `DPFLTR_IHVDRIVER_ID`），在 KD 里打开过滤即可看到：
  ```text
  ed nt!Kd_IHVNETWORK_Mask 0xF
  ed nt!Kd_IHVDRIVER_Mask 0xF
  ```
