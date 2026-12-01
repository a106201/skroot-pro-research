# SKRoot Pro 通道环境移植交接文档（完整版）

> 设备：魅族 Note9（M1923）· Flyme 8.21.8.30 · Android 10 · Linux 4.14.81 aarch64
> App：SKRoot Pro 4.2.3（`com.linux.permissionmanager`）
> 最后更新：2026-12-01 13:25
> 本文是**唯一完整版**交接；`HANDOVER.md`（追加式流水）与 `HANDOVER.neutral.md`（脱敏版）为历史材料。
> **一句话现状**：Root 通道 ✅、SELinux Permissive ✅、App 安装流程已推进到 App 自身 asmjit 报
> `InvalidDisplacement: stur wzr,[x12,#374]`（`ERR_MODULE_ASM`）❌；同时存在一个**我们这边的**坑：
> 线性别名反推所需 `memstart_addr` 取值不可信，导致"翻译则 get_root 失败、不翻译则安装重启"的二选一。

---

## 0. 目标与验收判据

| # | 目标 | 判据 | 现状 |
|---|---|---|---|
| 1 | Root 通道 | App 点「1.测试ROOT权限」→ `get_root: OK`、ruid=0 | 在 S6/S7 镜像上**已达成**；在 S8 上 FAILED（见 §7） |
| 2 | 环境安装 | 点「安装SKRoot环境」→ 不重启 + `Test Channel: OK` | ❌ 卡在 `ERR_MODULE_ASM`（App 侧 asmjit 编码失败） |
| 3 | 重启稳定 | 重启后仍能 root | ✅ S8 连续运行 9 小时+ 无异常 |

---

## 1. 设备与系统事实（实测）

| 项 | 值 |
|---|---|
| 机型 / 系统 | 魅族 Note9（M1923）/ Flyme 8.21.8.30 / Android 10 |
| 内核 | `4.14.81-perf+`（`flyme@Mz-Builder-L29`，clang 6.0.9），`#1 SMP PREEMPT` |
| 架构 | aarch64，4 KB 页，`VA_BITS=39`，`PAGE_OFFSET=0xFFFFFFC000000000` |
| KASLR | 开启，**每次启动 kbase 都变**（必须每 boot 重读） |
| 安全 | `STRICT_KERNEL_RWX=y`；`paciasp/autiasp/bti` 计数 0；`panic_on_oops=1` |
| SELinux | 出厂 Enforcing 且 Flyme init 强拉 Enforcing；**已用内核补丁 + cmdline 固定为 Permissive** |
| Bootloader | 已解锁 |
| 分区 | `boot` / `boot_bak` / `misc` |
| App 版本 | 4.2.3 可用；4.2.0 备份；**4.6.7 在"确认密钥"瞬间重启，不可用** |
| App key | `OUkrookGCIkbim3PzzTdlCytSNu5le9VMFekA9IcUKlMmGGn`（48 字符） |
| key 存储 | `/data/data/com.linux.permissionmanager/shared_prefs/AppSettings.xml` → `rootKey` |

工具路径：

```
adb     E:\pojia\meizu-note9-bl\tools\platform-tools\adb.exe
fastboot E:\pojia\meizu-note9-bl\tools\platform-tools\fastboot.exe
设备串号 923Q7DVA2273Z
WSL     AlpineBuild（clang 17 / lld / llvm-objdump / python3）
```

---

## 2. 内核补丁架构（我们做了什么）

```
do_execveat_common（文件偏移 0x211708）
    │ 首 4 字节改成 B
    ▼
cave @ 文件偏移 0x204 … 0x4FF（可用 764 字节，handler 现占 744~764）
    ├─ 48 字节 key 比对（不匹配 → 原路 trampoline 返回）
    ├─ mask 解码：b==0 → 0xFF,mask=1；b==1 → 0xFF,mask=2；else b-1,mask=1
    ├─ req[i] = req'[i] + mask[i]
    └─ 分发：
         0x30 alloc    → module_alloc(size)
         0x31 write 1B → 写内核内存（镜像段走线性别名）
         0x32 read  1B → 读内核内存（addr==0 时返回 KASLR slide）
         0x33 exec     → dc cvau / ic ivau 刷 cache 后执行
         0x34 set cred → 改 cred 的 uid/gid 系列
    结果回传：cred->suid(低 32) + sgid(高 32)
```

其它内核改动：

| 改动 | 位置（文件偏移） | 目的 |
|---|---|---|
| `free_initmem` → `ret` | 0x23C18 | 保住 `.init.text` 不被释放，hook 区可用 |
| `mark_rodata_ro` → `ret` | 0x24DE8 | 避免 rodata 只读导致后续写入失败 |
| `sel_write_enforce` → `mov w0,#0; ret` | **0x3F0BC0** | 让 `setenforce 0` 生效（实际开机靠 cmdline） |
| cmdline | boot header +64 | 追加 `androidboot.selinux=permissive enforcing=0` |

### 2.1 符号偏移规则（重要，踩过坑）

`SKROOT_SYM_DUMP` 打印的偏移 **比真实值低 0x5B4**，真实值 = dump + 0x5B4。已核对：

| 符号 | dump | 真实 |
|---|---|---|
| module_alloc | 0x15D30 | 0x163E4 |
| do_execve | 0x2116C8 | 0x211C7C |
| filldir64 | 0x220BF0 | 0x2211A4 |
| free_initmem | 0x23C18 | 0x241CC |
| mark_rodata_ro | 0x24DE8 | 0x2539C |
| kallsyms_lookup_name | 0x1018A0 | 0x101E54 |

其它关键符号：`kimage_voffset` = **0x1973D18**、`memstart_addr` = **0x1973D08**（值不可信，见 §7）。

### 2.2 append package（App 用来定位内核与取参数）

位置 `H = kbase + 0x49EBD4`（同时写在文件偏移 0x49EBD4）。

| 偏移 | 内容 |
|---|---|
| +0x00 | `data_off` = 0x49EBD4（App 用 `H - data_off` 反推 kbase） |
| +0x04 | `kallsyms_lookup_name` = 0x1018A0 |
| +0x08 | 28 字节路径缓冲。**必须保持全 0**（填值会让 App 行为异常，实测 `get_root: FAILED`） |
| +0x24 | `do_execve` = 0x2116C8 |
| +0x28 | fname reg = 0 / is_single = 0 |
| +0x2A | `avc_denied` = **0x3E4868** |
| +0x2E | n = **82（0x52）** |
| +0x30 | `filldir64` = 0x220BF0 |
| +0x34 | `seccomp` = 0x888 |
| +0x36 | `slow_avc` = 0x3E3068 |

### 2.3 idle 区标记协议（App 找 hook 空间的唯一入口）

`.init.text` 里放三条记录，每条 = 文本 + `\0` + u64 LE 运行时 VA：

```
idle_mem_start.576b1fdc5cf2a37f8b0ceb0aaae2994b
idle_mem_next.aebac350a93a132dbe921caac01888a5
idle_mem_end.12d478816ccc2405ea6a0e394ab2e7cf
```

- App 从 **start 记录的值**开始分配 hook，不用 `next`；
- 记录必须每 boot 重种（VA 依赖 kbase）；
- 本项目采用的布局：记录放 `init+0x1000 / +0x1040 / +0x1080`，`start = next = init`，`end = init+0x8567C`；
- 原因：若 start 落在 0x100 附近，App 首批 hook 写入会直接覆盖记录本身。

---

## 3. 镜像清单（`work/`）

| 镜像 | 内容 | 结论 |
|---|---|---|
| `boot_pro_K/M/N/Q` | 早期通道版本 | 历史 |
| **`boot_pro_S.img`** | v19 通道（无 guard），最稳基线 | `get_root: OK` |
| `boot_pro_S6.img` | v19 + `sel_write_enforce` + cmdline | **Permissive**；`get_root: OK`；安装会**重启** |
| `boot_pro_S7.img` | v19 + 丢弃超 RAM 线性写 | Permissive；`get_root: OK`；安装仍**重启**（App 跳到被丢弃的代码） |
| **`boot_pro_S8.img`** | v26：写路径按 `memstart` 反推翻译 | Permissive；安装**不重启**、推进到 `ERR_MODULE_ASM`；但 **`get_root: FAILED`** |
| `boot_pro_S9.img` | v26 + 错填 package `+0x08` | ❌ `get_root: FAILED`，勿用 |
| `boot_pro_S10.img` | v27：读写共用翻译子程序 | ❌ 间歇重启/掉线 |
| `boot_pro_S11.img` | v28：只按 `kimage_voffset` 反推 | ❌ 刷上后通道卡死（`read 0` 不返回） |

**当前在机：`boot_pro_S8.img`**（Permissive、通道正常、get_root FAILED）

刷机命令：

```powershell
$adb='E:\pojia\meizu-note9-bl\tools\platform-tools\adb.exe'
$fb ='E:\pojia\meizu-note9-bl\tools\platform-tools\fastboot.exe'
& $adb reboot bootloader
& $fb flash boot     E:\pojia\meizu-note9-bl\pro-channel-patcher\work\boot_pro_S8.img
& $fb flash boot_bak E:\pojia\meizu-note9-bl\pro-channel-patcher\work\boot_pro_S8.img
& $fb reboot
```

---

## 4. 工具与脚本

| 文件 | 用途 |
|---|---|
| `work/skprobe.c` / `work/skprobe3` | 设备侧探针。模式：`lite / alloc / read / write / exec / poke / dump / w / C / A / V / S` |
| `work/cycle3.ps1` | 按 kbase 种三条 idle 记录（记录放 init+0x1000，start=init） |
| `work/plant3.sh` | cycle3 生成的落盘脚本（逐字节写，`adb push` 后必须 `chmod 755`，且**必须 LF 换行**） |
| `work/make_s*.py` | 把 `kernel_vNN` 打成 boot 镜像（gzip 内核 + dtb + cmdline） |
| `patch_do_execve.cpp` | handler 生成器（asmjit 风格 DSL） |
| `patch_kernel_root` | 打内核补丁 + 写 append package |
| `work/frida16env/` | frida 16.7.19 的 python 环境 |
| `work/frida-server-16.7.19-android-arm64` | 设备侧 frida server（推为 `/data/local/tmp/fs16`） |
| `work/hook*.js` / `hook*.py` | frida 脚本：hook JNI / 编排器 / asmjit reportError / fork 子进程落盘 |
| `work/analysis_19996.md` | 静态定位报告（-19996 产生者） |
| `work/dyn_19996.md` / `.log` | 动态追踪报告（含 asmjit 错误文本、子进程证据） |

设备侧准备：

```powershell
# root
adb shell "/data/local/tmp/skprobe3 lite /system/bin/id"
# 读 kbase
adb shell "/data/local/tmp/skprobe3 read 0"
# 种标记
powershell -File work\cycle3.ps1 -BaseHex 0xffffff........
# frida
adb shell "/data/local/tmp/skprobe3 lite /system/bin/sh -c 'setsid /data/local/tmp/fs16 -l 127.0.0.1:27100 >/data/local/tmp/fs2.log 2>&1 &'"
adb forward tcp:27100 tcp:27100
```

---

## 5. App 侧流程（反汇编 + 动态双重确认）

### 5.1 安装调用链

```
+0xBEF24  JNI installSkrootEnv
  └─ +0xBEF78  bl 0x171B24            ← 安装总编排器（返回值 = 安装结果）
       ├─ 0x171B48 bl 0x171684        ← pipe2×2 + fork
       │     ├─ 父：0x171B4C 分叉 → 0x171B58 → 0x1719CC → 0x171914 read(pipe, 8B)
       │     └─ 子：0x171B98 起干活（安装真正发生在**子进程**里）
       └─ 子进程路径：
            0x171B98 → 0x172BA8 → 0x180584 → 0x183848（asmjit 生成 stub）
                     → 0x183AC8 → 0x15CB0C → 0x163908（asm_module_apply）
```

### 5.2 `ERR_MODULE_ASM` 的完整因果链（已闭环）

```
0x183AA4  bl 0x184454        ; emit(stur wzr, [x12, #374])
   → asmjit reportError err=48  "InvalidDisplacement: stur wzr, [x12, 374]"
   → 记错误标志 byte([[holder+0x40]+8]) = 1
0x183D10  判空链第 3 项命中 → 跳 0x183D24，把 {begin,end} 写成 {0,0}
0x15CB0C  w1 = end - begin = 0
0x163908  w1 == 0 → mov x22,#-0x4e1c（= -19996）→ 返回
0x171BDC  str x19,[sp,#8] → 0x172C0C write(fd, 8B) → 0x172BB0 _exit(0)
父进程     0x1719CC 读回 8 字节 = 0xFFFFFFFFFFFFB1E4 = -19996
```

关键点：

- `-19996` 产生者 = **0x163908**，判据：`len == 0` 或 `len & 3 != 0`（`len < 0x40` 或 `ptr == NULL` 是 -19995）；
- **不是**通过返回值回父进程，而是子进程 `write` 进管道后 `_exit(0)`；
- 代码其实生成了 296 字节（`begin=0x727b1f0600, size=0x128`），但被 asmjit 的错误标志判为不可用；
- 触发它的偏移 **374 来自内核内存**：`0x16D1C8` 用 `0x161524` 在我们通道上读 `ptr+0x34` 的 2 字节（signed short）；
- 生成器入参：`0x183848(x0=struct, w1=0x7E0, w2=0x176=374, w3=0x6)`。

### 5.3 已知的 App 侧错误码（枚举 20000 基址）

| 名称 | 码值 | 含义/产地 |
|---|---|---|
| `ERR_MODULE_NO_BOOT` | **-19998 (-0x4E1E)** | 通道自检失败（suid/sgid 未变） |
| `ERR_MODULE_ASM` | **-19996 (-0x4E1C)** | `asm_module_apply`：blob 空/非 4 对齐 |
| （参数错） | -19995 (-0x4E1B) | `ptr == NULL` 或 `len < 0x40` |

错误串表在 `.rodata`，`ERR_MODULE_ASM` 在 0x63FA8；错误码→字符串的 switch 在 0xC4420（表 0x68072，基址 0xC4448）。

---

## 6. 本会话新增的关键结论

1. **通道完全可用**：App 在安装时会发 5000+ 次 0x31、上百次 0x32/0x33/0x34，并真的把 hook 写进 `.init.text`。
2. **fork 子进程承担安装**：子进程 comm 仍是 `permissionmanager`，寿命 30~50 ms，`attach` 必然失败；
   父进程装的 Interceptor 钩子**会被 fork 继承**，所以要在父进程里布钩子，并用
   `new File('/data/local/tmp/xxx','a').write(...)` 同步落盘（`send()` 在子进程不可用）。
3. **App 的 asmjit 是静态链进 `libpermissionmanager.so` 的**，且 `.so` 自带完整符号表：
   `reportError = 0x190474`、`setErrorHandler = 0x190438/0x18E614`、`ErrorHandler::handleError(基类空实现) = 0x190C60`。
   排错时**直接 hook `reportError`** 即可拿到错误码与文本。
4. **4.6.7 不可用**：确认密钥瞬间重启（疑似其"刷 Boot"模式动了 boot 分区；回滚后 boot 分区仍是我们自己的镜像）。
5. `pm clear` 会清掉 App 的 key 配置；重装/清数据后必须重填 key，否则 `get_root: FAILED` + `NO_BOOT`。

---

## 7. 当前两个 Blocker

### 7.1（我们这边）线性别名反推的 `memstart_addr` 不可信

现象矩阵：

| 镜像 | get_root | 安装 |
|---|---|---|
| S6/S7（v19，丢弃野写） | OK | 会重启 |
| S8（v26，按 memstart 反推） | **FAILED** | 不重启，到 ASM |
| S11（v28，按 kvo 反推） | 通道卡死 | — |

原因分析：

- App 造别名的常见形式：`alias = (va - kimage_voffset) | PAGE_OFFSET`（或再减 `memstart_addr`）；
- handler 目前用 `0x1973D08` 当 `memstart_addr`，读出的值是 `0xffffffdd00000000`，**明显不合理**；
- 反推公式因此把 App 的**非镜像写**（module 页、vmalloc）重定向到错误地址 → App 的模块代码变成垃圾 → `get_root` 失败；
- 若改成"丢弃"（S7），App 之后执行到被丢弃的代码 → `panic_on_oops` 重启。

**解法（未实施）**：用一次已知写入反解真实 `memstart_addr`：

1. handler 先往已知 VA（如 idle 区首字节）写一个哨兵值；
2. 再从"别名地址"读回同一字节；
3. 两次结果联立即可解出 `memstart`（或在 handler 里直接对比 `kimage_voffset` 与实测别名偏移的差）。

### 7.2（App 侧）asmjit 无法编码 `stur wzr,[x12,#374]`

`STUR` 的 imm9 只有 −256..255，374 越界；374 又不是 4 的倍数，`STR`(scaled) 也编不出来 → asmjit 判非法。

三条路：

- **A（低改造成本）**：用我们的 0x32 读通道，对"读 `ptr+0x34`"这一请求返回**替身小值**（如 8），让 App 发出可编码的 `stur`；
  风险：这个值语义上是它要用的偏移，替身值可能让 hook 行为不对，但能过组装关。
- **B（彻底）**：patch App 的 `libpermissionmanager.so`，把 0x183AA4 处的 emit 改成 `add x12,#374` + `str wzr,[x12]`（或改用 `str w?, [x12, #imm12]` 的 scaled 形式）。
- **C**：改用其它 App 版本（4.2.0 可试；4.6.7 已证不可用）。

---

## 8. 复现步骤（从零到当前状态）

```powershell
# 0) 环境
$adb='E:\pojia\meizu-note9-bl\tools\platform-tools\adb.exe'
$fb ='E:\pojia\meizu-note9-bl\tools\platform-tools\fastboot.exe'

# 1) 刷 S8（Permissive + 通道 + 反推）
& $adb reboot bootloader; Start-Sleep 8
& $fb flash boot work\boot_pro_S8.img
& $fb flash boot_bak work\boot_pro_S8.img
& $fb reboot
for($i=0;$i -lt 50;$i++){ if((& $adb shell getprop sys.boot_completed) -match '1'){break}; Start-Sleep 3 }
& $adb shell "getenforce"        # 期望 Permissive

# 2) 推探针 + 种标记（每 boot 必须做一次）
& $adb push work\skprobe3 /data/local/tmp/skprobe3
& $adb shell "chmod 755 /data/local/tmp/skprobe3"
$b=(& $adb shell "/data/local/tmp/skprobe3 read 0").Trim() -replace '^read\s+',''
powershell -File work\cycle3.ps1 -BaseHex $b

# 3) 装 App（adb install 会被 Flyme 拦，用 root pm）
& $adb push skroot\SKRootPro_4.2.3_installed.apk /data/local/tmp/skroot423.apk
& $adb shell "/data/local/tmp/skprobe3 lite /system/bin/pm install -r -g /data/local/tmp/skroot423.apk"

# 4) 启动（monkey 比 am start 可靠）
& $adb shell "input keyevent KEYCODE_WAKEUP; input keyevent 82; input keyevent 4"
& $adb shell "monkey -p com.linux.permissionmanager -c android.intent.category.LAUNCHER 1"
#    出现 KEY 对话框 → 点「确定」(873,1345)；主界面「安装SKRoot环境」在 (231,859)
```

读取结果：`uiautomator dump` 后取长文本节点，找 `get_root:` / `install_skroot_environment:` 后面那串。

---

## 9. 坑位清单（都踩过）

1. **绝不要直接改 boot 镜像里的代码偏移**——内核是 gzip 流，改了会开机进 Qualcomm 900E 诊断口；
   必须解压 → 改 `kernel_pro_*` → 重新打包。
2. `SKROOT_SYM_DUMP` 的偏移要 **+0x5B4** 才是真值。
3. `kimage_voffset` 等变量**不能当 ldr 位移**（0x1973D18 超 imm12），必须 `mov + add`。
4. handler 空间只有 764 字节，任何新增逻辑都要先腾地方（现有：744~764）。
5. `adb install` → `INSTALL_FAILED_USER_RESTRICTED`：改用 root `pm install`。
6. `am start` 会挂；Flyme 有 `Interception` 拦截，`monkey -c LAUNCHER` 成功率更高；
   被拦截时**重启手机**可清除该状态。
7. `adb push` 会**丢掉可执行位**，脚本 push 后必须 `chmod 755`；PowerShell `Set-Content` 写的是 CRLF，
   shell 脚本必须转成 LF。
8. marker 记录必须**每 boot 重种**；start 若落在 0x100 附近会被 App 的 hook 写入覆盖。
9. `pm clear` 会清 key，之后必须重新填 key。
10. 装 4.6.7 会重启并可能动 boot 分区，装回 4.2.3 后要确认 `getenforce` 仍是 Permissive（= boot 还是我们的镜像）。
11. frida 子进程只活 30~50 ms：钩子必须在父进程装好并继承，落盘用 `new File(...).write()`，不要 `send()`。

---

## 10. 下一步（按顺序）

1. **解出真实 `memstart_addr`**（§7.1 的三步法），改 handler 的反推公式 → 出新镜像 `v29/S12`；
   验收：`get_root: OK` **且** 点安装不重启、能走到 ASM 之后的流程。
2. 若第 1 步做完仍停在 ASM：实施 §7.2 的 **方案 A**（对 `ptr+0x34` 那次读返回替身值）；
   仍不行则上 **方案 B**（patch App `.so` 的 0x183AA4 emit）。
3. 目标达成的判据：点「安装SKRoot环境」→ 不重启 + 界面出现 `Test Channel: OK`，重启后仍能 root。

---

## 11. 关键地址速查

| 地址（文件偏移 = 运行时偏移，相对 .so 基址） | 含义 |
|---|---|
| 0xBEF24 | JNI `installSkrootEnv` |
| 0xC4420 | 错误码 → 字符串 switch |
| 0x163908 | `asm_module_apply`（-19996 / -19995 产生者） |
| 0x171B24 | 安装总编排器（返回值即安装结果） |
| 0x171684 | `pipe2×2 + fork` |
| 0x1719CC / 0x171914 | 父进程读管道 |
| 0x171BDC / 0x172C0C / 0x172BB0 | 子进程写错误、`_exit` |
| 0x180584 | 调 stub 生成器 |
| 0x183848 | asmjit stub 生成器（入参 0x7E0 / 0x176 / 0x6） |
| 0x183AA4 → 0x184454 | 出错的那次 emit（`stur wzr,[x12,#374]`） |
| 0x183D10 / 0x183D24 | 取 code section / 判空分支 |
| 0x15CB0C | 计算 `w1 = end - begin` |
| 0x16D1C8 → 0x161524 | 读内核内存取 2 字节（= 374 的来源） |
| 0x190474 | asmjit `reportError`（排错首选 hook 点） |
| 内核 0x211708 | `do_execveat_common` 首 4 字节（B 跳 cave） |
| 内核 0x204…0x4FF | cave（handler） |
| 内核 0x49EBD4 | append package |
| 内核 0x3F0BC0 | `sel_write_enforce` |
| 内核 0x1973D18 / 0x1973D08 | `kimage_voffset` / `memstart_addr` |
