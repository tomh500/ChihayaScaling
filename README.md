# ChihayaScaling

在现有 Visual Studio 工程中将 [FluxScale](https://github.com/kldhsh123/FluxScale) 移植到 C++20。当前仍处于移植阶段，尚未实现原版的全部功能。

## 上游和分支

| 分支 | 用途 |
| --- | --- |
| `source` | 跟踪 [FlyHigh Engine](https://github.com/getflyhigh/flyhigh-engine) 的 `flyhigh/main`，直接核对 Rust 引擎、模型和着色器。 |
| `upstream` | 跟踪 [FluxScale](https://github.com/kldhsh123/FluxScale) 的 `fluxscale/main`，保留原版工程。 |
| `base` | C++ 和 NinaUI 移植基线，以完整复现 FluxScale 行为为目标。 |
| `based` | 保留原版界面布局的独立复刻分支，按 FluxScale 窗口与控件对照。 |
| `dev` | 从通过验收的 `base` 开始独立开发。引擎和模型升级直接对照 FlyHigh 最新版本。 |
| `main` | 发布经过 `dev` 集成和回归的版本，沿用其选定的 FlyHigh 提交。 |

`base` 和 `based` 始终对照 FluxScale `main` 最新提交，本轮为 `0.2.4`（`5f65c24`）。FlyHigh 部分直接对照 `175d15f`，跳过 FluxScale 内嵌的 Pacer 修改。精确提交与目录哈希见 [tests/Parity.json](tests/Parity.json)。每轮开始和结束核验远端。上游有新提交时，先检查差异、更新清单与对应的参照程序，再整轮重测。若发布包滞后，使用最新提交构建的引擎并记录哈希。

## 运行

1. 在 Windows 10 2004 或更高版本的 x64 桌面上启动窗口化游戏或视频播放器。
2. 打开 ChihayaScaling，刷新并选择目标窗口。首次测试建议选「平衡」，再把输出模式切到「独立预览窗口」。
3. 点击「开始」。全屏覆盖时切回其他程序会自动暂停。可切回主窗口停止，或提前在「输入与快捷键」启用全局快捷键。
4. 「添加当前游戏」按程序创建配置。「保存配置」记录参数及窗口匹配信息。游戏配置可启用检测到游戏时启动，保存后生效。

WGC 默认捕获指定窗口。DXGI 裁切目标客户区，会包含遮挡窗口的内容，要求客户区位于同一台未旋转的显示器内。仅 WGC 支持独立光标和实验性 scRGB HDR。全屏监控和预览标题的 FPS 指输出提交速率，不能代表游戏自身处理输入的频率。

配置位于 `%LOCALAPPDATA%\ChihayaScaling\Profiles`。默认配置 `default.yml` 无需绑定进程，修改后自动保存，切换配置和退出时立即保存。游戏配置 `game-名称.yml` 仍需手动保存。两者及分享、整组备份都使用展开的 UTF-8 YAML。旧版 JSON 可导入，本程序配置目录中的旧配置迁移后原件保存在 `Legacy`，已有的 YAML 优先。程序不会主动修改 FluxScale 的配置。导入单个文件会新建游戏配置，清除本机绑定、自动启动和全局热键开关。发生损坏时，本程序的配置会尝试从同名 `.bak` 恢复。可选 CSV 和曲线导出写入 `%LOCALAPPDATA%\ChihayaScaling\Logs`。

「设置」提供中文、英文和跟随系统选项。语言保存在 `%LOCALAPPDATA%\ChihayaScaling\settings.yml`，重新启动后生效。未匹配的系统语言回退到英语。`base` 的「Plus 加速（实验）」默认关闭，设置项 `PlusOptimizations` 在下次启动捕获时生效，独立于游戏配置。

「管理」支持复制、重命名、两次点击确认删除、绑定正在运行的窗口或 EXE、解绑、分享单个配置和整组备份。分享文件和归档在 `%LOCALAPPDATA%\ChihayaScaling\Exports`。完整备份包含本机路径，恢复时会创建新配置并关闭自动启动和热键。分享给别人建议选择「导出分享配置」。

「HUD」支持参考图、手动框选最多 16 个区域、撤销和清除。参考图只在本次编辑中显示。勾选静态 HUD 检测后，程序会观察固定纹理周围的运动，在连续四个帧对后保护这些像素。细节保护会比较前后帧的局部差异。修改后可直接启动，点击「保存配置」保留到下次。

## Lossless Scaling 实验性接入

首次启动时选择「试试」，或在「设置」中启用 Lossless Scaling。选择「不了」或关闭弹窗后，程序不会检查 Steam。选择保存在 `%LOCALAPPDATA%\ChihayaScaling\settings.yml`。成功后写入 `LosslessEnabled: true` 和 Steam 库目录 `LosslessLibrary`。再次启动时，程序在后台优先验证缓存位置，失败才重新读取 `libraryfolders.vdf`。成功后增加 LSFG 3.1、LSFG 2 和 LS 系列缩放滤镜。3.3.0.0 另提供 LSFG 4.0。关闭开关会清除路径并移除这些选项。

选择 LS1 等滤镜后，可关闭插帧或搭配 LSFG。本机 3.3.0.0 在 WGC 动态测试中已验证 LS1 放大、LSFG 3.1 和 LSFG 4.0 固定二倍插帧。DXGI 已验证 3.1、4.0 固定二倍的呈现持续更新，尚未逐帧核验 DXGI 图像。其他组合仍需验证。状态栏尺寸来自 DLL 回调，连续 3 秒没有检测到 GPU 活动时会提示。可用停止热键结束会话。

仅支持 Windows x64 上已核对的 Steam 版 3.2.2.0（构建 19655272）和 3.3.0.0（构建 27515791）。`Lsfg.cpp` 的 `verifyLossless` 返回整数状态，安装检查集中在 `verifyInstallation`。程序比对 Steam 当前本地账号、`userdata` 和应用 993090 的安装清单 `LastOwner`。这些记录无法证明当前账号的购买授权。程序不读取登录令牌，不保存账号，也不随包提供 Lossless Scaling 文件。

Windows 宿主必须嵌入 `ChihayaScaling.manifest` 的系统兼容性声明。可用 `--lsfg-check` 进行无窗口检查，包括 DLL 对 Windows 构建号 19041 的检查。初始化和每次启动会话都在独立子进程内检查 `Lossless.dll` 的 SHA-256、导出函数和初始化结果。该接口由 Lossless Scaling 负责捕获、缩放、插帧与输出，不能叠加 FlyHigh、HUD 保护或预览。版本不匹配时请切换到 FlyHigh。更新支持范围前需要重新核对接口。

| 返回值 | 含义 |
| --- | --- |
| 0 | 初始化成功 |
| 1 / 2 / 3 | 缺少 Steam、库索引不可读或未找到完整安装记录 |
| 4 / 5 | 当前账号不可用或与安装记录不匹配 |
| 6 / 7 / 8 / 9 | 文件缺失、版本不支持、加载失败或初始化失败 |
| 10 / 11 | 子进程异常或超时 |

构建时可追加 `/p:SteamHelperRoot=你的SteamHelper源码目录`，直接编译其中的 `SteamHelper.cpp`，未指定时使用系统注册表和目录检查。`pwsh -File tests/Ui.ps1 -Lsfg` 需要本机已有兼容安装且 Steam 已登录，使用临时配置测试弹窗、重启、路径恢复、模型切换和进程隔离。

## 构建与模型

- 使用 Visual Studio 2026、MSVC v145、Windows SDK 10.0.26100，打开 `ChihayaScaling.slnx`，选择 x64 Debug 或 Release。当前只验证了 x64。
- 使用已集成到 MSBuild 的 vcpkg classic 安装 `ninaui[modern]:x64-windows` 和 `nlohmann-json:x64-windows` 3.12.0。使用 [NinaUI 公开主线](https://github.com/tomh500/NinaUI/commit/f8471f7b09d42b99082d75c28c84b8fba833a1bf) 含 `Window::redraw(Rect)` 和窗口双缓冲的版本。早期 1.0.0 发行包缺少该接口，开发端口的版本号仍为 1.0.0，需核对源码提交。
- 在项目根目录可用 `vcpkg install 'ninaui[modern]:x64-windows' nlohmann-json:x64-windows yaml-cpp:x64-windows --classic --editable --overlay-ports=../NinaUI/ports --x-install-root=build/vcpkg_installed`，将 `../NinaUI` 换为你的最新公开源码路径。工程优先识别此独立安装目录。更新 overlay 后使用全新安装目录，其他位置可通过 MSBuild 的 `VcpkgInstalledDir` 指定。
- 在 Visual Studio 开发者命令行执行 `msbuild ChihayaScaling.slnx /m /p:Configuration=Release /p:Platform=x64`。HLSL 作为资源编入 exe，由系统 D3DCompiler 编译。运行不依赖 Rust、.NET、WinUI 或本地参考仓库。
- 使用 FlyHigh 插帧需要另行取得匹配的 [FlyHigh 模型](https://github.com/getflyhigh/flyhigh-engine/tree/175d15fd43386b44a339c6b807d5c99d2eb73c9b/models)。将原版的模型目录和许可放在 exe 旁边。三个模型目录各含 `flyhighfg.bin`、`flyhighfg.json`、`graph.json`。只做空间缩放时可关闭帧生成，无需模型。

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

用 Visual Studio 打开 `ChihayaScaling.slnx`，选择 `Release | x64`。`based` 生成 `FluxScale-Chihaya.exe`，`base` 生成 `ChihayaScaling.exe`，`dev` 和 `main` 生成 `ChihayaScalingPlus.exe`。切换分支后重新加载工程。分离 HEAD 的 CI 构建可显式传入 `/p:ProductBranch=dev` 等分支名。`ChihayaScaling.product` 记录本次产物名，供本地测试脚本定位程序。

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

在 PowerShell 7.4 或更高版本运行。Git 对象库需包含清单列出的两个上游提交，可分别用 `git fetch flyhigh` 和 `git fetch fluxscale` 获取。将 [FluxScale 0.2.4 便携包](https://github.com/kldhsh123/FluxScale/releases/tag/v0.2.4) 解压到本地测试目录。脚本先核对官方引擎 SHA-256，再运行测试。

```powershell
$ref = ".\_work\reference-0.2.4\FluxScale\fluxscale-engine.exe"
$gpu = "1002:13c0" # 替换为测试机上另一块显卡的厂商 ID 和设备 ID
.\tests\Parity.ps1 -ReferenceEngine $ref -Gpu $gpu `
    -Capture wgc,dxgi,wgc-cpu,wgc-d3d12,wgc-full,dxgi-full,wgc-hdr,wgc-independent `
    -Images -Motion -Scenes -Ui -RequireBase -Report .\_work\parity.json
```

固定分母为 200。协议 20 项逐条比较两个引擎的 JSON，配置 30 项核对原版规则对应的预设、转换及拒绝样例。捕获 40 项检查实际路径、帧率、暂停、恢复、调整尺寸和退出。画面 40 项包含七种滤镜各五种图案和五种缩放方式。插帧 60 项包括固定倍率 9 项、动态场景及调度 48 项、鼠标视角补偿 3 项。鼠标视角补偿尚未接入对照，保留未测。UI 10 项按原版行为检查真实控件和引擎请求。单独通过自测不增加对照分数。

`-Ui` 启动独立的窗口和临时配置，使用 `--ui-probe` 限定目标窗口，验证选窗、预设、显卡、HUD 区域、启停、暂停恢复、热键和重启后的自动绑定。测试会在拖选时短暂移动并恢复鼠标，检查 F23、F24 的系统注册，向测试主窗直接发送热键通知。已被占用的热键保持未测。

`-Capture` 仅执行指定模式。跨卡需要 `-Gpu` 提供另一块显卡的标识。`-Images` 用 WGC 读取两个测试进程的预览客户区，比较 8 位颜色通道绝对误差，平均值不超过 1，P99 不超过 4，同时核对缩放和尺寸。报告只保留数值。`base` 的验收线为原版行为一致率至少 98%，即同一轮至少通过 196/200 项。未测项保留在分母。`-RequireBase` 在未达标时报错，脚本不会修改 Git 分支。

`-Motion` 先按 FlyHigh 提交校验两端模型的权重、参数布局和计算图，再逐个运行 2×、3×、4×。每次使用 256×160 的同一组合成画面，色块左右移动 16 像素，开启快速模式，运动分辨率和输出比例都设为原生。通过 WGC 连续六秒采集预览中央的 48 行，只记录色块重心和实色宽度。每个相位连同两个端点至少观测到三次，重心误差不超过 1.5 像素，实色宽度在 54 至 68 像素之间，状态计数至少覆盖 15 个输入间隔，实际生成量达到理论值的 90%。参考端未达到这些条件时保留未测。原版可能每次启动都需一分钟以上，九组对照可能超过十分钟。

`-Scenes` 对三套模型分别测试柔和与果断混合、Contrail 开关、智能模式、自适应和 Pacer。运动和静止保持片段通过同帧顶部的 16 级标尺校准灰阶，静止保持另记录校准前亮度波动 `rawRange`。右下角标记区分两个端点及两个运动方向的中间帧，每相至少三次观测。对每个方向取逐像素中位数，比较遮挡、平移、重复纹理、细线、半透明 HUD、手动保护区和静态 HUD。端点平均误差不超过 4，中间帧平均误差不超过 8，P95 不超过 40，且平均误差小于参考中间帧到最近端点距离的一半。手动保护区另要求平均误差不超过 2、P95 不超过 5。静止、渐变和切镜分别检查亮度、变化级数和切镜计数。`-Images` 的静态彩色测试不应用灰阶校准。

`-ModelWorkers` 默认为 1，可设为 2 或 3，让不同模型的 `-Motion` 和 `-Scenes` 各自捕获独立测试窗口。其他组仍串行运行。并发会影响 GPU 计时和调度，性能比较请使用串行测试。

将上例的 `-Report .\_work\parity.json` 换成 `-AllRenderers -Performance -ComparePlus -Report .\_work\round`，即可先串行测量 GPU 耗时，再分别对普通版和实验版执行三种后端的行为对照。`-BasedCandidate` 可额外指定一份对照程序参与性能测试。性能按 FluxScale 的 GPU 耗时中位数除以对应程序的中位数计算，不能据此推算端到端延迟。`-RequireBase` 仅检查普通版三种后端各自的行为通过数，实验版保留所有失败和未测项供诊断。

## 离线数学核对

`nina.cpp` 是 Nina Toolkit v0.6 的单文件数学工具箱，使用支持 128 位整数的 GCC。`tests/Lanczos.cpp` 用它表达 Lanczos 2 参考核，检查单精度公式的权重误差和归一化误差。两者仅在 VS 中展示，不参与 MSVC 客户端构建。

```powershell
g++ -std=c++14 -O2 -static tests/Lanczos.cpp -o _work/lanczos.exe
.\_work\lanczos.exe
```

## 来源与许可

本项目按上游 FluxScale 的 GPL v3 移植。见 [LICENSE](LICENSE) 和 [NOTICE.txt](NOTICE.txt)。FlyHigh 模型权重另有许可，上游标明非商业用途适用 CC BY-NC 4.0，商业使用需另行获得授权。模型、构建输出和 `_work/` 不纳入 Git。
