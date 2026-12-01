# `-19996 (0xFFFFB1E4, ERR_MODULE_ASM)` 真正产生者 —— 纯静态定位报告

- 目标：`libpermissionmanager.so`（SKRoot Pro 4.2.3，arm64-v8a，strip，3973152 B）
- 入口链：`Java_..._installSkrootEnv @0xBEF24` → `0xBEF78: bl 0x171B24` → 返回值被 `0xBEF88: mov x22, x0` 直接拿走
- 工具：WSL `AlpineBuild` + `llvm-objdump`（`/tmp/dis423.txt`，247810 行）+ 自写 python 解析（`work/*.py`）
- 方法：以 `bl` 目标 + 无条件 `b`（尾调用）为节点重建函数图，再对 `-0x4e1c` 立即数做产生点收敛

---

## 0. 结论速览

| 项 | 结论 | 置信度 |
|---|---|---|
| 产生 `-19996` 的函数 | **`0x163908`**（`mov x22, #-0x4e1c` @ `0x163920`） | 高（90%） |
| 触发条件 | 传入的 asm blob **长度为 0**（`w1 == 0`）或 **长度非 4 字节对齐**（`w1 & 3 != 0`）；实际只可能是前者 | 高（85% 认为是 `len==0`） |
| 谁把 blob 交给它 | **`0x15CB0C`**（`sub w1, w9, w8` 算长度 → `b 0x163908`） | 高 |
| 谁给 `0x15CB0C` 供 blob | **`0x183848`** 的 `0x183A80` 块（asmjit JIT 生成 asm stub 后取 code section，`bl 0x15CB0C` @ `0x183AC8`） | 中高 |
| 错误怎么进 `[sp,#8]` | **不是 out 指针**：子进程在 `0x171BDC` 把 x19 存进自己的 slot，再经管道发给父进程；父进程在 `0x171B58` 用 `read()` 读回同一个 slot 后 `ret` | **高（关键更正）** |
| 另两个 `-0x4e1c` 产生点 | `0x164EC4`（函数 `0x164BF0` 内）、`0x1821D8`（函数 `0x1821B4` 内）——**都不在 `0x171B24` 的调用树里** | 高 |

> **对原假设的更正**：`[sp,#8]` 的写入者只有三处 —— `0x171B40`（清零）、`0x171B64`（立即数 `-0x4ddc`）、`0x171BDC`（`str x19,[sp,#8]`，x19 = 被调用函数**返回值**）；外加一处真正的 out 指针写：`0x171B58` 的 `read(fd, &slot, 8)`。
> 因此 `-19996` 既不是"某个被调用函数用 out 指针写进 [sp,#8]"，也不是"寄存器直接返回"，而是：**fork 出的子进程算出来 → 写进自己的 slot → 经 8 字节管道报文回传 → 父进程 read 进自己的 slot → 返回 JNI**。

---

## 1. `0x171B24` 的真实结构：fork 出 worker，父进程只当中转

`0x171B24` 前 0x90 字节的反汇编（原文）：

```
171b24: sub  sp, sp, #0x90
171b28: stp  x29, x30, [sp, #0x70]
171b2c: stp  x20, x19, [sp, #0x80]
171b30: add  x29, sp, #0x70
171b34: bl   0x16c87c                 ; 全局初始化
171b38: add  x0, sp, #0x10
171b3c: bl   0x16f684                 ; 通道对象构造（全字段 = -1）
171b40: str  xzr, [sp, #0x8]          ; <== slot 清零
171b44: add  x0, sp, #0x10
171b48: bl   0x171684                 ; <== pipe2×2 + fork：父返回 0，子返回 1
171b4c: tbnz w0, #0x0, 0x171b98       ; 子进程 -> 干活分支
171b50: add  x0, sp, #0x10             ; ---- 父进程分支 ----
171b54: add  x1, sp, #0x8
171b58: bl   0x1719cc                 ; <== read(fd[ch+8], &slot, 8)  真正的 out 指针写
171b5c: tbnz w0, #0x0, 0x171b68
171b60: mov  x8, #-0x4ddc             ; -19932 读失败
171b64: str  x8, [sp, #0x8]
171b68: ldr  w0, [sp, #0x24]           ; ch+0x14 = 子进程 pid
171b6c: stur wzr, [x29, #-0x18]
171b70: sub  x1, x29, #0x18
171b74: bl   0x172c04                 ; waitpid(pid, &w, 0)
171b78: add  x0, sp, #0x10
171b7c: ldr  x19, [sp, #0x8]          ; <== 返回值从这里取
171b80: bl   0x16f66c                 ; 通道析构
171b84: mov  x0, x19
...
171b94: ret
```

`0x171684` 是关键：它 `pipe2` 两次 + `fork`，并按角色填字段。

```
171698: mov  x8, #-0x1                 ; 两对 fd 预置 -1
17169c: add  x0, sp, #0x8
1716a8: bl   0x1a0ec0 <pipe2@plt>      ; fd A: [sp+8]=read, [sp+0xc]=write
1716b4: mov  x0, sp
1716bc: bl   0x1a0ec0 <pipe2@plt>      ; fd B: [sp]=read,  [sp+4]=write
1716cc: bl   0x1a1870 <fflush@plt>
1716d0: bl   0x1a0ed0 <fork@plt>
1716d4: tbnz w0, #0x1f, 0x171724      ; fork 失败
1716dc: cbz  w0, 0x171754             ; == 0 -> 子进程

; ---- 父进程 ----
1716e0: bl   0x171ae8                 ; close([sp+8])  fd A read
1716e4: ldr  w0, [sp, #0x4]
1716e8: bl   0x1a0ee0 <close@plt>      ; close([sp+4])  fd B write
1716ec: str  w20, [x19, #0x14]         ; ch+0x14 = 子 pid
1716f8: mov  w0, wzr                   ; <== 父返回 0
171704: ldr  w11, [sp]                 ; fd B read
171708: stp  w10, w8, [x19, #0xc]      ; ch+0xc=-1, ch+0x10=getpid()
17170c: stp  w10, w9, [x19]            ; ch+0 =-1, ch+4 = fd A write  ← 发给子
171710: str  w11, [x19, #0x8]          ; ch+8 = fd B read              ← 从子收
171714: b    0x171744

; ---- 子进程 ----
171754: ldr  w0, [sp, #0xc]
171758: bl   close                     ; close(fd A write)
17175c: ldr  w0, [sp]
171760: bl   close                     ; close(fd B read)
17177c: str  w9,  [x19]                ; ch+0 = fd A read              ← 从父收
171780: str  w10, [x19, #0xc]          ; ch+0xc = fd B write           ← 发给父
171774: mov  w0, #0x1                  ; <== 子返回 1
```

配套的三个 IPC 小函数（原文）：

```
1719cc: ldr  w0, [x0, #0x8]            ; 父：read(ch+8, ...)
1719d0: mov  w2, #0x8
1719d4: b    0x171914                  ; -> 循环 __read_chk
1719a4: ldr  w0, [x0, #0xc]            ; 子：write(ch+0xc, 8 字节)
1719b4: str  x1, [sp, #0x8]
1719bc: mov  w2, #0x8
1719c0: bl   0x17180c                  ; -> 循环 write
172c0c: mov  x1, x19                   ; 把错误码当参数
172c10: b    0x1719a4                  ; = send(err)
172bb0: mov  w0, wzr
172bb4: b    0x1a0fb0 <_exit@plt>      ; 子进程不返回，直接 _exit(0)
172c04: mov  w2, wzr
172c08: b    0x1a0f40 <waitpid@plt>
```

### 伪代码（`0x171B24` 语义级）

```c
int64_t installSkrootEnv(void) {
    chan_t ch;                      // sp+0x10
    int64_t slot = 0;               // sp+0x8   ← 唯一的“状态槽”

    init_globals();                 // 16c87c
    chan_ctor(&ch);                 // 16f684（字段全 -1）
    int is_worker = spawn_worker(&ch);   // 171684: pipe2×2 + fork
    if (!is_worker) {               // ── 父进程（= App/JNI 线程）──
        if (!chan_recv_u64(&ch, &slot))  // 1719cc
            slot = -19932;               // -0x4ddc
        waitpid(ch.pid, &w, 0);          // 172c04
        chan_dtor(&ch);                  // 16f66c
        return slot;                     // ★ JNI 拿到的就是它
    }
    // ── 子进程（worker）──
    err = ensure_asm_module(true);       // 171b98 -> 172ba8 -> 180584(force=1)
    if (err) goto fail;                  // 171ba0 cbnz
    err = fn_1733ec();   if (err) goto fail;
    boot_id = read_first_line("/proc/sys/kernel/random/boot_id");  // 1721a4
    if (boot_id.empty()) { err = -19997; goto fail; }              // 171bd8
    err = step_172cac();  if (err) goto fail;   // 第一步真实安装
    err = step_174000();  if (err) goto fail;
    err = step_17492c();  if (err) goto fail;
    err = step_1752a0();  if (err) goto fail;
    ...  // 后面还有一串 step，每个都是 “cbnz x0 -> fail”
fail:
    slot = err;                 // 171bdc: str x19,[sp,#8]
    send(&ch, err);             // 171be4 -> 172c0c -> write 8 字节
    chan_close(&ch);            // 171bec
    _exit(0);                   // 171bf0 -> 172bb0
}
```

失败收尾块原文（`0x171BDC`）：

```
171bbc: sub  x0, x29, #0x18
171bc0: ldur x9, [x29, #-0x10]
171bc4: lsr  x10, x8, #1
171bc8: tst  w8, #0x1
171bcc: csel x19, x10, x9, eq
171bd0: bl   basic_string::~basic_string
171bd4: cbnz x19, 0x171bf4        ; 0 -> 下一步；非 0 -> 失败收尾
171bd8: mov  x19, #-0x4e1d        ; -19997（boot_id 为空）
171bdc: str  x19, [sp, #0x8]      ; ★ slot = 错误码
171be0: add  x0, sp, #0x10
171be4: bl   0x172c0c             ; ★ send(err) 8 字节给父进程
171be8: add  x0, sp, #0x10
171bec: bl   0x16f638
171bf0: bl   0x172bb0             ; ★ _exit(0)
```

**这一步解释了动态 hook 的反常结果**：`0x171B24` 里那 47~49 个 `bl` 目标，在**父进程**里只有 `0x171684`(fork) 与 `0x1719cc`(read) 真正参与，返回的是 bool；真正跑安装步骤的是**子进程**，而子进程算出的错误码是走管道回传的，不是寄存器返回值穿过父进程的调用点。所以"49 个 bl 目标返回值里没有 -19996"是**必然现象**，不能用来排除本地产生。

---

## 2. 三个 `-0x4e1c` 产生点（全 .text 仅此三处，已验证）

对 `4e1c / b1e4` 做全文 grep，命中的立即数指令只有三条：

```
163920: mov  x22, #-0x4e1c      // =-19996
164ec4: mov  x25, #-0x4e1c      // =-19996
1821d8: mov  x24, #-0x4e1c      // =-19996
```

（`0x63FA8` = `ERR_MODULE_ASM`，`0xC4420` 的 switch 用 `add w8,w0,#0x4e20` + `0x68072` 半字表 + 基址 `0xC4448`；顺带确认 `0xC447C` 分支加载 `(0x6507C, len=18)` = `ERR_MODULE_NO_BOOT`，与 `0x171BD8` 的 `-0x4e1d` 对应。）

### 2.1 候选 A：`0x163908`（唯一可达）★

函数 `0x163908` 全文（含判定）：

```
163908: sub  sp, sp, #0x50
16390c: stp  x29, x30, [sp, #0x10]
163920: mov  x22, #-0x4e1c        ; <== 产生点
163924: cbz  w1, 0x1639cc         ; if (len == 0) -> 返回 -19996
163928: mov  w20, w1
16392c: and  w8, w1, #0x3
163930: cbnz w8, 0x1639cc         ; if (len & 3) -> 返回 -19996
163934: mov  x21, x0
163938: cbz  x0, 0x1639c8         ; if (ptr == NULL) -> -19995
16393c: cmp  w20, #0x40
163940: b.lo 0x1639c8             ; if (len < 64) -> -19995
163944: add  x22, x21, w20, uxtw  ; end = ptr + len
163954: bl   0x163e68             ; (栈保护/帧检查)
163958: cmp  x0, x22
16395c: b.eq 0x1639c8             ; 越界 -> -19995
16396c: add  x0, x29, #0x18
163970: bl   0x162bf8             ; RAII 对象构造
163974: str  xzr, [sp, #0x8]
163978: add  x1, sp, #0x8
16397c: mov  w0, w20
163980: bl   0x162860             ; buf = alloc(len)
163984: mov  x22, x0
163988: cbnz x0, 0x1639bc         ; 失败 -> 用返回值
16398c: ldr  x23, [sp, #0x8]
163990: mov  x0, x23
163994: mov  x1, x21
163998: mov  w2, w20
16399c: bl   0x162a60             ; 处理/解密(buf, src, len)
1639a0: mov  x22, x0
1639a4: cbnz x0, 0x1639bc
1639a8: mov  x0, x23
1639ac: mov  w1, w20
1639b0: mov  x2, x19
1639b4: bl   0x162b2c             ; 落盘/写偏移(buf, len, x2=out)
1639b8: mov  x22, x0
1639bc: add  x0, x29, #0x18
1639c0: bl   0x162c24             ; RAII 析构
1639c4: b    0x1639cc
1639c8: mov  x22, #-0x4e1b        ; -19995（指针/长度另一类错）
1639cc: mov  x0, x22              ; <== 错误码走 x0 返回
1639e4: ret
```

**判定条件（伪代码）**

```c
int64_t asm_module_apply(const void* ptr /*x0*/, uint32_t len /*w1*/, void* out /*x2*/)
{
    if (len == 0)        return -19996;   // ERR_MODULE_ASM
    if (len & 3)         return -19996;   // ERR_MODULE_ASM
    if (!ptr)            return -19995;
    if (len < 0x40)      return -19995;
    // ... 分配 len、解密/搬运、写 out ...
}
```

**特征**：`-19996` 是"asm 模块长度为 0 / 非 4 字节对齐"，`-19995` 才是"指针空 / 太短"。

### 2.2 候选 B：`0x164BF0` 内的 `0x164EC4`（不可达）

```
164eb0: bl   0x16784c
164eb4: add  x0, sp, #0x500
164eb8: bl   0x15f284
164ebc: b    0x164ec8            ; 正常路径跳过赋值
164ec0: ldr  x20, [sp, #0x58]    ; ← 由 164df8: b.eq 0x164ec0 进入
164ec4: mov  x25, #-0x4e1c       ; <== 产生点
164ec8: add  x0, sp, #0x548
164ecc: bl   0x15cb24            ; 析构
164ed0: cbnz x25, 0x164f5c       ; 非 0 -> 走错误出口
```

- 函数入口：`0x164BF0`（最近的 `bl`/`b` 目标）
- 条件：某一步"asm 模块"处理失败（`0x164DF8` 的 `b.eq` 判定）→ 统一赋值 `-19996`
- **可达性：不可达**。`0x164BF0` 与 `0x171B24` 之间没有任何 `bl`/`b` 链路（深度 ≤ 11 全图搜索无命中），且 `0x164EC4` 自身引用数为 0（纯 fallthrough）

### 2.3 候选 C：`0x1821B4` 内的 `0x1821D8`（不可达，与动态一致）

```
1821b4: sub  sp, sp, #0x100
1821d4: add  x29, sp, #0xa8
1821d8: mov  x24, #-0x4e1c       ; <== 产生点
1821dc: cbz  w2, 0x182560        ; if (len == 0) -> -19996
1821e4: and  w8, w2, #0x3
1821e8: cbnz w8, 0x182560        ; if (len & 3) -> -19996
1821f0: cbz  x1, 0x18255c        ; if (ptr == NULL) -> -19995
1821f4: cmp  w23, #0x40
```

与候选 A **完全同一套判定**（`w2` 当长度、`x1` 当指针），只是多了一层 `x0` 上下文；这就是你说的"before-hook 安装器"。

- **可达性：不可达**。`0x1821B4` 的唯一入口是 `181d74: b 0x1821b4`（尾调用），而 `0x181D74` 也不在 `0x171B24` 的调用树里。→ 与"动态确认这次流程根本没走到它"完全吻合

> 结论：**全文中唯一能到 `-19996` 且能被 `0x171B24` 触达的产生点，就是 `0x163920`。**

---

## 3. 唯一活路径：`0x171B24` → … → `0x163908`

最短链（BFS，边 = `bl` ∪ 无条件 `b`），深度 6：

```
171b24 --bl @171b98--> 172ba8            ; 子进程第一步：ensure_asm_module(true)
172ba8 --b  @172bac--> 180584            ; mov w0,#1 ; b 0x180584
180584 --bl @1805d4--> 183848            ; 唯一的调用点
183848 --b  @1839dc--> 183a80            ; 收尾块（emit 完 -> 取 section -> 校验）
183a80 --bl @183ac8--> 15cb0c            ; 取 blob(ptr,len,out)
15cb0c --b  @15cb20--> 163908            ; ★ 校验器 = -19996 产生者
```

### 3.1 误差传播链（逐跳都有"原样返回"证据）

| 跳 | 位置 | 原文 | 语义 |
|---|---|---|---|
| ① | `0x1639CC` | `mov x0, x22` / `ret` | `0x163908` 返回 `-19996` |
| ② | `0x15CB20` | `b 0x163908` | **纯尾调用**，返回值即 `0x163908` 的返回值 |
| ③ | `0x183AC8` | `bl 0x15cb0c` / `0x183ACC: mov x21, x0` / `0x183AD0: cbnz x0, 0x183b0c` / `0x183B24: mov x0, x21` / `ret` | `0x183848` 原样上抛（只做清理） |
| ④ | `0x1805D4` | `bl 0x183848` / `0x1805D8: cbnz x0, 0x18061c` / `0x18061C..0x180628: ldp…; ret` | `0x180584` 原样上抛 |
| ⑤ | `0x172BAC` | `mov w0, #0x1` / `b 0x180584` | `0x172ba8` 尾调用，原样 |
| ⑥ | `0x171B98` | `bl 0x172ba8` / `0x171B9C: mov x19, x0` / `0x171BA0: cbnz x0, 0x171bdc` | 进入失败收尾 |
| ⑦ | `0x171BDC` | `str x19, [sp, #0x8]` | **写进状态槽** |
| ⑧ | `0x171BE4` | `bl 0x172c0c` → `mov x1,x19` → `b 0x1719a4` → `write(ch+0xc, &x19, 8)` | 8 字节报文发给父进程 |
| ⑨ | `0x171B58` | `add x1, sp, #0x8` / `bl 0x1719cc` → `read(ch+8, &slot, 8)` | **父进程把同一个值读进自己的 slot** |
| ⑩ | `0x171B7C` | `ldr x19, [sp, #0x8]` / `0x171B84: mov x0, x19` / `ret` | JNI 拿到 `-19996` |

### 3.2 谁把 blob 交出去：`0x15CB0C`（13 个调用点里唯一可达的那个）

```
15cb0c: ldr  x8, [x0]            ; x8 = blob.data
15cb10: mov  x2, x1              ; x2 = out（透传第 3 参）
15cb14: ldr  w9, [x0, #0x8]      ; w9 = blob.end
15cb18: mov  x0, x8
15cb1c: sub  w1, w9, w8          ; w1 = end - begin = blob.size
15cb20: b    0x163908            ; ★ 交给校验器
```

即 `asm_module_apply(blob.data, blob.end - blob.data, out)`。
**blob 为空 ⇒ `w1 == 0` ⇒ `0x163924` 跳到 `0x1639CC` ⇒ 返回 `-19996`。**

13 个 `0x15CB0C` 调用点的可达性（全部从 `0x171B24` 搜）：

```
15c690 15da3c 161210 16198c 161e04 16271c 164408 164f20 169924 16ce94 16ee6c 183f40  -> 全部 NOT reachable
183ac8                                                                                  -> reachable (depth 5)
```

### 3.3 blob 从哪来：`0x183848` + `0x183BD0`（asmjit）

`0x183848` 只有一个调用点（`0x1805D4`）。它内部的流程（节选）：

```
183870: add  x0, sp, #0x80
18387c: bl   0x17ea90
183884: add  x8, sp, #0x60
183888: bl   0x183bd0            ; <== 构造 asmjit CodeHolder 包装对象（32B）
18388c: ldr  x21, [sp, #0x78]    ; x21 = obj+0x18（CodeHolder/Emitter 指针）
...
1838e8: blr  x8                  ; 虚函数发射（ldr x8,[x8,#0x38]）
1839d8: bl   0x18442c
1839dc: b    0x183a80            ; 收尾块
...
183aa8: mov  x0, x21
183aac: bl   0x1635f8
183ab0: add  x8, sp, #0x38
183ab4: mov  x0, x21
183ab8: bl   0x183d10            ; <== 从 CodeHolder 取 code section 的 (ptr,size)
183abc: stur xzr, [x29, #-0x8]
183ac0: add  x0, sp, #0x38
183ac4: sub  x1, x29, #0x8
183ac8: bl   0x15cb0c            ; <== 校验
183acc: mov  x21, x0
183ad0: cbnz x0, 0x183b0c
```

`0x183BD0` 里明确的库证据：

```
183c2c: bl  _ZN6asmjit5v1_1610CodeHolder4initERKNS0_11EnvironmentEm@plt
183c68: bl  _ZN6asmjit5v1_1610CodeHolder9setLoggerEPNS0_6LoggerE+0x8
```

→ blob 就是 **asmjit 现场生成的机器码（CodeHolder 的 code section）**，不是从文件读的。

`0x183D10` 的取值链与"空串短路"：

```
183d10: cbz  x0, 0x183d24          ; this == NULL        -> 空
183d14: ldr  x9, [x0, #0x40]
183d18: cbz  x9, 0x183d24          ; [this+0x40] == NULL -> 空
183d1c: ldrb w9, [x9, #0x8]
183d20: cbz  w9, 0x183d30          ; 标志位非 0          -> 空
183d24: stp  xzr, xzr, [x8]        ; <== 返回空 blob（size = 0）
183d28: str  xzr, [x8, #0x10]
183d2c: ret
183d30: ldr  x9, [x0, #0x30]
183d34: cbz  x9, 0x183d24          ; 链上任一为 NULL    -> 空
183d38: ldr  x9, [x9, #0xd8]
183d3c: ldr  x9, [x9]
183d40: cbz  x9, 0x183d24
183d44: ldp  x1, x9, [x9, #0x48]   ; x1 = buf,   x9 = size
183d48: mov  x0, x8
183d4c: add  x2, x1, x9            ; end = buf + size
183d50: b    0x15d08c              ; 构造 (begin,end) 区间
```

**所以条件等价于：asmjit 的 code section 为空（或取值链上有一环为 NULL / 标志位未置位）→ `size == 0` → `-19996`。**

---

## 4. 你点名要检查的其余几个函数（`0x1719CC / 0x1721A4 / 0x1725BC / 0x173274`）

| 地址 | 真实语义 | 是否会写 `-19996` |
|---|---|---|
| `0x1719CC` | 3 条指令的薄封装：`ldr w0,[x0,#8]` → `mov w2,#8` → `b 0x171914`（循环 `__read_chk`）。**这是父进程读子进程 8 字节报文的读口**，也是 `[sp,#8]` 唯一的真 out 指针写 | 不会产生，但**会搬运** `-19996`：父进程读到的就是子进程发来的码 |
| `0x1721A4` | `mov x19, x8`（sret 在 x8，AAPCS64 大结构返回）→ `fopen("/proc/sys/kernel/random/boot_id","r")` → `fgets(128)` → `fclose` → 构造 string → `bl 0x17227C` 去空白；失败时 `stp xzr,xzr,[x19]`（空串） | 不产生。调用方 `0x171BB4` 在空串时给的是 `-19997`（`0x171BD8: mov x19,#-0x4e1d`），即 `ERR_MODULE_NO_BOOT`（推断，80%） |
| `0x1725BC` | `std::__fs::filesystem::__exists`-类判定：`system_category()` + `bl 0x16ae68` → `and w0,w0,#1`，**返回 bool** | 不产生（只返回 0/1） |
| `0x173274` | 一串 `fs` 路径操作（`0x173fb4` 预处理 → `0x172f54/0x172fb4/0x173050/0x1730e4` 造路径 → `0x173f28`+`0x173f50` 逐条删除/存在判定），错误来自 `0x173fb4` | 不产生（错误码来自 `0x173fb4` 家族，不是 `-0x4e1c`） |

补充两点：

1. `0x1725FC` 里 `bl 0x172ba8` 的返回值被**直接丢弃**（下一条就是 `add x8,sp,#0x38`），说明"ensure asm"在很多地方只当副作用用；只有在 `0x171B98 / 0x171C24 / 0x171CC4` 三处才检查返回值——也就是这三处才是 `-19996` 的出口。
2. `0x180584` 有 18 个调用点（`0x1709E8(b) 0x170B24 0x170D1C 0x172BAC 0x173FB8 0x174018 0x174950 0x17513C 0x1752C4 0x176CC0 0x178624 0x17B6C0 0x17BEC8 0x17D9B8 …`），是"每个安装步骤前的公共前置（ensure/force asm 模块）"，所以 `-19996` 一旦成立会**在最前面**就短路，后面的 hook/写文件步骤一个都不会跑——这与"`0x1821B4` 没被调用"是同一条证据链。

---

## 5. 本机（内核补丁环境）为什么成立

静态能确定的部分：

- `-19996` 只能从 `0x163908` 出来，而它只能经 `0x15CB0C ← 0x183848 ← 0x180584` 到达；`0x180584` 是"每步安装前的公共前置"，在本次流程里被多次调用：`0x171B98`（第一步）、`0x171C24`、`0x171CC4`，以及各安装步骤内部的 `0x174018 / 0x174950 / 0x1752C4` 等。**精确是哪一次调用失败，静态不能唯一确定**；但从动态日志看（fork 之后约 50ms 就收到 `-19996` 且子进程即刻 `_exit(0)`），强烈倾向于**最前面那一次**（`0x171B98`），即"还没进入任何实际安装步骤就短路"。
- 该步骤在做：`asmjit::CodeHolder::init(env)` → 通过 Emitter 虚函数发射 → `0x183D10` 取 code section → `0x15CB0C/0x163908` 长度校验。
- 校验器只拒绝两种情况：`len == 0`，或 `len & 3 != 0`。

对真实由 asmjit 生成的 AArch64 代码，长度天然是 4 的倍数，**`len & 3 != 0` 基本不可能**。所以在本机成立的现实解释只有一条：

> **本次安装流程里 "asm 模块" 没有被真正生成/取到 —— code section 为空（`0x183D10` 走了 `0x183D24` 的空串短路，或 section 的 `+0x48/+0x50` 给出 `size = 0`），于是 `0x163908` 拿到 `len = 0`，在 `0x163924` 直接返回 `-19996`。**

至于"为什么 code section 是空的"，静态无法定论，但与本环境相关的最强嫌疑是：这一层 asm stub 是**按目标内核的符号/偏移现场拼装**的（同族错误码 `ERR_MODULE_OFFSET_NOT_FOUND`、`ERR_MODULE_OFFSET_NOT_MATCH_LINUX_VER`、`ERR_MODULE_SYMBOL_NOT_MATCH_LINUX_VER`、`ERR_MODULE_OFFSET_CACHE_*` 都在同一字符串区），而我们这台机器**内核已经是打过补丁的状态**：目标代码特征/偏移已不存在或已改写 → 发射阶段没有产出任何指令 → code section 长度 0 → `-19996`。

反向判据（很重要）：如果动态抓到 `w1 != 0` 但 `w1 & 3 != 0`，那说明 blob 不是 asmjit 生成的（而是来自文件/缓存/网络），本节的成因判断需要整体推翻，改去查 blob 的来源。

### 5.5 已有动态日志（`work/dyn_19996.log`）与本文模型的交叉验证 —— 完全吻合

父进程侧抓到的三行，恰好是本文 §1/§3 的机制本身：

```
[ 42.962] {"ev":"fork_leave", "pid":9608, "child":9800, "lr":"m+0x1716d4"}        ; 就是 0x1716D4 的分支点
[ 43.014] {"ev":"libc_read", "fd":80, "n":8, "lr":"m+0x171948",
           "buf":"e4b1ffffffffffff"}                                              ; ★ 8 字节 = 0xFFFFB1E4
[ 43.015] {"ev":"L171b24", "ret":"0xffffffffffffb1e4", "ret32":-19996}
[ 43.015] CHILD_ATTACH_ERR pid=9800 try=0 target exited with status 0              ; ★ 子进程 _exit(0)
```

- `read` 的 `lr = m+0x171948`，正是 `0x171914` 循环里 `__read_chk` 的返回地址 ⇒ 走的是 `0x1719CC → 0x171914` 这条读口；
- 读到 `e4b1ffffffffffff` 后 `L171b24` 直接以它作返回值 ⇒ **JNI 拿到的就是这 8 字节报文的回显**，而非任何寄存器传播；
- 子进程 `exited with status 0` ⇒ 与 `0x172BB0`（`mov w0,wzr; b _exit`）一致，证明子进程走的是"存 slot → send → _exit(0)"，不是崩溃。

同一份日志里 40.42 的 `E1719cc caller = m+0x171ff8` 也读到同一个 `e4b1ffffffffffff`——那是 `0x171FB4`（= 读状态 + `sscanf` 解析）里的同款读口，说明同一份子进程结论被多个上层接口复用。

**唯一缺口**：子进程侧的 `0x163908` 从未被观测到（日志里 `CHILD_ATTACH_ERR … unable to find process` ×6，`dyn_gate.log` 还报 `child_gating_fail 'Device' object has no attribute 'enable_child_gating'`）。这正是下一节要补的一步。

---

## 6. 还需要动态验证什么（一句话清单）

1. 在**子进程**里下断（`fork` 返回 0 后）断 `0x163908`，打印 `x0 / w1 / x2` —— 期望 `w1 == 0`（若 `w1 != 0` 则为 `w1 & 3 != 0`，否则结论要改）。
   *抓法提示*：这版 frida 没有 `enable_child_gating`，但 `fork` 会复制整个地址空间，**已安装的 Interceptor 钩子在子进程里依然生效**；只要让钩子把日志写到文件（`new File("/data/local/tmp/c.log","a").write(...)`，或 `Interceptor.replace` 里先落盘再调原函数），不要用 `send()`（子进程消息回不到 host）。子进程从 fork 到 `_exit(0)` 只有 ~50ms，务必同步落盘。
2. 断 `0x183D10` 的返回点，读 `[x8]` 与 `[x8+8]`，确认产出区间长度为 0、并确认走的是 `0x183D24` 空串分支（还是 `0x183D50` 的正常分支）。
3. 断 `0x183BD0` 之后读 asmjit `CodeHolder` 的 section 数量与 code section 的 `bufferSize`，区分"根本没 emit"与"emit 了但取错 section"。
4. 断 `0x171BDC`（`str x19,[sp,#8]`）确认被送出的确实是 `0xFFFFFFFFFFFFB1E4`。
5. 断 `0x171B58`（父进程 `read`）与 `0x1719A4`（子进程 `write`），抓那 8 字节报文，双向确认为同值。
6. 断 `0x15E168`（`0x183994` 的分支门），确认发射路径走的是 `0x183A80` 还是 `0x1839E0`。
7. 顺带断 `0x171BD8`（`-0x4e1d`）：如果历史上出现过 `-19997`，那是 `boot_id` 读空，与 `-19996` 是两条不同前置。

---

## 7. 方法与残余不确定性

- 函数边界：符号已 strip，objdump 的 `<...>` 全部是最近的 `.dynsym` 导出偏移（例如整个区间都被标成 `__emutls_get_address+0x...`），**不能用**。改用「`bl` 目标 ∪ 无条件 `b` 目标」为节点、节点到下一个节点为区间来重建；`b` 边即尾调用，这让可达性偏**保守偏大**（宁可多连通也不漏）。
- 正因为偏大，候选 B/C「不可达」的结论是**强结论**：即使用更宽的图也到不了。
- 残余不确定性：
  1. `0x183D10` 的 4 层指针链具体是 asmjit 的哪几个内部字段（section 表 / CodeSection / buffer），只能从 `+0x48/+0x50` 的 (ptr,size) 形状判断，未做类型恢复；
  2. `-19997 = ERR_MODULE_NO_BOOT` 是靠"boot_id 读空 `+ 0x6507C` 被 switch 引用"推的，非直接证据；
  3. `0x161XXX / 0x162XXX` 一带明显是同一套 asmjit+代码生成器家族（`0x1635F8/0x163E34/0x163E68` 等为编译器生成的辅助桩），未逐一展开。

### 附件（都在 `work/` 下，可复跑）

- `dis_lib.py` —— 反汇编解析 + 函数边界重建
- `dump_range.py <lo> <hi>` —— 按地址区间 dump
- `reach.py` / `reach2.py` / `path.py` —— `bl`+`b` 图可达性与最短链
- `refs.py` / `near.py` —— 调用点/最近函数入口定位
- `str.py` / `strings.py` / `hex.py` —— VA→文件偏移、字符串、hexdump
- `errtbl.py` —— 错误码跳转表解码尝试（半字表基址对齐未完全定死，结论以 `0xC4420` 的 `add w8,w0,#0x4e20` + `0xC4448` 基址为准）
