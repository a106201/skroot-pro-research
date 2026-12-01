# idle 区标记协议（App 找 hook 空间的唯一入口）

App 在 `.init.text` 里**字符串搜索**三条记录，找到后用其中的 u64 运行时 VA 作为 hook 区：

```
idle_mem_start.576b1fdc5cf2a37f8b0ceb0aaae2994b
idle_mem_next.aebac350a93a132dbe921caac01888a5
idle_mem_end.12d478816ccc2405ea6a0e394ab2e7cf
```

记录格式（每条）：

```
<文本 ASCII> \0 <u64 LE 运行时 VA>
```

## 关键行为

- App **从 `start` 记录的值开始分配**，不使用 `next`；
- 因此记录本身如果落在 `start` 之后很近的位置，会被 App 的 hook 写入**覆盖**；
- 记录里的 VA 依赖 kbase，**每次重启都必须重新种**。

## 我们采用的布局（`05-repro/cycle3.ps1`）

| 记录 | 落点 | 值 |
|---|---|---|
| start | `init + 0x1000` | `init`（区首） |
| next | `init + 0x1040` | `init` |
| end | `init + 0x1080` | `init + 0x8567C` |

- `init = kbase + 0x1A00000`，`end = kbase + 0x1A8567C`；
- 把记录放在 +0x1000，是因为 App 首批 hook 从区首写起（实测约 1.9 KB），不会覆盖到 +0x1000。

## 早期错误布局（记录被覆盖）

最初把记录放在 `init+0x100 / +0x140 / +0x180` 且 `start = init`，
结果 App 第一次写 hook（从 `init+0x18E` 开始）就把记录踩掉了 → 后续流程全乱。

## 相关脚本

| 脚本 | 说明 |
|---|---|
| `05-repro/cycle3.ps1` | 按 kbase 生成 `plant3.sh` 并推送到设备执行 |
| `05-repro/plant3.sh` | 逐字节写记录（`skprobe3 w <addr> <byte>`）；**push 后必须 `chmod 755`，文件必须是 LF 换行** |
