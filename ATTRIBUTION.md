# Attribution

This repository is a **modified, secondary-optimization fork** of the
open-source project **OpenSpeedy**. It is **not** an official release of
the original project and is not presented as original work.

- Original author: **game1024**
- Original project: <https://github.com/game1024/OpenSpeedy>
- This fork is based on upstream version **3.5.1**.

Thanks to game1024 for the original open-source work. The in-app About
page keeps the original author (game1024) and homepage
(game1024/OpenSpeedy) attribution. For upstream releases and issues,
please refer to the original project; problems introduced by this
fork's changes are not the upstream project's responsibility.

## Changes in this fork

1. **Seqlock lock-free clock**: the time-scaling hot path reads via a
   seqlock to reduce per-call Hook overhead.
2. **GPU utilization monitor CLI**: a read-only `gpu_monitor_cli.exe`
   (source: `tools/gpu_monitor_cli.cpp`, PDH-based) for viewing GPU
   utilization only; it does not accelerate anything.
3. **Netdisk presets**: process presets and factor tiers for download
   clients such as Baidu Netdisk / Thunder
   (`presets/netdisk-presets.json`).
4. **Gradual factor ramp**: `tools/网盘预设与渐进升倍率.ps1` ramps the
   factor step by step from 1.0x with automatic fallback when the real
   rate gets worse.
5. **Hook mask**: the DLL gains a selective Hook mask
   (`SP_SetHookMask/SP_GetHookMask`) so only some time APIs are scaled,
   with matching bridge/Tauri commands.
6. **Real-speed monitor**: `tools/真实速度监测.ps1` measures wall-clock
   throughput outside the target process (NIC bytes / file growth),
   optionally showing GPU utilization.

## Honest note: GPU cannot accelerate download bandwidth

The GPU cannot accelerate download bandwidth or the time Hook (time
scaling is scalar arithmetic; GPU round-trips are orders of magnitude
slower). "GPU" in this fork's name refers to GPU utilization
**monitoring**, not GPU-accelerated downloading. This fork only scales
the local process clock; server-side rate limits (account tiers,
server quotas) cannot be bypassed by raising the factor. It does not
bypass account permissions, payment checks, captchas, or encryption.

## License

This fork retains the original **GNU General Public License v3.0
(GPLv3)** license and the original copyright notices (see `LICENSE`
in the repository root); modifications in this fork are likewise
released under GPLv3. Redistribution must comply with GPLv3: keep
copyright and license notices, provide corresponding source, mark
changes, and do not present this fork as the original project or as
released by the original author.
