<#
.SYNOPSIS
  百度网盘 / 迅雷预设 + 渐进升倍率（ramp），经 OpenSpeedy bridge 命名管道下发。
.DESCRIPTION
  前提：OpenSpeedy（GPU 优化版或网盘补丁版）已启动，bridge64/32 在跑。
  本脚本只做：识别候选进程 -> （可选）经管道 INJECT/ENABLE ->
  设置 Hook 掩码 -> 从 1.0x 按 x1.25 逐档升到目标倍率，每档停留观察。
  一步跳到高倍率容易触发客户端超时/断连/风控，渐进升并可回退。
  Hook 掩码需要网盘补丁版 DLL（SETHOOKMASK 命令）；旧版 bridge 会回
  ERROR，本脚本会明确警告并继续只升倍率（此时全部时间 API 被缩放，
  断连风险更高，建议目标倍率不超过 2）。
  倍率与掩码在 DLL 共享段里是全局的（同位数全部注入进程共用），
  不是每个进程一份。改掩码不会把已冲快的虚拟时钟倒回去，
  换档位模式后建议重启下载客户端。
  服务端限速时升倍率不会变快；真实速度用 真实速度监测.ps1 核对。
.EXAMPLE
  .\网盘预设与渐进升倍率.ps1 -Preset Baidu -ListOnly
.EXAMPLE
  .\网盘预设与渐进升倍率.ps1 -Preset Baidu -TargetFactor 3 -Mode Netdisk -Inject -Monitor
.EXAMPLE
  .\网盘预设与渐进升倍率.ps1 -Restore
.NOTES
  Windows PowerShell 5.1 / PowerShell 7。未在实机验证（2026-12-29 交付）。
  进程候选名随客户端版本变化，以 -ListOnly 实机输出为准。
#>
[CmdletBinding()]
param(
    [ValidateSet("Baidu", "Thunder", "Custom")]
    [string]$Preset = "Baidu",
    [string]$ProcessPattern = "",                 # Custom 时必填（正则）
    [double]$TargetFactor = 3.0,
    [ValidateSet("Netdisk", "SleepOnly", "ClockOnly", "All")]
    [string]$Mode = "Netdisk",
    [int]$StepHoldSec = 25,
    [ValidateSet(64, 32)]
    [int]$Arch = 64,                              # 目标进程位数（当前百度/迅雷主进程一般 64，待实机核对）
    [switch]$Inject,                              # 经管道注入匹配到的第一个进程
    [int]$Pid = 0,                                # 指定 PID 时优先于自动匹配
    [switch]$Monitor,                             # 每档采样 IO 读速率，明显变差自动回退一档
    [switch]$ListOnly,
    [switch]$Restore                              # 倍率回 1.0 + 掩码回 All(63)
)

$ErrorActionPreference = "Continue"
$HardCap = 10.0
$Masks = @{ Netdisk = 13; SleepOnly = 5; ClockOnly = 8; All = 63 }
$Presets = @{
    Baidu   = @{ Name = "百度网盘"; Pattern = "BaiduNetdisk|BaiduYunGuanjia"
                 Candidates = "BaiduNetdisk.exe（主，先注这个）, BaiduNetdiskHost.exe, BaiduYunGuanjia.exe（旧版）" }
    Thunder = @{ Name = "迅雷"; Pattern = "Thunder|XLServicePlatform"
                 Candidates = "Thunder.exe（主，先注这个）, ThunderPlatform.exe, XLServicePlatform.exe（服务，可能无权限）" }
    Custom  = @{ Name = "自定义"; Pattern = $ProcessPattern; Candidates = $ProcessPattern }
}

function Send-Bridge {
    param([string]$PipeName, [string]$Command)
    $client = $null
    try {
        $client = New-Object System.IO.Pipes.NamedPipeClientStream(
            ".", $PipeName, [System.IO.Pipes.PipeDirection]::InOut)
        $client.Connect(2000)
        $writer = New-Object System.IO.StreamWriter($client)
        $reader = New-Object System.IO.StreamReader($client)
        $writer.AutoFlush = $true
        $writer.WriteLine($Command)
        $resp = $reader.ReadLine()
        return $resp
    } catch {
        return $null
    } finally {
        if ($client) { $client.Dispose() }
    }
}

function Send-ToBridges {
    # 倍率/掩码两个 bridge 都发（32/64 DLL 共享段互相独立）；注入只发目标位数。
    param([string]$Command, [switch]$TargetArchOnly)
    $pipes = @("OpenSpeedyBridge64", "OpenSpeedyBridge32")
    if ($TargetArchOnly) { $pipes = @("OpenSpeedyBridge$Arch") }
    $results = @{}
    foreach ($p in $pipes) { $results[$p] = Send-Bridge -PipeName $p -Command $Command }
    return $results
}

function Show-Results {
    param([hashtable]$Results, [string]$What)
    $anyOk = $false
    foreach ($p in $Results.Keys) {
        $r = $Results[$p]
        if ($null -eq $r) { Write-Host "  $p : 无响应（bridge 未运行？先启动 OpenSpeedy）" }
        else {
            Write-Host "  $p : $r"
            if ($r -like "OK*") { $anyOk = $true }
        }
    }
    if (-not $anyOk) { Write-Warning "$What 未被任何 bridge 接受。" }
    return $anyOk
}

function Get-IoReadMedian {
    param([string]$NameLike)
    $vals = @()
    for ($i = 0; $i -lt 3; $i++) {
        try {
            $samples = (Get-Counter "\Process(*)\IO Read Bytes/sec" -ErrorAction Stop).CounterSamples
            $sum = 0.0
            foreach ($s in $samples) {
                $base = $s.InstanceName -replace "#\d+$", ""
                if ($base -like $NameLike) { $sum += [double]$s.CookedValue }
            }
            $vals += $sum
        } catch { }
        if ($i -lt 2) { Start-Sleep -Seconds 1 }
    }
    if ($vals.Count -eq 0) { return $null }
    $sorted = $vals | Sort-Object
    return $sorted[[int][Math]::Floor($sorted.Count / 2)]
}

# ---- Restore ----
if ($Restore) {
    Write-Host "恢复：倍率 1.0 + Hook 掩码 All(63)"
    Show-Results (Send-ToBridges "SETSPEED 1") "SETSPEED 1" | Out-Null
    Show-Results (Send-ToBridges "SETHOOKMASK 63") "SETHOOKMASK 63" | Out-Null
    Write-Host "注意：已冲快的虚拟时钟不会倒退，彻底恢复请重启下载客户端。"
    return
}

$presetInfo = $Presets[$Preset]
if ($Preset -eq "Custom" -and -not $ProcessPattern) {
    Write-Error "Custom 预设必须给 -ProcessPattern（正则，如 'BaiduNetdisk'）。"
    return
}
if ($TargetFactor -gt $HardCap) {
    Write-Warning "目标倍率 $TargetFactor 超过硬上限 $HardCap，已钳制。高倍率断连/CPU 空转/风控风险高，服务端限速时无收益。"
    $TargetFactor = $HardCap
}
if ($TargetFactor -lt 1.0) { Write-Error "TargetFactor 必须 >= 1.0。"; return }

Write-Host "预设：$($presetInfo.Name)  候选进程：$($presetInfo.Candidates)"
$matched = @(Get-Process -ErrorAction SilentlyContinue |
             Where-Object { $_.ProcessName -match $presetInfo.Pattern })
if ($matched.Count -eq 0) {
    Write-Warning "未找到匹配进程（$($presetInfo.Pattern)）。先启动下载客户端，或用任务管理器核对实际进程名后改 -ProcessPattern。"
} else {
    $matched | Select-Object Id, ProcessName,
        @{N = "内存MB"; E = { [Math]::Round($_.WorkingSet64 / 1MB) } } |
        Format-Table -AutoSize | Out-String | Write-Host
}
if ($ListOnly) { return }

# ---- 可选注入 ----
if ($Inject) {
    $targetPid = $Pid
    if ($targetPid -eq 0 -and $matched.Count -gt 0) { $targetPid = $matched[0].Id }
    if ($targetPid -eq 0) { Write-Error "没有可注入的 PID。"; return }
    Write-Host "注入 PID $targetPid（bridge$Arch）..."
    $ok = Show-Results (Send-ToBridges "INJECT $targetPid" -TargetArchOnly) "INJECT"
    if ($ok) { Show-Results (Send-ToBridges "ENABLE $targetPid" -TargetArchOnly) "ENABLE" | Out-Null }
    else { Write-Warning "注入失败：核对进程位数（-Arch）、权限（是否需管理员）、OpenSpeedy 是否已启动。"; return }
}

# ---- Hook 掩码 ----
$mask = $Masks[$Mode]
Write-Host "设置 Hook 掩码：$Mode = $mask"
$maskOk = Show-Results (Send-ToBridges "SETHOOKMASK $mask") "SETHOOKMASK"
if (-not $maskOk) {
    Write-Warning "掩码未生效（旧版 DLL/bridge 无 SETHOOKMASK）：将按旧版全部时间 API 缩放运行，WaitFor 超时与墙钟都会被扭曲。建议目标倍率不超过 2，或先云编译网盘补丁版。"
}

# ---- 渐进升倍率 ----
$steps = @()
$f = 1.0
while ($f -lt $TargetFactor) {
    $f = [Math]::Min($TargetFactor, [Math]::Round($f * 1.25, 3))
    $steps += $f
}
Write-Host "渐进升倍率：1.0 -> $($steps -join ' -> ')，每档停留 ${StepHoldSec}s"
Write-Host "推荐区间参考：保守 1.5-2x SleepOnly / 均衡 2-3x Netdisk / 激进 4-5x Netdisk。"

$monitorName = $null
if ($Monitor -and $matched.Count -gt 0) { $monitorName = $matched[0].ProcessName }
$bestMedian = $null
$prevFactor = 1.0

foreach ($step in $steps) {
    Write-Host ("[{0}] 倍率 -> {1}x，观察 {2}s ..." -f (Get-Date -Format "HH:mm:ss"), $step, $StepHoldSec)
    $ok = Show-Results (Send-ToBridges "SETSPEED $step") "SETSPEED $step"
    if (-not $ok) { Write-Error "SETSPEED 失败，停止升倍率。"; return }
    Start-Sleep -Seconds $StepHoldSec

    if ($monitorName) {
        $median = Get-IoReadMedian -NameLike $monitorName
        if ($null -ne $median) {
            $mib = $median / 1048576.0
            Write-Host ("  进程 IO 读中位数 {0:N2} MiB/s（含文件+网络近似）" -f $mib)
            if ($null -ne $bestMedian -and $bestMedian -gt 0 -and $median -lt 0.7 * $bestMedian) {
                Write-Warning "速率明显变差（< 最佳的 70%），回退到 ${prevFactor}x 并停止。可能是断连重试或服务端限速，结论以真实速度监测长窗口为准。"
                Show-Results (Send-ToBridges "SETSPEED $prevFactor") "SETSPEED $prevFactor" | Out-Null
                return
            }
            if ($null -eq $bestMedian -or $median -gt $bestMedian) { $bestMedian = $median }
        }
    }
    $prevFactor = $step
}

Write-Host "已升到 ${TargetFactor}x（模式 $Mode）。保持运行中；恢复执行：.\网盘预设与渐进升倍率.ps1 -Restore"
Write-Host "请用 真实速度监测.ps1 核对真实 MiB/s，不要只看客户端显示速度。"
