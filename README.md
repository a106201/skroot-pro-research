# SKRoot Pro 4.2.3 通道环境移植 —— 待查问题仓库

这个仓库不是代码项目，而是**一份带证据的"待查清单"**：
把移植 SKRoot Pro 通道环境时**卡住的所有未知量**连同**原始证据**打包在一起，
交给 GPT / Codex / 任何能读仓库的模型去查、去推断、去给出结论。

> 目标设备：魅族 Note9（M1923）· Flyme 8.21.8.30 · Android 10 · Linux 4.14.81 aarch64
> 目标 App：SKRoot Pro 4.2.3（`com.linux.permissionmanager`），无源码
> 已达成：内核通道、root、SELinux Permissive、写只读段、idle marker 协议
> 未达成：App 点「安装SKRoot环境」→ 需要出现 `Test Channel: OK`（现报 `ERR_MODULE_ASM`）

---

## 如果你是模型，从这里开始

1. 先读 **[QUESTIONS.md](QUESTIONS.md)** —— 这就是你要回答的东西，共 6 个问题，按优先级排序。
2. 每个问题后面都给了**证据文件路径**，证据全部是文本（反汇编片段、日志、结构表），可直接读。
3. 回答时请遵守每个问题里写的"期望输出格式"，不要泛泛而谈——需要**具体到地址/字段/指令/数值**。
4. 结论请标注置信度，并明确区分「证据支持」与「推测」。

---

## 目录

| 路径 | 内容 |
|---|---|
| `QUESTIONS.md` | **待查问题清单（核心）** |
| `01-device/` | 设备与内核事实、符号偏移表 |
| `02-kernel-patch/` | 我们已做的内核补丁：架构、append package 字段表、idle marker 协议 |
| `03-app/` | App 侧逆向结论 + **关键函数反汇编片段** |
| `03-app/disasm/` | 9 段反汇编（asm_module_apply、编排器、stub 生成器、取 code section、取偏移、kread 调用点等） |
| `04-reports/` | 此前的完整交接文档与两份定位报告（静态 / 动态） |
| `05-repro/` | 复现脚本（种标记、打包镜像、frida hook） |
| `06-hypotheses/` | 当前两个 blocker 的分析与候选修法 |

---

## 最短背景（读完这段就能开始答问题）

App 安装环境时，会在 **fork 出来的子进程**里用 asmjit 生成一段 AArch64 stub，然后写进内核
`.init.text`（我们提前用 marker 协议给它留的 idle 区）。这次生成失败了：

```
asmjit reportError  err=48 (InvalidDisplacement)
                    msg="InvalidDisplacement: stur wzr, [x12, 374]"
```

`STUR` 的立即数只有 imm9（−256..255），**374 越界**，且 374 不是 4 的倍数，
`STR`(scaled) 也编不出来 → asmjit 判非法 → 产物被丢弃 → 错误码 `-19996 (ERR_MODULE_ASM)`
经 pipe 回传父进程 → 界面显示 `install_skroot_environment: ERR_MODULE_ASM`。

生成器入参是 `(x0=struct, w1=0x7E0, w2=0x176=374, w3=0x6)`，其中 **374 是从内核内存读出来的**
（`0x16D1C8` → `0x161524` 读 `ptr+0x34` 的 2 字节 signed short）。

所以我们最想知道的两件事：
1. **374 到底是什么**（哪个内核结构的哪个字段、语义、正常值该是多少）；
2. **别名反推里 `memstart_addr` 该怎么取**（我们读到的值不合理，导致"翻译则 App 的 root 失败、不翻译则安装重启"）。

---

## 重要提醒（给模型）

- 所有地址都是**相对 `.so` 载入基址的偏移**（该 `.so` 的第一段 vaddr==file offset）；
  内核符号偏移同理（相对 kernel image base）。
- 这个 App **没有源码**，反汇编是唯一事实来源；请不要假设它"应该"怎么写，只按指令推。
- 我们的内核补丁是**自制**的（不是官方 SKRoot 内核补丁），所以"官方环境下怎样"只能从 App 代码反推。
- 仓库里没有二进制本体（`.so` 14 MB、APK 7 MB、boot.img 33 MB），如需可另行提供 sha256 与获取方式。
