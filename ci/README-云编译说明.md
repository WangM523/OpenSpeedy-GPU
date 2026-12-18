# OpenSpeedy-GPU 云编译说明

## 上传放置路径（仓库 WangM523/OpenSpeedy-GPU 根目录）

| 本地文件 | 仓库路径 |
|---|---|
| `ci/.github/workflows/build-optimized.yml` | `.github/workflows/build-optimized.yml` |
| `ci/speedpatch.cpp` | `ci/speedpatch.cpp` |
| `ci/README-云编译说明.md` | `ci/README-云编译说明.md` |

前提：仓库已有上游源码与 `optimized/` 补丁包（含 `optimized/src-bridge/speedpatch/seq_clock.h`、`optimized/tests/seq_clock_test.cpp`）。

## 编译流程（GitHub Actions, windows-latest）

1. 装 Node 20、Rust stable + `i686-pc-windows-msvc` target（MSVC/CMake/WebView2 为 runner 预装）。
2. 应用补丁：`seq_clock.h` → `src-bridge/speedpatch/`；`ci/speedpatch.cpp` 覆盖 `src-bridge/speedpatch/speedpatch.cpp`。
3. MSVC 编译并运行 `seq_clock_test`。
4. `npm ci` → `npm run tauri -- build --no-bundle`。`src-tauri/build.rs` 自动用 CMake 编 `speedpatch32/64.dll`、用 cargo 编 `bridge32/64.exe` 并拷到 `src-tauri/binaries/`。
5. 打包 `OpenSpeedy-GPU-portable.zip`（openspeedy.exe + bridge32/64.exe + speedpatch32/64.dll + LICENSE）并上传为 artifact。

触发：手动 `workflow_dispatch`，或 push 到 master/main 且相关路径变更。产物在 Actions 运行页的 Artifacts 下载。

## 优化范围与未接线项

- 本次云编译只含热路径优化：6 个时钟 Hook（timeGetTime / GetTickCount / GetTickCount64 / QueryPerformanceCounter / GetSystemTimeAsFileTime / GetSystemTimePreciseAsFileTime）改 seqlock 无锁时钟；GetMessageTime 与等待类 Hook 不变；DllMain 先 seed 后装 Hook。
- GPU 不能加速时间 Hook（标量乘加，GPU 往返慢 3 个数量级）。`gpu_monitor.h` 仅保留源码，未接线（无 Tauri command/UI，未链 pdh.lib）；上游已依赖 hypomnesis（nvml/dxgi/pdh）做 GPU 监控。
- 未验证：Windows 实机长跑冒烟、PDH 对照任务管理器、32 位游戏注入。云编译通过不等于实机验证通过。
- 语义变化：FILETIME 墙钟带每线程单调钳制，系统时间被 NTP 向后校正时该线程返回值短暂冻结至真实时间追上（上游无此行为）。
- 便携包不含 WebView2 运行时，Win10 旧机器缺失时需先装 WebView2 Runtime；正式发布前另跑完整 bundle。
- "采样一次、读倍率一次"指快路径；倍率变化的重锚路径会再采样一次取锁内新鲜样本。
- 仓库不要提交 `src-tauri/binaries/`，避免陈旧二进制混入打包。
