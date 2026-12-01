# 待查问题清单（QUESTIONS）

> 按优先级排序。每条都给了「背景 / 已有证据 / 要回答什么 / 期望输出格式」。
> 证据路径相对仓库根目录。反汇编片段在 `03-app/disasm/`。

---

## Q1（最高优先）内核里那个 "374" 到底是什么？

**背景**
App 生成 AArch64 stub 时，把 `374`（0x176）当作 `stur` 的 store 位移用了：
`stur wzr, [x12, #374]`。asmjit 的 imm9 范围是 −256..255，直接报 `InvalidDisplacement`（err=48），
整个 stub 生成失败，安装流程返回 `ERR_MODULE_ASM`。

**已有证据**
- 生成器入参：`0x183848(x0=struct, w1=0x7E0, w2=0x176, w3=0x6)` —— 见 `03-app/disasm/stub-generator-183848.txt`
- 374 的来源：`0x16D1C8` 调 `0x161524`（我们通道的"读内核内存"原语）读 `ptr+0x34` 处的 **2 字节 signed short**，
  结果缓存到 `.bss`；见 `03-app/disasm/offset-getter-16d1c8.txt`、`kread-callsite-161524.txt`
- `0x16D930`（取 `ptr` 的函数）→ tail-call `0x16CCC8`
- 调用点与实参：`0x1805C4..0x1805D4`（`03-app/disasm/stub-generator-183848.txt` 末尾附近）
- 我们的 append package（`02-kernel-patch/append-package.md`）里 +0x34 字段当前是 `0x0888`（seccomp offset），
  **与 374 不符**，说明 `ptr` 不是 package base，而是另一个内核对象

**要回答什么**
1. `ptr` 是哪个内核符号/结构？（给出反推路径：从 `0x16CCC8` 到符号名）
2. `ptr+0x34` 处的 2 字节字段，在 Linux 4.14 aarch64 上是什么？（如 `task_struct.x` / `cred.y` / `thread_info.z`）
3. 为什么该字段值是 **374**？正常值应当是多少？如果它是"结构体字段偏移"，374 对应哪个字段？
4. App 期望这个值满足什么范围（≤255？4 对齐？）——官方设备上它显然满足，说明什么前提条件我们没满足？

**期望输出**
```
ptr 来源：0x16CCC8 → ...  → 符号 X（依据：...）
字段：X + 0x34 = <字段名>，语义 <...>
374 的解释：<...>
我们环境的差异：<...>  → 建议改 <内核侧什么/包字段什么> 使该值变成 <N>
置信度：xx%
```

---

## Q2 A 别名反推的正确公式是什么？（`memstart_addr` 怎么取）

**背景**
App 写内核内存时会把 VA 换成"线性别名"。我们的 handler 需要反向把它翻译回真实 VA，
否则 App 的非镜像写会被写到错误地址（实测：翻译错了 → App 的 `get_root: FAILED`；
不翻译只丢弃 → App 之后执行到空洞代码 → 内核 panic 重启）。

**已有证据**
- 我们的 handler 现用两个内核变量做反推：`kimage_voffset` @0x1973D18、`memstart_addr` @0x1973D08
  （见 `01-device/kernel-symbols.md`）
- **实测异常**：`0x1973D08` 读出来是 `0xffffffdd00000000`，明显不可能是 `memstart_addr`
- 现象矩阵（`06-hypotheses/blockers.md`）：
  | 镜像 | 翻译方式 | get_root | 安装 |
  |---|---|---|---|
  | S6/S7 | 不翻译（丢弃野写） | OK | **重启** |
  | S8 | `va=(off+memstart)+kvo` | **FAILED** | 不重启，到 ASM |
  | S11 | `va=off+kvo` | 通道卡死 | — |

**要回答什么**
1. App 造别名的确切指令序列（在 `libpermissionmanager.so` 里找：通常是
   `sub x, va, kvo` / `orr x, x, PAGE_OFFSET` / 或再 `sub …memstart…`），给出地址与指令原文。
2. 由此得出**逆运算**的精确式子（是否需要 `memstart_addr`？若需要，从哪个符号/偏移取？为什么我们读到的不对？）
3. 若 `memstart_addr` 不可靠，是否可用一次"写已知 VA → 读别名"的实测反解出它？给出可执行步骤与算式。

**期望输出**
```
App 侧构造：0xADDR 处 <指令序列>
逆运算：va = f(alias) = ...
需要的内核变量：<名字> @ <偏移>（获取/校验方法）
实测反解步骤：1) ... 2) ... 3) ...
置信度：xx%
```

---

## Q3 B 我们是否需要补"官方内核补丁"的某个字段？

**背景**
App 通过 `H = kbase + 0x49EBD4` 处的 append package 读取内核信息（data_off、kallsyms、do_execve、
avc_denied、n、filldir64、seccomp、slow_avc…）。这个布局是**我们按 App 的读取行为反推出来的**，
可能缺字段或语义错位。

**已有证据**
- `02-kernel-patch/append-package.md`：逐字段表（含每个字段的读取者地址）
- App 侧还有一批"读 package 附近"的读取者，例如 `0x16D0B4`（读 +0x2A/+0x30）、`0x16D15C`、`0x16D1C8`（读 +0x34）

**要回答什么**
1. package 的**完整**字段表（按 App 的所有读取者反推，含偏移/宽度/语义/是否必需）
2. 哪些字段我们**填错了或没填**？（重点：+0x08 路径缓冲必须为空已被证实；还有哪些？）
3. 是否存在"官方内核补丁才有的结构"（例如某个函数指针表、hook 框架描述符），App 在安装时会去读？

**期望输出**
表格：`偏移 | 宽度 | 语义 | 读取者地址 | 我们当前值 | 应该是什么`

---

## Q4 若走 `0x1821B4` 那条路（before-hook 安装器），它期望的 buffer 结构是什么？

**背景**
另外还有一条"before-hook 安装器"路径 `0x1821B4`，它会在 buffer 里搜两条 **64 字节标记**
（`.rodata` 0x3CB670 / 0x3CB6B0），搜不到就返回 `-19982`。
当前流程**没有走到**它（我们已动态确认），但若将来走通安装主流程，可能会撞上。

**已有证据**
- 相关代码未单独导出；可提供全量反汇编（`/tmp/dis423.txt` 等价文件）
- 已知：入口唯一来自 `0x181D74: b 0x1821B4`；判定 `w2==0 / w2&3 / x1==NULL / w2<0x40`

**要回答什么**
1. 这两条 64 字节标记的**语义**（header/footer sentinel？）与**由谁写入 buffer**（哪个函数 append 的）
2. buffer 的完整期望布局（长度、对齐、标记位置、指令区起始）
3. 若 buffer 缺失标记，最可能的生成侧原因是什么

**期望输出**：结构图 + 生成函数地址 + 触发条件

---

## Q5 App 4.6.7 / 4.7.1 是否修了 Q1 的 asmjit 问题？

**背景**
4.2.3 的 asmjit 编码 bug 让我们卡死；更新的版本可能已修（改用了 `add`+`str` 或收窄了偏移）。
我们手上的 4.6.7 在"确认密钥"瞬间重启，4.7.1 没有 APK。

**要回答什么**
1. 若拿到 4.6.7/4.7.1 的 `libpermissionmanager.so`：对比 `0x183848` / `0x183AA4` 附近的 emit 序列，
   是否已改成可编码大偏移的形式？给出两版差异（指令级）
2. 4.6.7 的"确认密钥即重启"最可能是什么行为（它有个"刷 Boot"模式）？是否有开关可以避开

**期望输出**：版本对比表 + 差异指令 + 结论（是否值得升级）

---

## Q6 有没有可能完全不依赖 App 的安装流程，直接满足判据？

**背景**
判据是：点「安装SKRoot环境」→ 不重启 + 出现 `Test Channel: OK`。
"Test Channel" 是 App 自己发起的**通道自检**（读 getresuid/getresgid 的 suid/sgid，
发一次 `0x30` 请求，再读一次；不变即 `ERR_MODULE_NO_BOOT`）。

**要回答什么**
1. `Test Channel: OK` 的**精确判定条件**（App 里哪段代码打印这句话，前置状态是什么）
2. 这个判定是否要求"环境已安装"（例如必须存在 `/data/OUkrookGCIkbim3P*` 目录/文件）？
   如果是，最小可满足的文件集合是什么（可以从 App 的读取者反推）
3. 是否存在"只做最小安装"就能让自检通过的路径（不生成 asmjit stub）

**期望输出**：判定代码地址 + 前置条件清单 + 最小可行方案

---

## 附：如何取更多证据

- 全量反汇编（14 MB `.so` → 约 21 万行）：
  ```
  llvm-objdump -d --no-show-raw-insn libpermissionmanager.so > dis423.txt
  ```
- 动态（frida）：仓库 `05-repro/` 有现成脚本；关键技巧：**钩子要在父进程装、fork 后继承、子进程用
  `new File(path,'a').write()` 落盘**（子进程寿命仅 30~50 ms，`send()` 不可用、`attach()` 必然失败）。
