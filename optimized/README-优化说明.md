# OpenSpeedy-GPU（优化分支说明，合并进 README）

Fork of [game1024/OpenSpeedy](https://github.com/game1024/OpenSpeedy) v3.5.1, GPL-3.0.

## Can the GPU accelerate speed scaling? No.

Each hooked time call is one scalar multiply-add (`virt + factor*(now-real)`),
done by the CPU in nanoseconds. Routing it through the GPU would add a
PCIe/driver round-trip (microseconds to milliseconds) — roughly 1000x slower —
and QPC is called hundreds to thousands of times per frame. So this fork does
the two things that actually help:

1. **Lock-free time-hook hot path** (`seq_clock.h`): the clock anchor lives in
   a seqlock snapshot; readers never take the old `shared_mutex`, read the
   speed factor once, and sample the real clock once. Rebase-on-factor-change
   semantics are unchanged (continuous, no jump), plus a per-thread
   monotonicity clamp. Measured on Linux: reproducible `tests/bench_compare.cpp`: 6.0 ns/call single-thread,
   5.5 at 8 threads, vs 13.8 / 161 ns for the shared_lock path
   (aggregate throughput, excluding factor read and clock sampling).
   Concurrency test (8 readers, factor flipping 1x<->3x every 50us): zero
   clock regressions. Windows on-machine benchmark pending.
2. **GPU utilization monitor** (`gpu_monitor.h`): read-only PDH counters
   (`\GPU Engine(*)\Utilization Percentage`) for the UI to show so users can see
   whether the GPU became the bottleneck after speeding up. No injection, no
   render-path hook. FPS is not provided (would need a Present hook).
   Not yet verified on a real Windows machine.

Present frame pacing is intentionally not implemented (anti-cheat/overlay
risk). No anti-cheat bypass, no online-cheating features. Source only, no
prebuilt binaries. GPL-3.0.
