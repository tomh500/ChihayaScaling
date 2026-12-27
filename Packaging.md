# Windows 打包

先用 `build.bat msvc` 编译，再双击 `package.bat`。

- base 的正式构建输出到 `x64/Release/app`，默认最新正式标准。
- dev 构建使用 Debug，输出到 `x64/Debug/app`，默认最新工作草案。
- 编译中间文件放对应目录的 `obj`，自动便携包放 `packages/portable`。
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
