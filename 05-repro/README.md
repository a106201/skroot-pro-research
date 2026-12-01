# 复现脚本

> 这些脚本来自真机调试，路径里含 Windows 绝对路径（`E:\pojia\...`），换机器需要改。
> 运行时序：刷镜像 → 推探针 → 种标记 → 装 App → 点按钮。

## 1. 刷镜像并确认状态

```powershell
$adb='E:\pojia\meizu-note9-bl\tools\platform-tools\adb.exe'
$fb ='E:\pojia\meizu-note9-bl\tools\platform-tools\fastboot.exe'

& $adb reboot bootloader; Start-Sleep 8
& $fb flash boot     work\boot_pro_S8.img
& $fb flash boot_bak work\boot_pro_S8.img
& $fb reboot
for($i=0;$i -lt 50;$i++){ if((& $adb shell getprop sys.boot_completed) -match '1'){break}; Start-Sleep 3 }
& $adb shell "getenforce"     # 期望 Permissive
```

## 2. 推探针 + 种 idle 标记（**每次重启都要做**）

```powershell
$b=(& $adb shell "/data/local/tmp/skprobe3 read 0").Trim() -replace '^read\s+',''
powershell -File 05-repro\cycle3.ps1 -BaseHex $b
```

`cycle3.ps1` 会：生成 `plant3.sh` → push → `chmod 755` → 用 root 执行。
（注意：脚本必须是 **LF** 换行；`adb push` 会丢可执行位，脚本内已 `chmod`。）

## 3. 装 App（绕过 Flyme 限制）

```powershell
& $adb push SKRootPro_4.2.3.apk /data/local/tmp/skroot423.apk
& $adb shell "/data/local/tmp/skprobe3 lite /system/bin/pm install -r -g /data/local/tmp/skroot423.apk"
```

## 4. 启动并点按钮

```powershell
& $adb shell "input keyevent KEYCODE_WAKEUP; input keyevent 82; input keyevent 4"
& $adb shell "monkey -p com.linux.permissionmanager -c android.intent.category.LAUNCHER 1"
# KEY 对话框「确定」= (873,1345)
# 「1.测试ROOT权限」   = (234,1300)
# 「安装SKRoot环境」   = (231,859)
```

读结果：

```powershell
& $adb shell "uiautomator dump /data/local/tmp/x.xml >/dev/null 2>&1; cat /data/local/tmp/x.xml"
```

## 5. 动态（frida）

```powershell
& $adb push frida-server-16.7.19-android-arm64 /data/local/tmp/fs16
& $adb shell "chmod 755 /data/local/tmp/fs16"
& $adb shell "/data/local/tmp/skprobe3 lite /system/bin/sh -c 'setsid /data/local/tmp/fs16 -l 127.0.0.1:27100 >/data/local/tmp/fs2.log 2>&1 &'"
& $adb forward tcp:27100 tcp:27100
E:\pojia\meizu-note9-bl\pro-channel-patcher\work\frida16env\Scripts\python.exe hook_bt.py 180
```

**关键技巧**：钩子必须在**父进程**装（fork 会复制地址空间 → 子进程继承）；
子进程只活 30~50 ms，`attach()` 必然失败、`send()` 不可用，
落盘必须用 `new File('/data/local/tmp/xxx','a').write(...)`。

## 文件说明

| 文件 | 用途 |
|---|---|
| `cycle3.ps1` | 按 kbase 生成并执行 `plant3.sh`（三条 idle 记录） |
| `plant3.sh` | 逐字节写记录（`skprobe3 w addr byte`），由 cycle3 生成 |
| `make_s8.py` | 把 `kernel_v26` 打成 boot 镜像（gzip + dtb + cmdline） |
| `hook_bt.js/.py` | hook JNI / 编排器 / asmjit 错误串，带回溯 |
| `hook_min.js` | 最小钩子（只 hook `0x1821B4`），用于子进程 |
| `hook_fast.py` | 快速轮询 attach（20 ms），抓短命子进程 |
