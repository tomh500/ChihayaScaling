<p align="center"><img src="ChihayaScaling.png" width="88" alt="ChihayaScaling"></p>
<h1 align="center">ChihayaScaling</h1>
<p align="center">Windows 实时插帧与画面缩放</p>

<p align="center">
  <a href="https://github.com/tomh500/ChihayaScaling/releases/latest"><img src="https://img.shields.io/github/v/release/tomh500/ChihayaScaling?style=flat-square&labelColor=57606a&color=0d9488&label=release" alt="稳定版"></a>
  <a href="https://github.com/tomh500/ChihayaScaling/releases"><img src="https://img.shields.io/github/downloads/tomh500/ChihayaScaling/total?style=flat-square&labelColor=57606a&color=0d9488&label=downloads" alt="累计下载量"></a>
  <a href="https://github.com/tomh500/ChihayaScaling/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/tomh500/ChihayaScaling/ci.yml?branch=base&style=flat-square&labelColor=57606a&label=CI" alt="Windows CI"></a>
  <a href="https://github.com/getflyhigh/flyhigh-engine"><img src="https://img.shields.io/badge/uses-FlyHigh-1c1c1f?style=flat-square&labelColor=57606a" alt="FlyHigh"></a>
  <img src="https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0078d4?style=flat-square&labelColor=57606a" alt="Windows 10/11 x64">
  <img src="https://img.shields.io/badge/GPU-DirectX%2011%2F12-1c1c1f?style=flat-square&labelColor=57606a" alt="DirectX 11/12">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Nina%201.0-1c1c1f?style=flat-square&labelColor=57606a" alt="Nina License 1.0"></a>
</p>

### FluxScale 实验插帧

Windows 版可选择 FSFG Base R3、Lite R3 和 Pro R3。请将 [FluxScale 0.2.9 的对应模型目录](https://github.com/kldhsh123/FluxScale/tree/040965a432602255351f8f4460be448b2ede4d25/models) 中的 `graph.json`、`manifest.json` 和 `motion.bin` 分别放到程序同级的 `models/fsfg-base/`、`models/fsfg-lite/` 或 `models/fsfg-pro/`。权重由 kldhsh123 按 [CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/) 单独授权，商业使用须另获许可。便携包不附带这些模型。Pro R3 暂无单独验证的 Plus 优化，开关两种状态均使用兼容实现。

Frayxel 0.7.5 支持固定 2× 至 6× 和自适应目标帧率。纯光流可使用 scRGB HDR，需启用 HDR 与 Native HDR；Vulkan 还要求显示表面支持线性 scRGB。AI 保持 DirectX 11、2×、SDR。GPU 优先级可选 High 或 Realtime，默认 High，需主动开启。

快速模式默认使用 240p 运动估计，其他模式默认使用 480p。降低运动估计分辨率可以减少计算量，可能增加运动边缘的重影。高负载下 4 倍插帧可能达不到目标帧率。提高 GPU 优先级可能降低游戏原生帧率，默认关闭，开启时可能需要管理员授权。

### AMD FSR 3.1.6 实验功能

支持该组件的 Windows x64 构建中，可在插帧模型里选 AMD FSR 3.1.6 2 倍，在缩放滤镜里选 AMD FSR 3.1.6 时域超分。两项独立，可同时打开。选择时界面切到 DX12 和 SDR。原有 FSR 1 仍可选。

桌面捕获只能提供画面。程序从相邻帧估算运动，使用平面深度，无法获取游戏相机抖动。在遮挡、粒子、细字和快速移动场景可能重影或闪烁。输出小于输入时按原尺寸重建再缩小。单用 AMD 插帧时，生成帧与原始帧一起经过所选空间滤镜。与 FlyHigh 插帧搭配时，FSR 3 超分只处理真实帧，FlyHigh 中间帧使用线性缩放。

<p align="center"><a href="https://github.com/tomh500/ChihayaScaling/releases/latest">下载稳定版</a> · <a href="https://github.com/tomh500/ChihayaScaling/releases/download/nightly/ChihayaScaling-nightly-x64.zip">下载 Nightly</a> · <a href="https://github.com/tomh500/ChihayaScaling/releases/tag/nightly">历史构建</a> · <a href="CONTRIBUTING.md">从源码构建</a> · <a href="https://github.com/tomh500/ChihayaScaling/issues">反馈问题</a></p>

<p align="center"><a href="https://discord.gg/Z5hmQRwTdu">Discord 支持群</a> · <a href="https://qun.qq.com/universal-share/share?ac=1&amp;authKey=yZVbvTB%2BfQXwaTQyE0Dtaflr%2BuDYPtPYhcwtLoep1BmNCYchdJJrWnGAOx9mdyiq&amp;busi_data=eyJncm91cENvZGUiOiI1ODU0NTgyNzAiLCJ0b2tlbiI6InFvZ0JYWUxBYzE2aXJCU2lLa1ZBK2Q4dUowZWtDWUJoM05oYWxEYk5IUTNNRHFJOGdVUi9iT2NHSVBMSjlMZ3AiLCJ1aW4iOiIxNzUxODIzNTc0In0=&amp;data=2pwzEJrTe5mBbEKHd7JtWLdEM_W3ivYZOi2hK4IsYXtiwb-d6v96t-KEYPo0sO1tO8eYZn7hgcfOm5d4olr5Kw&amp;svctype=4&amp;tempid=h5_group_info">QQ 群 585458270</a></p>

ChihayaScaling 为窗口化游戏、视频和桌面应用提供实时插帧与缩放。你可以分别调整插帧和缩放参数，在独立窗口预览效果，或全屏显示，并为不同游戏保存配置。

<h2 align="center">性能对比</h2>
<h3 align="center">DX11 · DX11 Enhanced · DX12 · Vulkan</h3>

<p align="center"><a href="ComparisonEmbedded.png"><img src="ComparisonEmbedded.png" width="680" alt="全模型、四种渲染后端的普通与 Plus 插帧性能对比"></a></p>
<p align="center">同模型以 FluxScale 为 100%，百分比越高越快；RIFE 单列本地 GPU 耗时，毫秒越低越好。图中保留历史实测，不包含默认关闭的实验候选。</p>

## 快速开始

使用 Windows 10 2004 或更新版本的 x64 系统，建议先更新显卡驱动。

1. 在 [Releases](https://github.com/tomh500/ChihayaScaling/releases/latest) 下载安装程序。体验开发版时，请将 Nightly ZIP 完整解压，保留程序旁的 `models` 目录。
2. 将游戏切换到窗口或无边框模式。在 ChihayaScaling 中刷新窗口列表，选择游戏。
3. 选择「平衡」和 WGC，切到「独立预览窗口」，点击「开始」。确认画面正常后再切换到全屏。
4. 点击「添加当前游戏」，调整参数后点击「保存配置」。需要在游戏中控制启停时，在「输入与快捷键」中启用全局快捷键。

## Lossless Scaling 实验性接入

首次启动时选择「试试」，或在「设置」中启用 Lossless Scaling。选择「不了」或关闭弹窗后，程序不会检查 Steam。选择保存在 `%LOCALAPPDATA%\ChihayaScaling\settings.yml`。成功后写入 `LosslessEnabled: true` 和 Steam 库目录 `LosslessLibrary`。再次启动时，程序在后台优先验证缓存位置，失败才重新读取 `libraryfolders.vdf`。成功后增加 LSFG 3.1、LSFG 2 和 LS 系列缩放滤镜。3.3.0.0 另提供 LSFG 4.0。关闭开关会清除路径并移除这些选项。

选择 LS1 等滤镜后，可关闭插帧或搭配 LSFG。本机 3.3.0.0 在 WGC 动态测试中已验证 LS1 放大、LSFG 3.1 和 LSFG 4.0 固定二倍插帧。DXGI 已验证 3.1、4.0 固定二倍的呈现持续更新，尚未逐帧核验 DXGI 图像。其他组合仍需验证。状态栏尺寸来自 DLL 回调，连续 3 秒没有检测到 GPU 活动时会提示。可用停止热键结束会话。

仅支持 Windows x64 上已核对的 Steam 版 3.2.2.0（构建 19655272）和 3.3.0.0（构建 27515791）。`Lsfg.cpp` 的 `verifyLossless` 返回整数状态，安装检查集中在 `verifyInstallation`。程序比对 Steam 当前本地账号、`userdata` 和应用 993090 的安装清单 `LastOwner`。这些记录无法证明当前账号的购买授权。程序不读取登录令牌，不保存账号，也不随包提供 Lossless Scaling 文件。

原版 Windows 宿主必须嵌入 `ChihayaScaling.manifest` 的系统兼容性声明。可用 `--lsfg-check` 进行无窗口检查，包括 DLL 对 Windows 构建号 19041 的检查。初始化和每次启动会话都在独立子进程内检查 `Lossless.dll` 的 SHA-256、导出函数和初始化结果。该接口由 Lossless Scaling 负责捕获、缩放、插帧与输出，不能叠加 FlyHigh、HUD 保护或预览。版本不匹配时请切换到 FlyHigh。更新支持范围前需要重新核对接口。

### 工作草案中的本地 LSFG 管线

在 Windows x64 上选择「预览 - 最新」工作草案，启用已核验的 Steam 版 3.3.0.0，再打开「为性能优化」。选择 WGC、SDR、固定倍率和 LSFG 2、3.1 或 4.0，关闭 LS 系列缩放滤镜，即可用现有渲染器选项启动本地管线。程序从本机已核验的文件读取计算着色器，使用 ChihayaScaling 捕获、调度和呈现。建议先用 DX11 或 DX11 Enhanced。

- DX11 Enhanced 使用 DX11 计算、DX12 呈现。设备允许时，Plus 直接写入共享呈现纹理。DX12 原生计算仍属实验选项，在部分像素上与 DX11 有明显差异。Vulkan 使用 DX11 计算和 CPU 中转呈现。
- 本地会话中可在运行或暂停时切换普通模式和 Plus。若要使用原版宿主，停止会话并关闭「为性能优化」后重新启动。正式标准、旧版安装、LS 缩放、HDR 和自适应倍率保留原版路径。本地建图不可用时会尝试回到原版宿主并提示。
- 引擎协议可在工作草案的 `start` 请求中显式传入 `"ls_native": true`，普通与 Plus 仍由 `plus_optimizations` 决定。成功时查看 `generation.ls_graph`、`generation.weight_hash`、`compute_api` 和 `present_api`。回退时查看 `ls_native_fallback`。没有有效分段计时的字段为 `null`。


| 返回值 | 含义 |
| --- | --- |
| 0 | 初始化成功 |
| 1 / 2 / 3 | 缺少 Steam、库索引不可读或未找到完整安装记录 |
| 4 / 5 | 当前账号不可用或与安装记录不匹配 |
| 6 / 7 / 8 / 9 | 文件缺失、版本不支持、加载失败或初始化失败 |
| 10 / 11 | 子进程异常或超时 |

构建时可追加 `/p:SteamHelperRoot=你的SteamHelper源码目录`，直接编译其中的 `SteamHelper.cpp`，未指定时使用系统注册表和目录检查。`pwsh -File tests/Ui.ps1 -Lsfg` 需要本机已有兼容安装且 Steam 已登录，使用临时配置测试弹窗、重启、路径恢复、模型切换和进程隔离。

## 快速预设

| 预设 | 适用场景 | 主要设置 |
| --- | --- | --- |
| 平衡 | 首次使用、日常游戏 | FG2、固定 2×、性能模式 |
| 竞技 | 快速转动视角 | FG2、固定 2×、关闭垂直同步，可能出现撕裂 |
| 休闲 | 更看重画面细节 | FG2、自适应插帧，目标 120 FPS |
| 视频 | 电影、动画 | FG2、固定 2×，24 FPS 输入对应 48 FPS 目标输出 |

## 性能与捕获

在「帧生成」标题旁可以选择 FlyHigh 或 [Frayxel](NOTICE-Frayxel.txt)。Frayxel 标准版和性能版支持固定 2、3、4 倍，DirectX 11 另有大范围运动、像素画和固定 2 倍的 AI 模型。Frayxel 目前仅支持 SDR。DirectX 11 模式通过 D3D11On12 运行，需要支持 DirectX 12 的设备。Windows Vulkan 版用 GDI 捕获客户区。

插帧会增加 GPU 负载，也可能增加延迟。监控中的 FPS 表示画面提交速率，游戏仍按原有频率响应输入。显卡满载时，可以先限制游戏帧率，给插帧留出时间。

**WGC** 直接捕获指定窗口，支持独立光标和实验性 scRGB HDR。**DXGI** 截取桌面上的客户区，遮挡游戏的窗口也会出现在画面中。使用 DXGI 时，请让游戏完整位于同一台未旋转的显示器内。

## 开发与致谢

本项目用 C++20 和 [NinaUI](https://github.com/tomh500/NinaUI) 移植 [FluxScale](https://github.com/kldhsh123/FluxScale)，采用 [FlyHigh](https://github.com/getflyhigh/flyhigh-engine) 的模型与着色器。构建和测试方法见[开发指南](CONTRIBUTING.md)。

请查阅[项目许可](LICENSE)、[第三方声明](NOTICE.txt)、[模型许可](https://github.com/getflyhigh/flyhigh-engine/blob/f1c4db41bcc291429d3142b73ff17f2dc55eb02a/models/WEIGHTS_LICENSE.md)和[隐私政策](PRIVACY.txt)。
