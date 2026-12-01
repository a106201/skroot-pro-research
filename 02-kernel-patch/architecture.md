# 我们的内核补丁架构（自制，非官方）

> 重要：这不是官方 SKRoot 内核补丁，而是**按 App 的读取/调用行为反推出来**的一套最小实现。

```
do_execveat_common（文件偏移 0x211708）
    │ 首 4 字节改成 B
    ▼
cave @ 0x204 … 0x4FF（可用 764 字节；当前 handler 744~764 字节）
    ├─ 48 字节 key 比对（不匹配 → 原路 trampoline 返回）
    ├─ mask 解码：b==0 → 0xFF,mask=1；b==1 → 0xFF,mask=2；else b-1,mask=1
    ├─ req[i] = req'[i] + mask[i]
    └─ 分发：
         0x30 alloc    → module_alloc(size)
         0x31 write 1B → 写内核内存（镜像段走线性别名；非镜像段按需反推/丢弃）
         0x32 read  1B → 读内核内存（addr==0 时返回 KASLR slide）
         0x33 exec     → dc cvau / ic ivau 刷 cache 后执行
         0x34 set cred → 改 cred 的 uid/gid 系列
    结果回传：cred->suid(低 32 位) + sgid(高 32 位)
```

## 请求格式（App → 内核）

文件名（传给 execve 的路径）就是请求缓冲区：

```
[0..47]   key（48 字节 ASCII）
[48..65]  mask（18 字节）
[66..83]  req'（18 字节，已加掩码）
```

## Lite 通道

如果文件名**正好是 48 字节 key 且第 49 字节为 0**，直接提权（root），不解析 mask。
`skprobe3 lite <cmd>` 就走这条路。

## 镜像段写入：线性别名

内核文本是 RO+X，普通写会 `panic_on_oops`。handler 对"落在 kernel image 内"的地址
（`addr − kbase < image_size`）改用线性别名写：

```
phys = va − kimage_voffset
lin  = (phys − memstart_addr) | 0xFFFFFFC000000000
```

> `memstart_addr` 的取值目前**不可信**，是当前最大 blocker（见 `06-hypotheses/blockers.md`）。

## 其它改动

| 位置 | 改动 | 目的 |
|---|---|---|
| `free_initmem` (0x241CC) | `ret` | `.init.text` 不被释放，App 的 hook 区可用 |
| `mark_rodata_ro` (0x2539C) | `ret` | 避免 rodata 只读导致后续写失败 |
| `sel_write_enforce` (0x3F0BC0) | `mov w0,#0; ret` | 允许 `setenforce 0` |
| boot cmdline | 追加 `androidboot.selinux=permissive enforcing=0` | 开机即 Permissive |

## handler 空间约束

cave 只有 **764 字节**。任何新增逻辑都必须先腾出空间（现状：删掉了结果 printk、
删掉了 badkey 诊断 printk；分发表里的 dispatch printk 保留用于排错）。

## 相关源文件

| 文件 | 作用 |
|---|---|
| `patch_do_execve.cpp` | handler 生成器（asmjit 风格 DSL） |
| `patch_kernel_root` | 打补丁 + 写 append package |
| `work/kernel_vNN` | 打补丁后的内核（未压缩） |
| `work/boot_pro_*.img` | 打包好的 boot 镜像 |
