# Linux / Vulkan

这个版本在 Ubuntu 26.04 amd64 上提供原生 NinaUI 窗口、X11 / XWayland 窗口捕获和 Vulkan 缩放预览。支持双线性、最近邻、自适应锐化、Lanczos Plus、双三次、FSR 1 和 NIS。输出倍率为 1、2 或 3，按屏幕可用尺寸等比限制。源窗口需保持映射，缩放期间可切换算法，按 Esc 或关闭预览结束。改变源窗口尺寸后需要重新开始。

仅支持有 `DISPLAY` 的桌面会话。Wayland 原生窗口需要额外的门户和 PipeWire 捕获支持。Linux 版还没有 Windows 版的模型插帧、HDR、配置管理和监控功能。

## 构建和分发

已验证的依赖为 G++ 15、CMake 4.2、NinaUI 1.0.2 源码、GTK 4.22、Xlib、XComposite、Xext 和 Vulkan 1.4 开发文件。使用已有的 NinaUI 源码目录。构建 DEB 还需要 `dpkg-dev`。安装 `glslang-tools` 后用以下命令启用全部滤镜。缺少编译器时可以显式指定 `-DCHI_FILTERS=OFF` 只构建双线性与最近邻。

```sh
bash build.sh g++
```

`build.sh` 调用 `BuildForLinux.sh`，默认从同级 `../NinaUI` 读取源码。其他位置可用 `NINA_SOURCE=/path/to/NinaUI bash build.sh g++`，或在 `build/nina-source.txt` 写一行 Linux 路径。Windows 的 `build.bat g++` 需要 WSL，它在发行版内执行同一脚本。可用 `CHIHAYA_WSL` 或 `build/wsl-distro.txt` 指定发行版。Windows 原生包继续用 Visual Studio 打开 `ChihayaScaling.slnx` 生成。
产物在 `build/linux`。两种包均在 Linux `/tmp` 创建临时目录，避免 WSL 的 Windows 挂载路径把系统目录打包成全员可写。打包完成后清理临时目录。

- `ChihayaScaling-linux-x86_64.tar.gz` 解压后在目录内运行 `./ChihayaScaling`。保留旁边的 `strings.tsv`。ELF 动态链接系统 GTK4、Vulkan、X11 等运行库，需安装适配显卡的 Vulkan 驱动。
- `chihayascaling_0.1.0_amd64.deb` 可用 `sudo apt install ./chihayascaling_0.1.0_amd64.deb` 安装，之后运行 `ChihayaScaling`。程序从可执行文件相对路径 `../share/chihayascaling/strings.tsv` 读取语言资源。包依赖由 `dpkg-shlibdeps` 生成。

## 实现

Linux 使用 `glslangValidator` 将项目已有的 `Scaling.hlsl` 编译成 SPIR-V 数组，嵌入 ELF。`VulkanFilters.h` 使用 Vulkan 图形管线绘制全屏三角形，FSR 1 先执行 EASU 再执行 RCAS，NIS 从 `Phases.h` 读取与 Windows 相同的系数。自适应锐化、FSR 和 NIS 支持实时调整强度。运行时无需 Wine、DirectX 或着色器编译器。

`LinuxMain.cpp` 使用 NinaUI 控件和 GTK4 事件循环。单独的 X11 连接用于枚举窗口、通过 XComposite 获取窗口像素和创建 Vulkan 输出窗口。优先使用 MIT-SHM，无法使用时回退到 XGetImage。没有 XComposite 时直接读取可见窗口，遮挡可能影响结果。播放线程负责采集和呈现，关闭时先停止线程再释放窗口。

`VulkanOutput.cpp` 使用 Win32 或 Xlib 表面、BGRA8 上传缓冲和 Vulkan 交换链。Windows 通过 GDI 获取客户区像素，由 `VulkanGraph.h` 在 GPU 上执行 FlyHigh 插帧。Linux 暂只接入共享缩放和呈现部分。

## 本地验证

2026-12-18，基点 `d9b5330`。

| 环境 | 已观察结果 |
| --- | --- |
| WSL Ubuntu 26.04.1，Wine 10 独立前缀 | 原有 Windows x64 Release 副本通过 `--smoke`，`--engine` 返回协议 1。`list_windows` 为空，`adapters` 返回 Wine 报告的 GTX 470，`shutdown` 返回 idle。未验证 Wine 下实际游戏捕获。 |
| WSLg，原生 ELF 和 DEB | 解包后从不同工作目录启动，按 PID 查到两个发行形式各自的可见主窗口。DEB 用 `dpkg-deb -x` 展开，未进行系统级安装。 |
| `--smoke` | 自建 160×90 X11 窗口，两次改变右半区域颜色，检查 320×180 输出左右像素和源窗口销毁。XComposite 生效。 |
| `--test-playback` | 两种包均通过后台采集和停止检查，MIT-SHM 已启用。该用例覆盖后续增加的线程及共享内存路径。 |
| `--test-filters` | G++ 15.2.0，WSLg，llvmpipe，启用 Khronos 验证层。每次改变上半部色块并检查下半部 48 到 192 的灰阶边缘。2 倍输出坐标 (159,135) 的蓝通道依次为自适应锐化 77、Lanczos Plus 79、双三次 77、EASU + RCAS 64、NIS 78。此测试只验证局部像素，未证明整图一致。 |
| Windows x64 Release | RTX 5070，GDI 捕获、Vulkan 计算及呈现。`tests/Smoke.ps1 -Configuration Release -Renderer vulkan -PlusOptimizations -NoCursor -SkipCore -Model flyhighfg2s` 验证启动、暂停、恢复、调整源窗口尺寸和关闭。另用 `-Motion 2,3,4` 采样运动方块。 |

WSL Vulkan 只枚举到 llvmpipe CPU 设备。以上结果只用于功能验证。98% 性能目标尚未验证。后续需在同一物理显卡上，使用相同的输入序列、分辨率、倍率、同步策略和相同算法（如 Windows Plus `filter=1` 与 Linux 双线性），比较相同稳态时间内的有效输出帧吞吐量。不能把本次 EASU 运行数据和 Linux 双线性数据直接相除，也不能用被刷新率封顶的数据推断最大吞吐量。
