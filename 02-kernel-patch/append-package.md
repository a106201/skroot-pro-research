# append package 布局（App 读取，我们填充）

位置：`H = kbase + 0x49EBD4`（同一份内容也写在文件偏移 0x49EBD4）。

App 用 `H − data_off` 反推 kbase，因此 **`data_off` 必须等于 0x49EBD4**。

| 偏移 | 宽度 | 当前值 | 语义 | 备注 |
|---|---|---|---|---|
| +0x00 | u32 | **0x49EBD4** | `data_off`；App 用 `H − data_off` 得 kbase | 必须与 H 一致 |
| +0x04 | u32 | 0x1018A0 | `kallsyms_lookup_name` 偏移 | 已核对 |
| +0x08 | 28 B | **全 0** | 路径缓冲（App 的 fake proc 路径等） | **填值会导致 `get_root: FAILED`（实测 S9）** |
| +0x24 | u32 | 0x2116C8 | `do_execve` 偏移 | |
| +0x28 | u16 ×2 | 0 / 0 | fname reg / is_single | |
| +0x2A | u32 | 0x3E4868 | `avc_denied` 偏移 | |
| +0x2E | u16 | 0x0052 (82) | n | avc 表项数 |
| +0x30 | u32 | 0x220BF0 | `filldir64` 偏移 | |
| +0x34 | u16 | 0x0888 | `seccomp` 偏移 | ⚠ App 另有一处读 `ptr+0x34` 得到 **374**，与此不符 → 说明那处 `ptr` 不是 package base |
| +0x36 | u32 | 0x3E3068 | `slow_avc_audit` 偏移 | |

## 已知的 App 侧读取者

| 读取者地址（.so 偏移） | 读哪里 | 说明 |
|---|---|---|
| `0x16D0B4` | `ptr+0x2A`（6 字节）、`+0x30` | 见全量反汇编 |
| `0x16D15C` | `ptr+0x30` | |
| `0x16D1C8` | `ptr+0x34`（2 字节 signed short） | **读到 374 的那一处**，见 `03-app/disasm/offset-getter-16d1c8.txt` |
| `0x16D930` → `0x16CCC8` | 取 `ptr` 本身 | 反推 `ptr` 是本题关键（Q1） |

## 待查

1. 上表是否**完整**？App 还有没有读其它偏移的地方？
2. `ptr` 到底是不是 package base？如果不是，那 `0x16CCC8` 返回的是什么？
3. 374 是不是"某个内核结构字段偏移"，而不是 package 字段？

→ 见仓库根目录 `QUESTIONS.md` 的 Q1、Q3。
