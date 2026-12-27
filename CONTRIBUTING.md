# ChihayaScaling 开发指南

## 可选 AMD FSR 3

Windows x64 使用 AMD 官方 [FSR SDK v2.4.0](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/v2.4.0) 的 3.1.6 超分和帧生成。将 `FsrSdkRoot` 环境变量或 MSBuild 属性设为含 `Kits` 和 `docs` 的 SDK 根目录，或放入忽略的 `build/fsr-sdk`。设置环境变量后重新打开 VS。无 SDK 时仍可构建，FSR 3 请求会明确报告缺少组件。Linux 构建保持原有 Vulkan 路径。

VS 直接生成与 `build.bat msvc` 均通过 `RecordProduct` 复制两份 DX12 DLL 和对应许可。开启时 `Package.ps1` 将它们一起打入便携包。SDK 源码、二进制及其依赖不纳入本仓。发布其他形式的包时也应附上 `docs/license.md` 与 `3rdpartynotice.md`。组件版本由运行时枚举并在创建后复核。

配置 `Fsr3Upscale` 和 `Fsr3Generate` 默认关闭，分别从属于 `SuperResolutionEnabled` 和 `Generate`。协议键为 `fsr3_upscale` 和 `fsr3_generate`，后者同时需要 `fg=true`。显式指定不支持的后端或 HDR 将报错。2 倍插帧不使用 FlyHigh 模型和调优缓存。

`--fsr3-test` 和 `--fsr3-test-low` 分别选择高性能和节能显卡，离屏读回三种组合下的移动图案。`powershell -File tests/Smoke.ps1 -Configuration Release -Renderer dx12 -Model fsr3 -Fsr3Upscale` 用 WGC 测试启动、暂停、恢复、变更尺寸和停止。调试层可设 `CHIHAYA_DX12_DEBUG=1`。

## Nightly

`base` 和 `dev` 共用 [Nightly](https://github.com/tomh500/ChihayaScaling/releases/tag/nightly)。推送改动涉及 C++ 源文件、头文件或根目录 `ci.txt` 时触发。仅更新文档不会触发。需要单独重建时递增 `ci.txt` 中的数字。

自动构建使用 Release x64 运行库和 Nightly 版本标识。解压后的 `build.txt` 记录北京时间日期、来源分支、构建号、重试次数和提交哈希。

在现有 Visual Studio 工程中将 [FluxScale](https://github.com/kldhsh123/FluxScale) 移植到 C++20。当前仍处于移植阶段，尚未实现原版的全部功能。

## 上游和分支

| 分支 | 用途 |
| --- | --- |
| `source` | 跟踪 [FlyHigh Engine](https://github.com/getflyhigh/flyhigh-engine) 的 `flyhigh/main`，直接核对 Rust 引擎、模型和着色器。 |
| `upstream` | 跟踪 [FluxScale](https://github.com/kldhsh123/FluxScale) 的 `fluxscale/main`，保留原版工程。 |
| `base` | 项目主线，承担 main 的职责。 |
| `based` | 保留原版界面布局的独立复刻分支，按 FluxScale 窗口与控件对照。 |
| `dev` | 从 `base` 开出的开发树，其他开发工作树先在此集成和回归，用户亲测后自行合入 `base`。 |

`dev` 本轮对照 FluxScale `0.2.6`（发布 `e22ec9a`，后续 `836b184` 仅更改文档和 GitHub 模板），FlyHigh 的引擎、着色器和模型直接参考 `0.25.0`（`f1c4db4`）。精确提交与目录哈希见 [tests/Parity.json](tests/Parity.json)。每轮开始和结束核验远端。上游有新提交时，先检查差异、更新清单与对应的参照程序，再整轮重测。若发布包滞后，使用最新提交构建的引擎并记录哈希。

## 运行

1. 在 Windows 10 2004 或更高版本的 x64 桌面上启动窗口化游戏或视频播放器。
2. 打开 ChihayaScaling，刷新并选择目标窗口。首次测试建议选「平衡」，再把输出模式切到「独立预览窗口」。
3. 点击「开始」。全屏覆盖时切回其他程序会自动暂停。可切回主窗口停止，或提前在「输入与快捷键」启用全局快捷键。
4. 「添加当前游戏」按程序创建配置。「保存配置」记录参数及窗口匹配信息。游戏配置可启用检测到游戏时启动，保存后生效。

WGC 默认捕获指定窗口。DXGI 裁切目标客户区，会包含遮挡窗口的内容，要求客户区位于同一台未旋转的显示器内。WGC 和全屏 DXGI 可用独立光标。实验性 scRGB HDR 需要 WGC。全屏监控和预览标题的 FPS 指输出提交速率，不能代表游戏自身处理输入的频率。

配置位于 `%LOCALAPPDATA%\ChihayaScaling\Profiles`。默认配置 `default.yml` 无需绑定进程，修改后自动保存，切换配置和退出时立即保存。游戏配置 `game-名称.yml` 仍需手动保存。两者及分享、整组备份都使用展开的 UTF-8 YAML。旧版 JSON 可导入，本程序配置目录中的旧配置迁移后原件保存在 `Legacy`，已有的 YAML 优先。程序不会主动修改 FluxScale 的配置。导入单个文件会新建游戏配置，清除本机绑定、自动启动和全局热键开关。发生损坏时，本程序的配置会尝试从同名 `.bak` 恢复。可选 CSV 和曲线导出写入 `%LOCALAPPDATA%\ChihayaScaling\Logs`。

语言保存在 `%LOCALAPPDATA%\ChihayaScaling\settings.yml`，未匹配的系统语言回退到英语。「为性能优化的新算法（实验）」沿用全局设置项 `PlusOptimizations`，默认关闭，独立于游戏配置和渲染后端。运行或暂停中切换时，下一次帧边界应用最新选择。开启后使用自研 Lanczos 权重计算和适用卷积层的 2×2 写回，其他层和滤镜共用兼容路径。协议调用方可在 `start` 中传 `plus_optimizations`，或发送 `{"command":"set_plus_optimizations","plus_optimizations":true}`。检查运行状态的 `scale_shader` 和 `generation.plus_nodes` 确认生效。编译新管线失败时保留原模式并返回 `switch_error`。

「管理」支持复制、重命名、两次点击确认删除、绑定正在运行的窗口或 EXE、解绑、分享单个配置和整组备份。分享文件和归档在 `%LOCALAPPDATA%\ChihayaScaling\Exports`。完整备份包含本机路径，恢复时会创建新配置并关闭自动启动和热键。分享给别人建议选择「导出分享配置」。

「HUD」支持参考图、手动框选最多 16 个区域、撤销和清除。参考图只在本次编辑中显示。勾选静态 HUD 检测后，程序会观察固定纹理周围的运动，在连续四个帧对后保护这些像素。细节保护会比较前后帧的局部差异。修改后可直接启动，点击「保存配置」保留到下次。

## 构建与模型

日常首选 Visual Studio 打开 `ChihayaScaling.slnx`，选 `Release | x64` 后生成解决方案。`ChihayaScaling.vcxproj` 的 `RecordProduct` 收集程序和资源，`PackagePortable` 调用 [Package.ps1](Package.ps1)，生成 `x64/Release/ChihayaScaling-win-x64.zip`（dev）。脚本在解决方案资源管理器的「构建」筛选器下。CI 自己标记 Nightly 并打包。

| 入口 | 产物与要求 |
| --- | --- |
| `build.bat` | Windows 菜单，按 1 选 MSVC，按 2 选 WSL 内的 g++，5 秒没有输入默认 MSVC。 |
| `build.bat msvc` | 通过 `vswhere` 找到 MSBuild，生成同一解决方案、配置和 ZIP。 |
| `build.bat g++` | 经 WSL 执行下行命令，产出 Linux 原生程序和包。需要配置好发行版与 Linux 依赖。 |
| `bash build.sh g++` | Linux 直接调用现有 `BuildForLinux.sh`，生成 `build/linux/ChihayaScaling`、便携 tar.gz 和 deb。 |

Windows 原生程序使用 C++/WinRT 和 MSVC 版 vcpkg 依赖，未支持 MinGW。WSL 默认用系统发行版，用 `CHIHAYA_WSL` 或 `build/wsl-distro.txt` 的一行名称可以改选发行版。g++ 失败会返回非零退出码。Linux 依赖与 `NINA_SOURCE` 见 [Linux.md](Linux.md)。

Windows x64 可选安装 Vulkan SDK，确保 `VULKAN_SDK` 指向包含 `Include`、`Lib` 和 `Bin/glslangValidator.exe` 的目录，重新打开 Visual Studio 手动构建。也可用环境变量或 MSBuild 属性 `Glslang` 指向已有原生 `glslang.exe`。已有 Vulkan 头文件和库时，可在工程根目录运行 `vcpkg install --classic --x-install-root=build/shader-tools 'glslang[tools]:x64-windows'`。VS 的 VulkanShaders 目标直接调用 Windows 编译器，按入口生成中间头文件，无需 WSL。未找到 SDK 时只构建 DirectX 后端。

Windows Vulkan 路径用 WGC 捕获后经 CPU 中转，GPU 插帧、缩放和呈现均使用 Vulkan。Frayxel 纯光流支持 RGBA16F 线性 scRGB 输入与输出，需要 `VK_EXT_swapchain_colorspace` 和相应显示表面格式；不支持时明确报告错误。FlyHigh Vulkan 的 HDR、跨卡传输、独立光标、OSD、切镜检测和智能降载仍待接入。`tests/Performance.ps1 -IncludeVulkan` 可额外测量 Vulkan 插帧 GPU 耗时。

### Frayxel 源码构建

VS x64 的 `PrepareFrayxel` 目标调用 [PrepareFrayxel.ps1](PrepareFrayxel.ps1)。首次运行需要 Git、网络、可生成当前 VS 工程的 CMake 和 `dxc.exe`。脚本把 [官方 MIT 许可的 0.7.5 源码](https://github.com/shiquc/Frayxel-Frame-Generation/tree/40be0bc8d3a07b5ec9baa494b97ce639125f2532) 浅取到忽略目录 `build/frayxel075-src`，后续检查提交号和工作区状态，离线可复用。脚本只编译原项目的 `frayxel_gpu` 与 `frayxel_d3d12`，启用 Vulkan 时加上 `frayxel_vk`。构建目录为 `build/frayxel075-msvc` 或 `build/frayxel075-msvc-vk`，原 dev13 构建目录保留。产品的 EXE 由本项目自行编译，独立于对照测试用的 Rust 程序。ABI V2 的头与 DLL 必须同版，不能只替换旧 DLL。

Vulkan 需要能真正生成 SPIR-V 的 DXC。部分 Windows SDK 虽列出 `-spirv`，实际会报 `SPIR-V CodeGen not available`。优先使用 `build/dxc/bin/x64/dxc.exe`，其次是 Vulkan SDK 的 `Bin/dxc.exe`。本轮验证使用微软的 [DXC v1.8.2505.1](https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.8.2505.1)，压缩包 `dxc_2025_07_14.zip` 的 SHA-256 为 `9ad895a6b039e3a8f8c22a1009f866800b840a74b50db9218d13319e215ea8a4`，解压到 `build/dxc` 即可。DXC 只用于构建。

运行库和 `LICENSE-Frayxel.txt`、[NOTICE-Frayxel.txt](NOTICE-Frayxel.txt) 随 EXE 发布，官方 `motion.json` 放在 `models/frayxel`。`FrameEngine` 独立选择插帧器，旧 FlyHigh 配置仍使用 `FrameModel`。`FxMode` 原有 0/1/2 保持 2×/3×/4×，新增 3/4 为 5×/6×、5 为任意相位自适应。HDR 需同时选择 `Hdr` 与 `NativeHdr`，缺省仍为 SDR。AI 固定 DirectX 11、2×、SDR。DirectX 11 插帧器运行在 D3D11On12 上，呈现仍使用 DirectX 12。旧 dev13 的实验环境变量只适用旧 ABI，不在 V2 上启用未经验证的优化。Linux 构建目前没有 Frayxel。

### 主程序

- 使用 Visual Studio 2026、MSVC v145、Windows SDK 10.0.26100，打开 `ChihayaScaling.slnx`，选择 x64 Debug 或 Release。当前只验证了 x64。
- 使用已集成到 MSBuild 的 vcpkg classic 安装 `ninaui[modern]:x64-windows`、`nlohmann-json:x64-windows` 3.12.0 和 `yaml-cpp:x64-windows`。本轮与 CI 使用 [NinaUI 1.1.0](https://github.com/tomh500/NinaUI/commit/c3ba3b25490a24a89b15606bd607ea6c97f82335)，同步重建头文件和静态库。
- 在项目根目录可用 `vcpkg install 'ninaui[modern]:x64-windows' nlohmann-json:x64-windows yaml-cpp:x64-windows --classic --editable --overlay-ports=../NinaUI/ports --x-install-root=build/vcpkg_installed`，将 `../NinaUI` 换为你的最新公开源码路径。工程优先识别此独立安装目录。更新 overlay 后使用全新安装目录，其他位置可通过 MSBuild 的 `VcpkgInstalledDir` 指定。
- 在 Visual Studio 开发者命令行执行 `msbuild ChihayaScaling.slnx /m /p:Configuration=Release /p:Platform=x64`。HLSL 作为资源编入 exe，由系统 D3DCompiler 编译。运行不依赖 Rust、.NET、WinUI 或本地参考仓库。
- 插帧需要另行取得匹配的 [FlyHigh 模型](https://github.com/getflyhigh/flyhigh-engine/tree/f1c4db41bcc291429d3142b73ff17f2dc55eb02a/models)。将原版模型目录及许可放在 exe 旁边。三个模型目录各含 `flyhighfg.bin`、`flyhighfg.json`、`graph.json`。ZIP 优先读取 `build/flyhigh/models`，其次读取输出目录下的 `models`。缺整个目录时只打缩放包并警告，模型不完整时中止打包。模型及其他第三方依赖均不提交。

| 模型 | 相对 exe 所在目录 |
| --- | --- |
| FlyHighFG | `models/` |
| FlyHighFG2 | `models/flyhighfg2/` |
| FlyHighFG2s | `models/flyhighfg2s/` |

## 移植对照

| 原版模块 | 当前 C++ 实现 |
| --- | --- |
| MainWindow、Appearance、Localization、Profiles、Hotkeys | `ChihayaScaling.cpp`、`Preview.cpp`、`Hud.cpp`、`Windows.cpp`、`Strings.h`。四套原版预设、游戏配置、快捷键、启动倒计时、中英文。系统中文界面使用简体中文，其他语言回退为英语。 |
| ProfileStorage、config、adaptive、guard | `Settings.cpp`、`Settings.h`、`Profiles.cpp`。配置校验、备份恢复、请求转换、自适应倍率、智能降载和过载保护。 |
| main、capture、render | `Engine.cpp`、`Render.cpp`、`Transfer.cpp`。同进程调用和 JSON 行协议、双捕获、预览和全屏、窗口变化后重建、跨卡兼容中转和 D3D12 共享堆。 |
| scale、fsr、nis | `Scaling.hlsl`、`Phases.h`。边缘自适应锐化、双线性、最近邻、Lanczos 2、FSR 1、NIS、双三次。 |
| model、FlyHigh 计算图 | `Generation.cpp`、`Generation.hlsl`、`Scene.hlsl`。三套模型、固定 2/3/4 倍、自适应、场景切换检测、手动和静态 HUD 保护、细节保护和混合模式。 |
| cursor、osd、usage、History | `Overlay.cpp`、`Monitor.cpp`。独立光标及范围限制、监控叠加、帧间隔、GPU 计数器、历史曲线和 CSV。 |

默认 `dx12` 使用原生 D3D12 计算、插帧、缩放、叠加和呈现。`dx11-enhanced` 采用 D3D11 插帧和 D3D12 缩放呈现。`dx11` 只用 D3D11 渲染，界面固定使用 CPU 跨卡传输。仅当协议调用方显式指定 `transfer=2` 且实际跨卡时，独立复制队列才使用 D3D12。Windows WGC 和 DXGI 捕获提供 D3D11 纹理，跨卡预缩放在捕获侧执行。`Render12.cpp` 用共享纹理和双向 GPU 栅栏衔接，输入图像无需逐帧读回 CPU。可在显卡页切换引擎。启用自动回退时，DX12 初始化失败可切至兼容模式。运行状态的 `requested_renderer`、`renderer`、`compute_api` 和 `present_api` 区分请求及实际路径。

计算图使用 FP32 工作缓冲和原版 FP16 权重。FG2 和 FG2s 会保留前一帧对的运动轨迹，支持 Contrail 开关。鼠标视角补偿尚未移植，`mouse` 暂按 `on` 处理。原版的异步队列、内核优化、精确运动估计、Pacer 完整调度策略、重复纹理修复、静态 HUD 检测和智能降载仍有差异。当前 Pacer 根据源帧间隔、交换链刷新统计、GPU 开销和目标上限选取倍率。源帧间隔用最近 32 个间隔的截尾均值估计，遇到持续变速时重新估计。固定倍率只受超时、切镜和降载等保护限制。配置中的未移植字段可保留，尚不影响输出。

主窗口和输出窗口都由 NinaUI 创建和管理，同一个进程只使用一个 NinaUI 会话。控件、事件、计时器、文件选择和 Canvas 绘制使用公开接口。全局热键、拖动中读取鼠标位置与按键状态、原生窗口图标、无激活置顶和捕获排除由 `Windows.cpp` 补充。引擎使用 DXGI 所需的窗口句柄，独立光标和监控纹理仍通过系统位图接口生成。

界面尚缺托盘、主题及更新服务等。诊断字段与 CSV 列是原版子集。没有完成逐像素、长时间游戏负载、跨驱动和 HDR 显示效果的对照验证。

## 构建名称

用 Visual Studio 打开 `ChihayaScaling.slnx`，选择 `Release | x64`。`based` 生成 `FluxScale-Chihaya.exe`，`base` 生成 `ChihayaScaling.exe`，`dev` 和 `main` 生成 `ChihayaScaling.exe`。切换分支后重新加载工程。分离 HEAD 的 CI 构建可显式传入 `/p:ProductBranch=dev` 等分支名。`ChihayaScaling.product` 记录本次产物名，供本地测试脚本定位程序。

## 测试

在项目根目录的 PowerShell 中运行。GUI 子系统程序用进程退出码报告测试结果，0 表示通过。

```powershell
$exe = .\tests\Product.ps1
foreach ($test in "--self-test", "--model-test", "--smoke") {
    $p = Start-Process $exe -ArgumentList $test -PassThru -Wait
    if ($p.ExitCode) { throw "$test failed $($p.ExitCode)" }
}
.\tests\Smoke.ps1 -Configuration Release -Model flyhighfg2s
.\tests\Smoke.ps1 -Configuration Release -Desktop -Model flyhighfg2s
```

- `--self-test` 包含配置、热键、调度、历史记录和 WARP 上七种滤镜的输出检查。
- `--model-test` 需要三套模型和硬件 GPU。检查静止与切镜判断、4× 插帧时三个中间帧的色块位置、实色区域和移动背景上的固定笔画。纯 DX11 的步长 1 卷积与增强版通用卷积使用相同输入，三个中间帧逐通道误差不得超过 1。
- `--smoke` 轮换 NinaUI 页面和预设，测试 HUD 反向拖选后退出。PowerShell 测试用临时窗口测试捕获、暂停、恢复、改尺寸与退出。增加 `-Gpu '厂商ID:设备ID' -Transfer 1` 或 `-Transfer 2` 可以测试另一张显卡，测试禁用自动回退。与 `-Model` 一起使用 `-Smart` 可检查 GPU 分段计时。DXGI 测试需要测试窗口保持前台且显示器持续输出，失焦时引擎会按设计暂停。
- `--engine` 从标准输入读取原版协议 1 的 JSON 行。可发送 `hello`、`adapters`、`list_windows`、`start`、`status`、`toggle_pause`、`toggle_osd`、`stop` 和 `shutdown`。启动需要来自窗口列表的字符串 hwnd 和数值 pid。

## 原版行为对照

在 PowerShell 7.4 或更高版本运行。Git 对象库需包含清单列出的两个上游提交，可分别用 `git fetch flyhigh` 和 `git fetch fluxscale` 获取。在独立目录展开 `git archive e22ec9a`，运行 `cargo build --locked --release`，将 `target/release/fluxscale-engine.exe` 和 `vendor/flyhigh/models` 置于同一目录。为参照程序保留 `vendor/frayxel` 的 DLL 和许可，并将 `motion.json` 放入 `models/frayxel`。脚本核对本轮引擎 SHA-256 后再运行。自行重建的二进制可能因工具链和源码路径不同导致哈希变化，核验来源并作为独立新轮次记录。

```powershell
$ref = ".\_work\reference-0.2.6-e22ec9a\FluxScale\fluxscale-engine.exe"
$gpu = "1002:13c0" # 替换为测试机上另一块显卡的厂商 ID 和设备 ID
.\tests\Parity.ps1 -ReferenceEngine $ref -Gpu $gpu `
    -Capture wgc,dxgi,wgc-cpu,wgc-d3d12,wgc-full,dxgi-full,wgc-hdr,wgc-independent `
    -Images -Motion -Scenes -Ui -RequireBase -Report .\_work\parity.json
```

固定分母为 200。协议 20 项逐条比较两个引擎的 JSON，配置 30 项核对原版规则对应的预设、转换及拒绝样例。捕获 40 项检查实际路径、帧率、暂停、恢复、调整尺寸和退出。画面 40 项包含七种滤镜各五种图案和五种缩放方式。插帧 60 项包括固定倍率 9 项、动态场景及调度 48 项、光标位移 3 项。`-CursorWarp` 对照两个位置的可见指针边缘，仅覆盖裁边映射。UI 10 项按原版行为检查真实控件和引擎请求。单独通过自测不增加对照分数。

`-Ui` 启动独立的窗口和临时配置，使用 `--ui-probe` 限定目标窗口，验证选窗、预设、显卡、HUD 区域、启停、暂停恢复、热键和重启后的自动绑定。测试会在拖选时短暂移动并恢复鼠标，检查 F23、F24 的系统注册，向测试主窗直接发送热键通知。已被占用的热键保持未测。

`-Capture` 仅执行指定模式。跨卡需要 `-Gpu` 提供另一块显卡的标识。`-Images` 用 WGC 读取两个测试进程的预览客户区，比较 8 位颜色通道绝对误差，平均值不超过 1，P99 不超过 4，同时核对缩放和尺寸。报告只保留数值。

关闭 Plus 时按同一轮、同一后端分别验收。捕获至少 36/40、画面至少 36/40、插帧至少 54/60、协议至少 16/20、配置至少 24/30。未测保留在各自分母。UI 10 项和总计 200 项只作统计。`behavior.groups` 记录各组结果，旧字段 `requiredPasses` 为空。Plus 与局部重试仍只用于诊断。以上规则是项目的体验评估约定。

`-PlayerEvidence` 可提供同一候选二进制的实测 JSON。每个后端独立填报，`source` 记录场景、硬件、证据文件，`pass` 表示已验证没有该问题，`fail` 表示发现该问题。黑屏、卡死、输入丢失、崩溃任一失败均否决，脚本捕获到候选进程失联或异常退出也会阻止通过。使用相同环境和场景下真实呈现帧间隔的 P95，候选最多比原版增加 10%。不要用采集帧龄或 GPU 计时替代。缺少玩家实测或有效帧时间时 `player.status` 为 `pending`，自动化功能测试可独立运行。`eligible` 表示分组达标且无已知否决项，最终玩家验证还需 `player.status` 为 `passed`。

```json
{
  "candidateSha256": "替换为程序的 SHA-256",
  "plusOptimizations": false,
  "renderers": {
    "dx12": {
      "source": "替换为实测记录路径",
      "blackScreen": "pending", "hang": "pending", "inputLoss": "pending", "crash": "pending",
      "imageCorruption": "pending", "recovery": "pending", "startStop": "pending",
      "inputResponse": "pending", "longSession": "pending",
      "presentP95": {"source": "", "referenceMs": null, "candidateMs": null}
    }
  }
}
```

`-Motion` 先按 FlyHigh 提交校验两端模型的权重、参数布局和计算图，再逐个运行 2×、3×、4×。每次使用 256×160 的同一组合成画面，色块左右移动 16 像素，开启快速模式，运动分辨率和输出比例都设为原生。通过 WGC 连续六秒采集预览中央的 48 行，只记录色块重心和实色宽度。每个相位连同两个端点至少观测到三次，重心误差不超过 1.5 像素，实色宽度在 54 至 68 像素之间，状态计数至少覆盖 15 个输入间隔，实际生成量达到理论值的 90%。参考端未达到这些条件时保留未测。原版可能每次启动都需一分钟以上，九组对照可能超过十分钟。

`-Scenes` 对三套模型分别测试柔和与果断混合、Contrail 开关、智能模式、自适应和 Pacer。运动和静止保持片段通过同帧顶部的 16 级标尺校准灰阶，静止保持另记录校准前亮度波动 `rawRange`。右下角标记区分两个端点及两个运动方向的中间帧，每相至少三次观测。对每个方向取逐像素中位数，比较遮挡、平移、重复纹理、细线、半透明 HUD、手动保护区和静态 HUD。端点平均误差不超过 4，中间帧平均误差不超过 8，P95 不超过 40，且平均误差小于参考中间帧到最近端点距离的一半。手动保护区另要求平均误差不超过 2、P95 不超过 5。静止、渐变和切镜分别检查亮度、变化级数和切镜计数。`-Images` 的静态彩色测试不应用灰阶校准。

`-ModelWorkers` 默认为 1，可设为 2 或 3，让不同模型的 `-Motion` 和 `-Scenes` 各自捕获独立测试窗口。其他组仍串行运行。并发会影响 GPU 计时和调度，性能比较请使用串行测试。

将上例的 `-Report .\_work\parity.json` 换成 `-AllRenderers -Performance -ComparePlus -Report .\_work\round`，即可先串行测量性能，再分别对普通版和实验版执行三种后端的行为对照。`-BasedCandidate` 可额外指定一份对照程序。`-RequireBase` 检查普通版各 DirectX 后端的分组和已知否决项，指定 `-Performance` 时同时检查各后端 `performancePass`。每轮使用新的报告前缀。

`Performance.ps1` 保留原始首轮 GPU 耗时比 `percent` 和 Plus 门槛。关闭 Plus 时，每条 DirectX 路径另采 `-PerformancePairs` 对，单独运行该脚本用 `-Pairs`。默认 5 对，最多 12 对。每对依次重启原版和候选进程，交替先后，使用同一显卡、WGC、720p 和 FG2s 2 倍插帧。每进程预热 3 秒后统计至少 15 秒。只把进程级统计量作为样本。GPU 指标取原版耗时中位数除以候选耗时中位数，输出 FPS 取候选均值除以原版均值。内部 `reportedDelayMs` 不代表玩家操作延迟。Vulkan 使用 GDI，单列诊断。

`pairedRuns` 保留原始配对，`equivalence` 分别报告两项指标的几何均值比及双侧 90% 置信区间。对正值比取自然对数，以自由度 `n-1` 的 Student t 分布求均值区间后取指数。两项区间都完整落在含边界的 0.80 到 1.25 才判等效。整个区间高于 1.25 时单列 `superior`，低于 0.80 时为 `inferior`，跨界为 `inconclusive`。少于 5 对或无效数据均不能通过。此方法要求配对样本近似独立，测量时请关闭其他 GPU 负载。运行 `pwsh -File tests/Acceptance.Tests.ps1` 可复核边界，不需要显卡和参照程序。

日常跟进以 `-ComparePlusPerformance` 代替 `-ComparePlus`，在同轮对比开关性能并只用关闭状态执行完整行为对照。可附加 `-IncludeVulkan` 记录 Windows Vulkan 性能。`tests/Switch.ps1 -Renderer dx12 -Autotune` 另测连续切换、暂停、恢复、最小化、停止和重启，并记录私有内存、句柄、GDI 与 USER 对象。其余后端可换用 `dx11-enhanced`、`dx11` 和 `vulkan`，Vulkan 不支持 `-Autotune`。

另跑 `./tests/Frayxel.ps1` 和 `./tests/Frayxel.ps1 -ReferenceEngine $ref`，分别检查本地和参照的 21 种插帧组合。仅 DirectX 的构建可传 `-Api dx12,dx11`。测试检查实际引擎、API、模型、倍率、运动开关、输出帧率和生成帧持续增长，未覆盖逐像素画质。该专项独立于固定的 200 项。若正式验收结束时上游或被测文件变化，脚本另存 `.invalid.json` 供排查并报错中止。

需要核对 Windows 捕获停止后的异步回收时，可加 `-IdleSeconds 60`。最后一次停止后保持同一进程，每 5 秒增加一行资源采样。

## 离线数学核对

`nina.cpp` 是 Nina Toolkit v0.6 的单文件数学工具箱，使用支持 128 位整数的 GCC。`tests/Lanczos.cpp` 用它表达 Lanczos 2 参考核，检查单精度公式的权重误差和归一化误差。两者仅在 VS 中展示，不参与 MSVC 客户端构建。

```powershell
g++ -std=c++14 -O2 -static tests/Lanczos.cpp -o _work/lanczos.exe
.\_work\lanczos.exe
```

## 来源与许可

本项目按上游 FluxScale 的 GPL v3 移植。见 [LICENSE](LICENSE) 和 [NOTICE.txt](NOTICE.txt)。FlyHigh 模型权重另有许可，上游标明非商业用途适用 CC BY-NC 4.0，商业使用需另行获得授权。模型、构建输出和 `_work/` 不纳入 Git。
