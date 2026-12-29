<#
.SYNOPSIS
  进程外真实速度监测（墙钟统计，不受 OpenSpeedy 时间缩放影响）。
.DESCRIPTION
  在目标进程之外，用 PDH 性能计数器 + 网卡累计字节 + 下载目录文件增长，
  按真实墙钟算 MB/s。客户端界面显示的速度在单调时钟被缩放时会失真，
  以本脚本为准。
  口径说明（重要）：
   - 进程 IO 读/写 Bytes/sec 包含文件、网络、设备全部 IO，不是纯网络流量；
     下载时 IO 读近似入站、IO 写近似落盘，但含校验/缓存读写，只作近似。
   - 网卡收/发是整机总量（含其他程序），是判断真实带宽的硬指标。
   - -WatchPath 文件增长是最接近"已下载字节"的口径（仅顶层文件，
     预分配空间的客户端会一开始就占满，增长法失效，看网卡口径）。
   - GPU 利用率走 PDH "\GPU Engine(*)\Utilization Percentage"，
     按引擎类型求和取最忙一类（同任务管理器口径）。GPU 不加速下载，
     这里只看占用。
.EXAMPLE
  .\真实速度监测.ps1 -ProcessName BaiduNetdisk -WatchPath D:\下载 -IncludeGpu
.EXAMPLE
  .\真实速度监测.ps1 -ProcessName Thunder -IntervalSec 5 -CsvPath speed.csv
.NOTES
  Windows PowerShell 5.1 / PowerShell 7 均可。未在实机验证（2026-12-29 交付）。
  第一行采样可能为 0（速率计数器需预热），看第二行起。
#>
[CmdletBinding()]
param(
    [string]$ProcessName = "BaiduNetdisk",   # 进程名（不含 .exe），支持通配符
    [int]$IntervalSec = 2,
    [int]$DurationSec = 0,                   # 0 = 一直跑，Ctrl+C 停
    [string]$WatchPath = "",                 # 下载目录（顶层文件增长）
    [string]$NicName = "*",                  # 网卡名通配符
    [switch]$IncludeGpu,
    [string]$CsvPath = ""
)

$ErrorActionPreference = "Continue"
$MiB = 1048576.0

function Get-ProcessIo {
    # 一次 Get-Counter 取全部 Process 实例，按实例名对齐 PID 与 IO 速率。
    $paths = @(
        "\Process(*)\ID Process",
        "\Process(*)\IO Read Bytes/sec",
        "\Process(*)\IO Write Bytes/sec"
    )
    try { $samples = (Get-Counter -Counter $paths -ErrorAction Stop).CounterSamples }
    catch { return @() }
    $byInst = @{}
    foreach ($s in $samples) {
        if (-not $byInst.ContainsKey($s.InstanceName)) {
            $byInst[$s.InstanceName] = @{ Pid = 0; Read = 0.0; Write = 0.0 }
        }
        if ($s.Path -like "*\ID Process")            { $byInst[$s.InstanceName].Pid   = [int]$s.CookedValue }
        elseif ($s.Path -like "*\IO Read Bytes/sec")  { $byInst[$s.InstanceName].Read  = [double]$s.CookedValue }
        elseif ($s.Path -like "*\IO Write Bytes/sec") { $byInst[$s.InstanceName].Write = [double]$s.CookedValue }
    }
    $rows = @()
    foreach ($inst in $byInst.Keys) {
        # 实例名形如 baidunetdisk 或 baidunetdisk#1，去掉 #n 后缀再匹配
        $base = $inst -replace "#\d+$", ""
        if ($base -like $ProcessName) {
            $rows += [pscustomobject]@{
                Instance = $inst; Pid = $byInst[$inst].Pid
                ReadBps = $byInst[$inst].Read; WriteBps = $byInst[$inst].Write
            }
        }
    }
    return $rows
}

function Get-NicTotals {
    try {
        $stats = Get-NetAdapterStatistics -Name $NicName -ErrorAction Stop
        $rx = ($stats | Measure-Object -Property ReceivedBytes -Sum).Sum
        $tx = ($stats | Measure-Object -Property SentBytes -Sum).Sum
        return @{ Rx = [double]$rx; Tx = [double]$tx }
    } catch { return $null }
}

function Get-WatchBytes {
    if (-not $WatchPath -or -not (Test-Path -LiteralPath $WatchPath)) { return $null }
    $sum = (Get-ChildItem -LiteralPath $WatchPath -File -ErrorAction SilentlyContinue |
            Measure-Object -Property Length -Sum).Sum
    if ($null -eq $sum) { return 0.0 }
    return [double]$sum
}

function Get-GpuPercent {
    try {
        $samples = (Get-Counter "\GPU Engine(*)\Utilization Percentage" -ErrorAction Stop).CounterSamples
    } catch { return $null }
    $byType = @{}
    foreach ($s in $samples) {
        if ($s.InstanceName -match "engtype_([A-Za-z0-9]+)") {
            $t = $Matches[1]
            if (-not $byType.ContainsKey($t)) { $byType[$t] = 0.0 }
            $byType[$t] += [double]$s.CookedValue
        }
    }
    if ($byType.Count -eq 0) { return $null }
    $max = ($byType.Values | Measure-Object -Maximum).Maximum
    if ($max -gt 100) { $max = 100 }
    return [double]$max
}

Write-Host "真实速度监测：进程=$ProcessName 间隔=${IntervalSec}s（Ctrl+C 停；首行可能为 0）"
Write-Host "口径：进程IO含文件+网络近似值；网卡为整机总量；文件增长仅顶层文件。"
$header = "时间,进程IO读MiB/s,进程IO写MiB/s,网卡收MiB/s,网卡发MiB/s,文件增长MiB/s,GPU%"
if ($CsvPath) { $header | Out-File -FilePath $CsvPath -Encoding utf8 }

$sw = [System.Diagnostics.Stopwatch]::StartNew()
$prevNic = Get-NicTotals
$prevWatch = Get-WatchBytes
$prevT = $sw.Elapsed.TotalSeconds
$readWindow = New-Object System.Collections.Generic.List[double]

while ($true) {
    Start-Sleep -Seconds $IntervalSec
    $nowT = $sw.Elapsed.TotalSeconds
    $dt = $nowT - $prevT
    if ($dt -le 0) { $dt = $IntervalSec }

    $io = Get-ProcessIo
    $ioRead = 0.0; $ioWrite = 0.0
    foreach ($r in $io) { $ioRead += $r.ReadBps; $ioWrite += $r.WriteBps }
    $ioReadMiB = $ioRead / $MiB; $ioWriteMiB = $ioWrite / $MiB
    $readWindow.Add($ioReadMiB)
    if ($readWindow.Count -gt 10) { $readWindow.RemoveAt(0) }
    $avgRead = ($readWindow | Measure-Object -Average).Average

    $nic = Get-NicTotals
    $nicRxMiB = $null; $nicTxMiB = $null
    if ($nic -and $prevNic) {
        $nicRxMiB = [Math]::Max(0, $nic.Rx - $prevNic.Rx) / $dt / $MiB
        $nicTxMiB = [Math]::Max(0, $nic.Tx - $prevNic.Tx) / $dt / $MiB
    }
    $prevNic = $nic

    $watch = Get-WatchBytes
    $watchMiB = $null
    if ($null -ne $watch -and $null -ne $prevWatch) {
        $watchMiB = [Math]::Max(0, $watch - $prevWatch) / $dt / $MiB
    }
    $prevWatch = $watch
    $prevT = $nowT

    $gpu = $null
    if ($IncludeGpu) { $gpu = Get-GpuPercent }

    $ts = Get-Date -Format "HH:mm:ss"
    $line = "{0}  进程IO 读 {1,7:N2} 写 {2,7:N2} MiB/s (读10窗均 {3:N2})" -f $ts, $ioReadMiB, $ioWriteMiB, $avgRead
    if ($null -ne $nicRxMiB) { $line += "  网卡 收 {0,7:N2} 发 {1,6:N2}" -f $nicRxMiB, $nicTxMiB }
    if ($null -ne $watchMiB) { $line += "  文件增长 {0,7:N2}" -f $watchMiB }
    if ($null -ne $gpu)      { $line += "  GPU {0:N0}%" -f $gpu }
    if ($io.Count -eq 0)     { $line += "  [未找到进程 $ProcessName]" }
    Write-Host $line

    if ($CsvPath) {
        "{0},{1:N3},{2:N3},{3},{4},{5},{6}" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss"),
            $ioReadMiB, $ioWriteMiB,
            $(if ($null -ne $nicRxMiB) { "{0:N3}" -f $nicRxMiB } else { "" }),
            $(if ($null -ne $nicTxMiB) { "{0:N3}" -f $nicTxMiB } else { "" }),
            $(if ($null -ne $watchMiB) { "{0:N3}" -f $watchMiB } else { "" }),
            $(if ($null -ne $gpu) { "{0:N1}" -f $gpu } else { "" }) |
            Out-File -FilePath $CsvPath -Append -Encoding utf8
    }

    if ($DurationSec -gt 0 -and $sw.Elapsed.TotalSeconds -ge $DurationSec) { break }
}
