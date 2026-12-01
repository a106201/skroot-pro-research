param([string]$BaseHex)
$adb = 'E:\pojia\meizu-note9-bl\tools\platform-tools\adb.exe'
$w = 'E:\pojia\meizu-note9-bl\pro-channel-patcher\work'
$base = [Convert]::ToUInt64($BaseHex.Substring(2), 16)
$init = $base + [Convert]::ToUInt64("1A00000", 16)
$iend = $base + [Convert]::ToUInt64("1A8567C", 16)
$s1 = $init + 0x1000; $s2 = $init + 0x1040; $s3 = $init + 0x1080
$T1 = "idle_mem_start.576b1fdc5cf2a37f8b0ceb0aaae2994b"
$T2 = "idle_mem_next.aebac350a93a132dbe921caac01888a5"
$T3 = "idle_mem_end.12d478816ccc2405ea6a0e394ab2e7cf"
$lines = @("#!/system/bin/sh")
function Emit([uint64]$addr, [string]$text, [uint64]$val) {
    $bytes = [System.Text.Encoding]::ASCII.GetBytes($text)
    $all = New-Object System.Collections.Generic.List[byte]
    $all.AddRange($bytes); $all.Add(0)
    for ($i = 0; $i -lt 8; $i++) { $all.Add([byte](($val -shr (8 * $i)) -band 0xFF)) }
    for ($i = 0; $i -lt $all.Count; $i++) {
        $script:lines += ("/data/local/tmp/skprobe3 w 0x{0:x} 0x{1:x2}" -f ($addr + [uint64]$i), $all[$i])
    }
}
Emit $s1 $T1 $init
Emit $s2 $T2 $init
Emit $s3 $T3 $iend
$lines += 'echo plant3_head_done'
$lines | Set-Content -Path "$w\plant3.sh" -Encoding ASCII
& $adb push "$w\plant3.sh" /data/local/tmp/plant3.sh | Out-Null
& $adb shell "chmod 755 /data/local/tmp/plant3.sh"
& $adb shell "/data/local/tmp/skprobe3 lite /system/bin/sh /data/local/tmp/plant3.sh" | Select-Object -Last 1
"slots=0x{0:x},0x{1:x},0x{2:x} start=next=0x{3:x} end=0x{4:x}" -f $s1, $s2, $s3, $init, $iend
