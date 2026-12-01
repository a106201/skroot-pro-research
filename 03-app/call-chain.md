# App 侧安装调用链（反汇编 + 动态双重确认）

> 所有地址都是相对 `libpermissionmanager.so` 载入基址的偏移。

```
+0xBEF24  JNI installSkrootEnv                     ← 界面「安装SKRoot环境」最终落到这里
  ├─ +0xBEF78  bl 0x171B24                         ← 安装总编排器（返回值 = 安装结果码）
  │    ├─ 0x171B48 bl 0x171684                     ← pipe2×2 + fork
  │    │     ├─ 父（返回 0）：0x171B4C 分叉 → 0x171B58 bl 0x1719CC → 0x171914 read(pipe, 8B)
  │    │     └─ 子（返回 1）：0x171B98 起干活（**安装真正发生在子进程**）
  │    └─ 子进程路径：
  │         0x171B98 → 0x172BA8 → 0x180584 → 0x183848（asmjit 生成 stub）
  │                  → 0x183AC8 bl 0x15CB0C → 0x163908（asm_module_apply）
  └─ 0xBEF88: mov x22, x0                          ← x22 = 编排器返回值
    0xBF034 bl 0xBF2DC                            ← 把错误码格式化成字符串
    0xBF038 ...                                    ← 拼进界面输出
```

## 关键结论

1. **安装跑在 fork 子进程里**，子进程 comm 与父进程相同（`permissionmanager`），寿命 **30~50 ms**；
   父进程通过 **pipe** 读回 8 字节结果（`0x1719CC` → `0x171914`）。
2. 因此**在父进程用 onLeave 监视返回值是抓不到错误的**；必须在父进程装钩子，fork 后继承，
   并在子进程里用 `new File(path,'a').write()` 同步落盘（`send()` 在子进程不可用）。
3. 编排器 `0x171B24` 的返回直接来自那个 8 字节报文（`0x171B7C: ldr x19,[sp,#8]`）。

## 调用者与相关函数

| 地址 | 作用 |
|---|---|
| `0xBEF24` | JNI `installSkrootEnv` |
| `0xBF1F8` | JNI 内部第一步（字符串处理） |
| `0xBF2DC` | 错误码 → 字符串 |
| `0xC4420` | 错误码 → 字符串 switch（表 0x68072，基址 0xC4448） |
| `0x171B24` | 安装编排器（返回值 = 结果） |
| `0x171684` | `pipe2×2 + fork` |
| `0x1719CC` / `0x171914` | 父进程读报文 |
| `0x171BDC` / `0x172C0C` / `0x172BB0` | 子进程存错误 → 写管道 → `_exit(0)` |
| `0x180584` | 调 stub 生成器（入参来自 `0x15DFAC` / `0x15BE60` / `0x16D1C8`） |
| `0x183848` | asmjit stub 生成器 |
| `0x183D10` | 从 holder 取 code section（三级判空） |
| `0x15CB0C` | 计算 `w1 = end − begin` |
| `0x163908` | `asm_module_apply`（产生 -19996/-19995） |

## 反汇编片段

- `03-app/disasm/jni-installSkrootEnv.txt`（0xBEF24..0xBF080）
- `03-app/disasm/orchestrator-171b24.txt`（0x171B24..0x171C30）
- `03-app/disasm/pipe-fork-171684.txt`（0x171684..0x171770）
