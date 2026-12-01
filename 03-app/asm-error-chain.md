# `ERR_MODULE_ASM` 的完整因果链（已闭环）

## 结论一句话

App 在 fork 子进程里用 asmjit 生成 AArch64 stub 时，发出
**`stur wzr, [x12, #374]`**，`STUR` 的 imm9 只有 −256..255，**374 越界**且不是 4 的倍数，
asmjit 报 `err=48 InvalidDisplacement` → 产物被判空丢弃 → `-19996` 经 pipe 回传父进程 → 界面报错。

## 逐步链路

```
0x183AA4  bl 0x184454                 ; emit(stur wzr, [x12, #374])
   └─ asmjit reportError(emitter, 48, "InvalidDisplacement: stur wzr, [x12, 374]", ...)
0x183D10  三级判空链第 3 项命中：byte([[holder+0x40]+8]) != 0
   └─ 0x183D24: stp xzr, xzr, [x8]    ; 把 {begin,end} 写成 {0,0}
0x15CB0C  w1 = end − begin = 0
0x163908  w1 == 0 → x22 = -0x4e1c (-19996) → 返回
0x171BDC  str x19, [sp,#8]            ; x19 = -19996
0x172C0C  write(fd, &err, 8)          ; 写进管道
0x172BB0  _exit(0)                    ; 子进程退出，**不返回**
父进程    0x1719CC → 0x171914 read(fd, &slot, 8) = 0xFFFFFFFFFFFFB1E4
0x171B7C  ldr x19, [sp,#8] → ret      ; 编排器把 -19996 原样返回给 JNI
```

## 关键证据

| 证据 | 内容 |
|---|---|
| 动态（frida hook `reportError`） | `err=48 msg="InvalidDisplacement: stur wzr, [x12, 374]"`，`emitter=0x72d9b20c40` |
| emit 入参 | `0x184454(x0=emitter, w1=0x146 /* stur wzr 签名 */, x2=module+0x709e4, x3=栈上操作数)` |
| 生成器入参 | `0x183848(x0=struct, w1=0x7E0, w2=0x176=374, w3=0x6)` |
| 代码其实生成了 | 同一 holder 另一条链：`begin=0x727b1f0600, size=0x128`（296 B） |
| 判空点 | `0x183D10`：`[h+0x40]!=NULL` 且 `byte([[h+0x40]+8])==1` → 走 `0x183D24` |
| 子进程 | `getpid=15510 getppid=14949`，寿命约 50 ms，`_exit(0)` |
| 374 来源 | `0x16D1C8` → `0x161524` 读 `ptr+0x34` 处 2 字节 signed short |

## 为什么之前一直抓不到

- 一开始在**父进程**用 `onLeave` 监视 49 个 `bl` 目标的返回值 → 全都没有 −19996（**必然**，因为错误从管道来）；
- 后来在父进程 hook `0x1821B4`（before-hook 安装器）→ **本次流程根本没调用它**；
- 最终在父进程装钩子、fork 后继承到子进程，用文件落盘才拿到 `reportError`。

## 相关文件

- `03-app/disasm/stub-generator-183848.txt`
- `03-app/disasm/code-sect-extract-183d10.txt`
- `03-app/disasm/emit-callsite-183a80.txt`
- `03-app/disasm/asm-apply-163908.txt`
- `04-reports/dyn_19996.md`（动态全过程）
- `04-reports/analysis_19996.md`（静态全过程）

## 未解（见 QUESTIONS.md）

- **374 到底是什么**（哪个内核结构字段）——Q1
- 生成器为什么要用它当 `stur` 位移、官方环境下它是多少 —— Q1
