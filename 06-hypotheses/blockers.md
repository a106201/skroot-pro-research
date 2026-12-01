# 当前两个 Blocker（含现象矩阵与候选修法）

## Blocker A（我们这边）：线性别名反推的 `memstart_addr` 不可信

### 现象矩阵（真机实测）

| 镜像 | handler 行为 | App「测试ROOT权限」 | 点「安装SKRoot环境」 |
|---|---|---|---|
| S6 | v19，无保护 | **OK** | **重启**（写野地址触发 panic） |
| S7 | v19 + 丢弃超 RAM 的线性写 | **OK** | **仍重启**（App 执行到被丢弃的代码 → panic） |
| S8（当前在机） | v26，按 `memstart` 反推翻译 | **FAILED** | **不重启**，推进到 `ERR_MODULE_ASM` |
| S11 | v28，只按 `kimage_voffset` 反推 | 通道卡死 | — |

### 分析

- App 造线性别名的常见形式：`alias = (va − kimage_voffset) | PAGE_OFFSET`（可能再减 `memstart_addr`）；
- 我们 handler 用 `0x1973D08` 当 `memstart_addr`，读出 `0xffffffdd00000000` —— **不合理**；
- 因此 S8 的反推把 App 的**非镜像写**（module 页 / vmalloc）重定向到错误地址 →
  App 写进去的模块代码是垃圾 → `get_root` 失败；
- 而 S7 的"丢弃"会让 App 之后执行到空洞代码 → 内核 panic 重启。

### 候选修法（按优先级）

1. **解出真实 `memstart_addr`**：handler 先往已知 VA（idle 区首字节）写哨兵 → 再从别名地址读回 →
   联立解出 `memstart`；
2. 或者反推**不依赖** `memstart`：若 App 的别名是 `(va − kvo) | PAGE_OFFSET`，则逆运算就是 `va = off + kvo`
   （S11 试过但通道卡死，需先确认 handler 代码没写错——很可能是 `bl`/`ret` 破坏了 trampoline 的 LR）；
3. 兜底：只翻译"确实是 module 页范围"的写，其余仍走镜像别名逻辑。

---

## Blocker B（App 侧）：asmjit 无法编码 `stur wzr,[x12,#374]`

`STUR` 的 imm9 范围 −256..255，374 越界；374 不是 4 的倍数，`STR`(scaled) 也编不出来。

### 三条路

| 方案 | 做法 | 成本 | 风险 |
|---|---|---|---|
| **A** | 用我们的 `0x32` 读通道，对"读 `ptr+0x34`"这一请求返回**替身小值**（如 8），让 App 发出可编码的 `stur` | 低 | 该值语义是它要用的偏移，替身值可能让 hook 行为不对 |
| **B** | patch App 的 `libpermissionmanager.so`：把 `0x183AA4` 的 emit 改成 `add x12,#374` + `str wzr,[x12]` | 中 | 需要改 ARM64 机器码并重打包签名 |
| **C** | 换 App 版本（4.2.0 可试；4.6.7 已证"确认密钥即重启"） | 低 | 4.6.7 不可用，4.7.1 无 APK |

---

## 建议顺序

1. 先修 Blocker A（让 `get_root` 恢复 + 安装不重启）；
2. 再用方案 A 试 Blocker B；不行再上方案 B。
