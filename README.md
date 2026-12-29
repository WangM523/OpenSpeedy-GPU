# OpenSpeedy-GPU
二次优化版，基于原版 OpenSpeedy（作者 game1024）

# OpenSpeedy 二次优化版说明（非原版官方发布）

> **原版来源**：本仓库是基于开源项目 **OpenSpeedy** 的**二次优化版**，
> 不是原版的官方发布，也不是原创作品。
> - 原版作者：**game1024**
> - 原版主页：<https://github.com/game1024/OpenSpeedy>
> - 本优化版基于原版 **3.5.1** 修改。
>
> 感谢原版作者 game1024 的开源工作。程序内 About 页面保留原版作者
> game1024 与原版主页 game1024/OpenSpeedy 的标注，未作抹除或替换。
> 原版问题与官方版本请以原版主页为准；本仓库的改动引发的问题与原版无关。

## 本优化版的改动清单

在原版 3.5.1 基础上，本仓库主要做了以下二次优化：

1. **seqlock 无锁时钟**：时间缩放热路径改用 seqlock 无锁读取，
   降低 Hook 每次调用的开销（`ci/speedpatch.cpp` 及 `optimized/` 下的
   `seq_clock.h` 等）。
2. **GPU 占用监测 CLI**：新增只读的 GPU 占用监测工具
   `gpu_monitor_cli.exe`（源码 `tools/gpu_monitor_cli.cpp`，基于 PDH），
   仅用于查看占用，不参与加速。
3. **网盘预设**：新增百度网盘 / 迅雷等下载客户端的进程预设与档位数据
   （`presets/netdisk-presets.json`）。
4. **渐进升倍率**：新增渐进升倍率 / 自动回退脚本
   `tools/网盘预设与渐进升倍率.ps1`，从 1.0x 逐档升、速率变差自动回退。
5. **Hook 掩码**：DLL 新增 Hook 选择性掩码（`SP_SetHookMask/SP_GetHookMask`），
   可只缩放部分时间 API；bridge 与 Tauri 侧新增对应管道命令
   （`SETHOOKMASK/GETHOOKMASK`、`bridge_set_hook_mask/bridge_get_hook_mask`）。
6. **真实速度监测**：新增进程外墙钟真实速度监测脚本
   `tools/真实速度监测.ps1`，用网卡收发字节与文件增长判断是否真的变快，
   可选附带 GPU 占用显示。

网盘相关文档见 [`docs-netdisk/使用说明.md`](docs-netdisk/使用说明.md) 与
[`docs-netdisk/构建说明.md`](docs-netdisk/构建说明.md)。

## 诚实说明：GPU 不能加速下载带宽

- **GPU 加速不了下载带宽，也加速不了时间 Hook**（时间缩放是标量乘加，
  GPU 往返延迟反而慢几个数量级）。本仓库名字里的 "GPU" 指的是 GPU
  占用**监测**，不是 GPU 加速下载。
- 本优化只做**本地进程时间缩放**：让下载客户端以为时间过得快，从而放宽
  它自己的本地限速节奏（睡眠 / 定时器 / 令牌桶回填）。
- **服务端限速**（账号档位、服务器下发配额）时，升多少倍都不会变快，
  只会增加断连、CPU 空转和风控概率。是否真的变快，请用真实速度监测
  看网卡收字节 / 文件增长，不要看客户端自己显示的速度。
- 不绕过账号权限、付费校验、验证码或加密；只动本地进程时钟。

## 许可证

- 本仓库保留原版的 **GNU General Public License v3.0（GPLv3）** 许可证
  与原版版权声明（见仓库根目录 `LICENSE`），二次优化的改动同样以
  GPLv3 发布。
- 分发本优化版或其修改版时，须遵守 GPLv3：保留版权与许可证声明、
  提供对应源码、标注改动，不得冒充原版或原版作者发布。

## 仓库构成与构建路线

本仓库是「补丁 + 来源标注」仓库，不含原版源码树。GitHub Actions
构建时从原版 https://github.com/game1024/OpenSpeedy 拉取 pinned
commit `bd702798bb359c965338c7fbd227c8469666c068`（版本 3.5.1；
tag `3.5.1` 为 `43a3ed93c32342efee1956b3170eddb274dd9624`，补丁基于其后
含 ARM64 支持的 master），把本仓库补丁文件叠加覆盖到原版源码树上再
构建打包。编译产物来自原版源码 + 本仓库补丁，来源透明。详见
[`docs-netdisk/构建说明.md`](docs-netdisk/构建说明.md) 与
[`ATTRIBUTION.md`](ATTRIBUTION.md)。
