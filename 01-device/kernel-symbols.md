# 内核符号偏移（相对 kernel image base）

> 规则：App/工具打印的 `SKROOT_SYM_DUMP` 偏移 **比真实值低 0x5B4**，真实值 = dump + 0x5B4。
> 下表的"真实偏移"已用反汇编核对过。

| 符号 | dump 值 | **真实偏移** | 核对方式 |
|---|---|---|---|
| `module_alloc` | 0x15D30 | **0x163E4** | 函数首指令 |
| `do_execveat_common` | 0x2116C8 | **0x211C7C** | 被 patch 的首 4 字节位置 0x211708 与之关系一致 |
| `filldir64` | 0x220BF0 | **0x2211A4** | — |
| `free_initmem` | 0x23C18 | **0x241CC** | 已改为 `ret` |
| `mark_rodata_ro` | 0x24DE8 | **0x2539C** | 已改为 `ret` |
| `kallsyms_lookup_name` | 0x1018A0 | **0x101E54** | — |
| `avc_denied` | — | **0x3E4868** | 由 App 使用（package +0x2A） |
| `slow_avc_audit` | — | **0x3E3068** | package +0x36 |

## 数据符号（关键，且有异常）

| 符号 | 偏移 | 说明 |
|---|---|---|
| `kimage_voffset` | **0x1973D18** | 值 = `kbase − 0x80080000`（已核对一致，**可信**） |
| `memstart_addr` | **0x1973D08** | 实测读出 `0xffffffdd00000000` —— **明显不合理，疑似偏移错或该位置不是此变量**（Q2 的焦点） |
| `selinux_enforcing` | 0x23A7000 | 在 `.bss`，超出文件长度；`__ro_after_init`，写会 fault |
| `sel_write_enforce` | **0x3F0BC0** | 原字节 `ff0301d1 f65701a9`；已改为 `00008052 c0035fd6`（`mov w0,#0; ret`） |

## 其它被 patch 的位置

| 位置（文件偏移） | 原内容 | 改为 | 目的 |
|---|---|---|---|
| `0x211708` | `do_execveat_common` 首 4 字节 | `B <cave>` | 跳进 handler |
| `0x204` … `0x4FF` | 空区（764 字节） | handler | 通道实现 |
| `0x241CC` | `free_initmem` | `ret` | 保住 `.init.text` |
| `0x2539C` | `mark_rodata_ro` | `ret` | 避免 rodata 变只读 |
| `0x3F0BC0` | `sel_write_enforce` | `mov w0,#0; ret` | 允许 setenforce |
| `0x49EBD4` | — | append package | 见 `02-kernel-patch/append-package.md` |
