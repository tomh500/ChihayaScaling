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

### AMD FSR 3.1.6 实验功能

支持该组件的 Windows x64 构建中，可在插帧模型里选 AMD FSR 3.1.6 2 倍，在缩放滤镜里选 AMD FSR 3.1.6 时域超分。两项独立，可同时打开。选择时界面切到 DX12 和 SDR。原有 FSR 1 仍可选。

桌面捕获只能提供画面。程序从相邻帧估算运动，使用平面深度，无法获取游戏相机抖动。在遮挡、粒子、细字和快速移动场景可能重影或闪烁。输出小于输入时按原尺寸重建再缩小。单用 AMD 插帧时，生成帧与原始帧一起经过所选空间滤镜。与 FlyHigh 插帧搭配时，FSR 3 超分只处理真实帧，FlyHigh 中间帧使用线性缩放。

<p align="center"><a href="https://github.com/tomh500/ChihayaScaling/releases/latest">下载稳定版</a> · <a href="https://github.com/tomh500/ChihayaScaling/releases/download/nightly/ChihayaScaling-nightly-x64.zip">下载 Nightly</a> · <a href="https://github.com/tomh500/ChihayaScaling/releases/tag/nightly">历史构建</a> · <a href="CONTRIBUTING.md">从源码构建</a> · <a href="https://github.com/tomh500/ChihayaScaling/issues">反馈问题</a></p>

<p align="center"><a href="https://discord.gg/Z5hmQRwTdu">Discord 支持群</a> · <a href="https://qm.qq.com/cgi-bin/qm/qr?k=7rvmrvR100Is9aAp0ZsjmfiG7e0Cv6ZB&amp;jump_from=webapi&amp;authKey=mEN/epjvPHcT+Sb61/XO0Mi5egs2xJBhZm9Wm5MmgEWrpNa0ZOY3fzUf+pvqfijD">QQ 群 330316577</a>（临时借用，归属 <a href="https://github.com/kldhsh123">kldhsh123</a>）</p>

ChihayaScaling 为窗口化游戏、视频和桌面应用提供实时插帧与缩放。你可以分别调整插帧和缩放参数，在独立窗口预览效果，或全屏显示，并为不同游戏保存配置。

<h2 align="center">性能对比</h2>
<h3 align="center">DX11 · DX11 Enhanced · DX12 · Vulkan</h3>

<p align="center"><a href="ComparisonEmbedded.png"><img src="ComparisonEmbedded.png" width="680" alt="四种渲染后端的插帧 GPU 耗时中位数与历史测试结果"></a></p>
<p align="center">图中为历史测试数据。GPU 耗时越短越好，实际帧率还取决于输入分辨率、显卡负载和目标刷新率。</p>

## 快速开始

使用 Windows 10 2004 或更新版本的 x64 系统，建议先更新显卡驱动。

1. 在 [Releases](https://github.com/tomh500/ChihayaScaling/releases/latest) 下载安装程序。体验开发版时，请将 Nightly ZIP 完整解压，保留程序旁的 `models` 目录。
2. 将游戏切换到窗口或无边框模式。在 ChihayaScaling 中刷新窗口列表，选择游戏。
3. 选择「平衡」和 WGC，切到「独立预览窗口」，点击「开始」。确认画面正常后再切换到全屏。
4. 点击「添加当前游戏」，调整参数后点击「保存配置」。需要在游戏中控制启停时，在「输入与快捷键」中启用全局快捷键。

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
