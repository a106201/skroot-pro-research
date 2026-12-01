# 设备与系统事实（实测）

| 项 | 值 |
|---|---|
| 机型 / 系统 | 魅族 Note9（M1923）/ Flyme 8.21.8.30 / Android 10 |
| 内核 | `4.14.81-perf+`（`flyme@Mz-Builder-L29`，clang 6.0.9），`#1 SMP PREEMPT` |
| 架构 | aarch64，4 KB 页，`VA_BITS=39` |
| `PAGE_OFFSET` | `0xFFFFFFC000000000` |
| KASLR | 开启，**每次启动 kbase 变化**（运行时从 `0x32 addr=0` 读取） |
| 安全 | `STRICT_KERNEL_RWX=y`；`paciasp/autiasp/bti` 计数 0；`panic_on_oops=1` |
| SELinux | 出厂 Enforcing，Flyme init 强拉；**已被我们的补丁固定为 Permissive** |
| Bootloader | 已解锁 |
| 分区 | `boot` / `boot_bak` / `misc` |
| 内核镜像大小（解压后） | `0x2064ACC` 字节 |

## App

| 项 | 值 |
|---|---|
| 包名 | `com.linux.permissionmanager` |
| 进程名（ps/logcat 中） | `SKRoot(Pro)`；fork 出的子进程 comm 为 `permissionmanager`（截断显示 `rmissionmanager`） |
| 版本 | 4.2.3 可用；4.2.0 备份；**4.6.7 确认密钥即重启，不可用** |
| key | `OUkrookGCIkbim3PzzTdlCytSNu5le9VMFekA9IcUKlMmGGn`（48 字符） |
| key 存放 | `/data/data/com.linux.permissionmanager/shared_prefs/AppSettings.xml` → `rootKey` |
| 安装限制 | `adb install` 报 `INSTALL_FAILED_USER_RESTRICTED`；须用 root `pm install -r -g` |
| 启动限制 | Flyme `Interception` 会拦截 `am start`；`monkey -c LAUNCHER` 成功率更高，被拦时重启手机可清状态 |

## 目标 `.so`

| 项 | 值 |
|---|---|
| 路径 | `lib/arm64-v8a/libpermissionmanager.so` |
| 大小 | 3,973,152 字节 |
| 特点 | 已 strip，但**内部自带完整符号表**（asmjit 静态链入）；第一段 vaddr == 文件偏移，故"文件偏移 = 相对基址偏移" |
| 反汇编 | `llvm-objdump -d --no-show-raw-insn libpermissionmanager.so`（约 21 万行） |
