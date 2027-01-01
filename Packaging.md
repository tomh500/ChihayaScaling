# Windows 打包

在 Visual Studio 中打开 `ChihayaScaling.slnx`，选择 `Release | x64` 生成，然后双击 `package.bat`。该入口使用已经编译好的正式版，不重新编译。

- base 的正式构建输出到 `x64/Release/app`，默认执行发布者指定的正式标准。打包时核对所选软件版本、可用标准 ID 和程序默认值。包内允许有更新的草案，声明使用 Frayxel 0.8.1 的程序还须附带 `frayxel081/` 对应的运行库、模型和许可。
- dev 构建使用 Debug，输出到 `x64/Debug/app`，默认最新工作草案。
- `Package.ps1 -Configuration Debug` 选择匹配的 yaml-cppd.dll；正式构建继续默认 Release 和 yaml-cpp.dll，CI按实际构建配置传入。
- Chihaya CUDA 开发资源由 `ChihayaCudaResources` MSBuild 属性或同名环境变量显式指定完整目录；VS 的同一工程目标会复制到 app/ChihayaCUDA。没有资源或未编译 CUDA 12 支持时，四个模型保留可见置灰。运行时仍逐图、逐权重核对摘要。可选 Focus、extra8 和截图候选不替换基础索引。
- `Package.ps1 -AllModels true -ChihayaCudaResources <目录>` 仅用于明确选择了可分发资源的开发包；默认不会把本机候选或素材带入 Nightly。CUDA 12 SDK 与 NVIDIA 驱动须由使用者安装，不分发驱动。未获公开分发授权的权重只留本地。
- 编译中间文件放对应目录的 `obj`。本地开发版直接运行 `app/ChihayaScaling.exe`，不自动压缩。正式构建的便携包放 `packages/portable`。
- 交互打包会询问 Release 目录、程序版本、手动追加文件和 Nina Installer 路径。
- 交互提示与错误说明使用中文，分五步解释用途；直接回车使用自动推荐值。先选程序目录，再确认软件版本和独立的商店包号，可选追加文件，最后确认 Nina 安装器工具路径。
- 只接受与程序一致的正式版本号；不会把旧安装器、旧 MSIX、PDB 或用户配置自动塞进新包。
- 软件版本与商店包号独立。软件和 Nina 安装包仍用 `0.1.3`；商店内部包号用 `年.MMDD.当日序号.0`，例如 `2026.1225.1.0`。将来软件 `0.1.4` 继续正常发布，不占用其产品版本。交互时可修改商店包号，命令行用 `-StoreVersion`；默认读取本地历史 MSIX 并递增，禁止重用本地已分配的包号。其他电脑已上传的更高包号须手动输入，脚本不读取商店账号。
- 每轮保存到 `x64/Release/packages/<版本>/<时间>/`；`x64` 是 Nina 安装包，`msix` 是未签名商店提交包，`reports` 是清单、哈希和日志。暂存文件另放 `staging`。
- 依赖 PowerShell 7.4+、Windows SDK MakeAppx、本机 MSVC CRT 和已有 Nina Installer CLI。默认从相邻的 `SQInstallerCreator/out/Release/SQInstaller.exe` 找安装器，可交互修改。

命令行也可运行：

```powershell
pwsh -File ./PackageRelease.ps1 -Source ./x64/Release/app -Version 0.1.3 -NonInteractive
```

追加文件用 `-AdditionalFiles`，安装器路径用 `-InstallerTool`。重复目标文件会报错，不静默覆盖。
