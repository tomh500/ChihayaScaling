#requires -Version 7.4
[CmdletBinding()]
param(
    [string]$Source,
    [string]$Version,
    [string]$StoreVersion,
    [string[]]$AdditionalFiles = @(),
    [string]$InstallerTool,
    [switch]$NonInteractive
)
$ErrorActionPreference = 'Stop'
$repo = $PSScriptRoot

if (!$NonInteractive) {
    Write-Host 'ChihayaScaling 正式版打包' -ForegroundColor Cyan
    Write-Host '此脚本使用已经编译好的 Release 文件，生成 x64 安装包和微软商店 MSIX，不会重新编译。'
    Write-Host '每一步直接按回车即可使用方括号里的默认值；路径可直接粘贴。'
    Write-Host ''
}

function Ask([string]$Text, [string]$Default) {
    if ($NonInteractive) {
        return $Default
    }
    $value = (Read-Host "$Text [$Default]").Trim().Trim('"')
    if ($value) {
        return $value
    }
    return $Default
}

function FileVersion([string]$Path) {
    $value = (Get-Item -LiteralPath $Path).VersionInfo.ProductVersion
    if ($value -match '^(?:Release )?(\d+\.\d+\.\d+)(?:\.0)?$') {
        return $Matches[1]
    }
    return ''
}

function RequireX64([string]$Path) {
    $stream = [IO.File]::OpenRead($Path)
    $reader = [IO.BinaryReader]::new($stream)
    try {
        $stream.Position = 60
        $offset = $reader.ReadInt32()
        if ($offset -lt 64 -or $offset + 6 -gt $stream.Length) {
            throw "文件不是有效的 Windows 程序：$Path"
        }
        $stream.Position = $offset
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw "需要 x64 程序或 DLL，所选文件不符合要求：$Path"
        }
    } finally {
        $reader.Dispose()
    }
}

function CopyPayload([string]$From, [string]$To) {
    $parent = Split-Path -Parent $To
    New-Item -ItemType Directory -Path $parent -Force | Out-Null
    if (Test-Path -LiteralPath $To) {
        throw "包内文件重名，已停止以保留原文件：$To"
    }
    Copy-Item -LiteralPath $From -Destination $To
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
$highestStoreVersion = [version]'0.0.0.0'
$packageRoot = Join-Path $repo 'x64/Release/packages'
if (Test-Path -LiteralPath $packageRoot) {
    foreach ($file in Get-ChildItem -LiteralPath $packageRoot -Filter '*.msix' -File -Recurse) {
        $archive = [IO.Compression.ZipFile]::OpenRead($file.FullName)
        try {
            $entry = $archive.GetEntry('AppxManifest.xml')
            if (!$entry) {
                throw "历史 MSIX 缺少清单，无法读取包号：$($file.FullName)"
            }
            $reader = [IO.StreamReader]::new($entry.Open())
            try {
                [xml]$xml = $reader.ReadToEnd()
            } finally {
                $reader.Dispose()
            }
            if ($xml.Package.Identity.Name -eq 'C4AEA416.ChihayaScaling') {
                $value = [version]$xml.Package.Identity.Version
                if ($value -gt $highestStoreVersion) {
                    $highestStoreVersion = $value
                }
            }
        } finally {
            $archive.Dispose()
        }
    }
}

if (!$Source) {
    $dirs = @("$repo/x64/Release/app", "$repo/x64/Release")
    $candidates = @()
    foreach ($dir in $dirs) {
        $file = Join-Path $dir 'ChihayaScaling.exe'
        if ((Test-Path -LiteralPath $file) -and (FileVersion $file)) {
            $candidates += Get-Item -LiteralPath $file
        }
    }
    $newest = $candidates | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (!$newest) {
        throw '没有找到正式版程序。请先生成 Release|x64，或用 -Source 指定已编译的程序目录。'
    }
    $Source = $newest.DirectoryName
}
if (!$NonInteractive) {
    Write-Host '【1/5 选择程序文件】'
    Write-Host '已自动寻找最近编译的正式版。请选择含 ChihayaScaling.exe 的目录，不是旧安装包所在目录。'
}
$Source = [IO.Path]::GetFullPath((Ask '程序文件目录（回车使用自动选择）' $Source))
$exe = Join-Path $Source 'ChihayaScaling.exe'
RequireX64 $exe
$builtVersion = FileVersion $exe
if (!$builtVersion) {
    throw '所选程序不是正式 Release 版本，请选择正式版构建产物。'
}
if (!$Version) {
    Write-Host '【2/5 软件版本】'
    Write-Host "已从程序读取版本：$builtVersion。这里是软件和安装包显示的版本，必须与程序一致。"
    $Version = Ask '软件版本（回车使用程序版本）' $builtVersion
}
if ($Version -notmatch '^\d+\.\d+\.\d+$' -or $Version -ne $builtVersion) {
    throw "软件版本必须与已编译程序一致：$builtVersion。此处不能直接修改程序版本。"
}
foreach ($part in $Version.Split('.')) {
    if ([long]$part -gt 65535) {
        throw '版本号的每一段都不能超过 65535。'
    }
}
# 产品版本与商店包号独立；第四段保留为零，同一天按本地已生成包递增。
if (!$StoreVersion) {
    $today = Get-Date
    $candidate = [version]"$($today.Year).$($today.Month * 100 + $today.Day).1.0"
    if ($candidate -le $highestStoreVersion) {
        if ($highestStoreVersion.Build -ge 65535) {
            throw '商店包号序号已用满，请用 -StoreVersion 指定新的有效包号。'
        }
        $candidate = [version]"$($highestStoreVersion.Major).$($highestStoreVersion.Minor).$($highestStoreVersion.Build + 1).0"
    }
    if (!$NonInteractive) {
        Write-Host '【3/5 微软商店内部包号】'
        Write-Host '这是商店用来区分每次打包的编号，不会改变软件显示版本，也不占用下一个软件版本。'
        Write-Host '格式：年.MMDD.序号.0；例如 2026.1225.1.0。内容有变化时必须使用更大的包号。'
        Write-Host "本地历史最高包号：$highestStoreVersion。已自动推荐下一个可用编号，通常直接回车。"
        Write-Host '如果另一台电脑上传过更高包号，请在这里手动填写更大的编号。'
    }
    $StoreVersion = Ask '商店内部包号（回车使用推荐值）' $candidate.ToString()
}
if ($StoreVersion -notmatch '^\d+\.\d+\.\d+\.0$') {
    throw '商店包号必须是四段数字，最后一段为 0，例如 2026.1225.1.0。'
}
foreach ($part in $StoreVersion.Split('.')) {
    if ([long]$part -gt 65535) {
        throw '商店包号的每一段都不能超过 65535。'
    }
}
if ([version]$StoreVersion -le $highestStoreVersion) {
    throw "商店包号必须大于本地已使用的 $highestStoreVersion。重新提交相同内容请直接上传原 MSIX；重新打包请使用更大的包号。"
}
$standards = & $exe --standards | ConvertFrom-Json
$selected = @($standards.standards | Where-Object { $_.release -eq $Version -and $_.available })
if ($LASTEXITCODE -ne 0 -or $selected.Count -ne 1 -or $standards.default -ne $selected[0].id) {
    throw "默认执行标准必须与所选正式版本 $Version 一致。"
}

if (!$NonInteractive) {
    Write-Host '【4/5 手动追加文件（可选）】'
    Write-Host '程序、DLL、模型和许可文件会自动收集，不需要逐个添加。'
    Write-Host '需要额外文件时，每次输入一个文件或文件夹路径；文件夹会连同内容一起加入包内。'
    Write-Host '不需要追加，直接回车继续。重名文件会报错，不会覆盖。'
    while ($true) {
        $extra = (Read-Host '追加文件或文件夹路径（直接回车结束追加）').Trim().Trim('"')
        if (!$extra) {
            break
        }
        $AdditionalFiles += $extra
    }
}
if (!$InstallerTool) {
    $InstallerTool = Join-Path (Split-Path $repo -Parent) 'SQInstallerCreator/out/Release/SQInstaller.exe'
}
if (!$NonInteractive) {
    Write-Host '【5/5 Nina 安装器】'
    Write-Host '这是制作 x64 安装包所用的工具程序，不是要打包的 ChihayaScaling。'
    Write-Host '已填写本机默认位置，路径正确时直接回车；否则填写 SQInstaller.exe 的完整路径。'
}
$InstallerTool = Ask 'Nina 安装器工具路径' $InstallerTool
if (!(Test-Path -LiteralPath $InstallerTool)) {
    throw "没有找到 Nina 安装器工具：$InstallerTool"
}
$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
$makeappx = Get-ChildItem "$sdk/*/x64/makeappx.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
if (!$makeappx) {
    throw '没有找到 Windows SDK 的 MakeAppx 工具，请安装 Windows SDK 后再打包。'
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$output = Join-Path $repo "x64/Release/packages/$Version/$stamp"
$stage = Join-Path $repo "x64/Release/staging/$Version/$stamp"
$payload = Join-Path $stage 'payload'
$store = Join-Path $stage 'store'
$report = Join-Path $output 'reports'
Write-Host ''
Write-Host "开始打包：软件版本 $Version；商店内部包号 $StoreVersion。" -ForegroundColor Cyan
Write-Host "读取程序：$Source"
Write-Host "本轮输出：$output"
Write-Host 'x64 安装包、MSIX 和记录将分别存入 x64、msix、reports 子目录。'
foreach ($dir in "$output/x64", "$output/msix", $payload, $store, $report) {
    New-Item -ItemType Directory -Path $dir | Out-Null
}
$sourceHash = (Get-FileHash -LiteralPath $exe).Hash
$files = @(Get-ChildItem -LiteralPath $Source -File | Where-Object {
    $_.Name -eq 'ChihayaScaling.exe' -or $_.Extension -eq '.dll' -or
    $_.Name -eq 'ChihayaScaling.png' -or $_.Name -eq 'LICENSE' -or
    $_.Name -eq 'CHANGELOG.md' -or $_.Name -like '*LICENSE*.txt' -or
    $_.Name -like 'NOTICE*.txt' -or $_.Name -eq 'PRIVACY.txt'
})
foreach ($file in $files) {
    if ($file.Name -match '^(Lossless.*|steam_api.*|fluxscale-engine)\.(dll|exe)$') {
        throw "包内发现不能随本项目分发的外部商业运行库：$($file.Name)"
    }
    CopyPayload $file.FullName (Join-Path $payload $file.Name)
}
$folders = @('models', 'licenses')
if ($standards.draft_frayxel -eq '0.8.1') {
    $runtimeFiles = @('frayxel_gpu.dll', 'frayxel_d3d12.dll', 'models/frayxel/motion.json', 'LICENSE-Frayxel.txt')
    if (Test-Path -LiteralPath "$Source/frayxel_vk.dll") {
        $runtimeFiles += 'frayxel_vk.dll'
    }
    foreach ($file in $runtimeFiles) {
        $runtimeFile = Join-Path "$Source/frayxel081" $file
        if (!(Test-Path -LiteralPath $runtimeFile -PathType Leaf)) {
            throw "Required draft runtime file is missing: $runtimeFile"
        }
        if ($file.EndsWith('.dll')) {
            RequireX64 $runtimeFile
        }
    }
    $folders += 'frayxel081'
}
foreach ($folder in $folders) {
    $from = Join-Path $Source $folder
    if (!(Test-Path -LiteralPath $from -PathType Container)) {
        throw "缺少打包所需目录：$from"
    }
    foreach ($file in Get-ChildItem -LiteralPath $from -File -Recurse) {
        if (($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "不能自动打包符号链接，请先准备实际文件：$($file.FullName)"
        }
        $rel = [IO.Path]::GetRelativePath($Source, $file.FullName)
        CopyPayload $file.FullName (Join-Path $payload $rel)
    }
}
foreach ($name in 'yaml-cpp.dll', 'ChihayaScaling.png', 'LICENSE', 'NOTICE.txt', 'PRIVACY.txt',
                 'ChihayaScaling-LICENSE.txt', 'models/models.json', 'models/WEIGHTS_LICENSE.md') {
    if (!(Test-Path -LiteralPath (Join-Path $payload $name))) {
        throw "缺少运行所需文件：$name"
    }
}
if (!(Test-Path -LiteralPath "$payload/CHANGELOG.md")) {
    CopyPayload "$repo/CHANGELOG.md" "$payload/CHANGELOG.md"
}
foreach ($path in $AdditionalFiles) {
    $item = Get-Item -LiteralPath $path
    if ($item.PSIsContainer) {
        foreach ($file in Get-ChildItem -LiteralPath $item.FullName -File -Recurse) {
            $rel = [IO.Path]::GetRelativePath($item.FullName, $file.FullName)
            CopyPayload $file.FullName (Join-Path "$payload/$($item.Name)" $rel)
        }
    } else {
        CopyPayload $item.FullName (Join-Path $payload $item.Name)
    }
}
if ((Get-FileHash -LiteralPath $exe).Hash -ne $sourceHash) {
    throw '收集文件时程序被其他构建修改，请等编译完成后重新打包。'
}
foreach ($dll in Get-ChildItem -LiteralPath $payload -Filter '*.dll') {
    RequireX64 $dll.FullName
}
$records = @(Get-ChildItem -LiteralPath $payload -File -Recurse | Sort-Object FullName | ForEach-Object {
    @{ path = [IO.Path]::GetRelativePath($payload, $_.FullName); sha256 = (Get-FileHash $_.FullName).Hash }
})
$records | ConvertTo-Json -Depth 3 | Set-Content "$report/payload.json" -Encoding utf8
@{
    version = $Version; storeVersion = $StoreVersion; sourceDirectory = $Source; exeSha256 = $sourceHash
    defaultStandard = $standards.default; additionalFiles = $AdditionalFiles
    sourceCommit = (git -C $repo rev-parse HEAD).Trim()
} | ConvertTo-Json | Set-Content "$report/build.json" -Encoding utf8

$setup = Join-Path $output "x64/ChihayaScaling-$Version-x64-Setup.exe"
$project = @{
    schemaVersion = 1
    application = @{
        id = 'tomh500.ChihayaScaling'; name = 'ChihayaScaling'; version = $Version
        publisher = 'tomh500'; architecture = 'x64'; entryPoint = 'ChihayaScaling.exe'
    }
    package = @{ source = $payload; output = $setup; compression = 'zstd'; compressionLevel = 9 }
    installation = @{
        scope = 'currentUser'; directory = '%LOCALAPPDATA%\Programs\ChihayaScaling'
        allowCustomDirectory = $true; registerApplication = $true; launchAfterInstall = $false
    }
    shortcuts = @{ desktop = $false; startMenu = $true }
    branding = @{ iconData = [Convert]::ToBase64String([IO.File]::ReadAllBytes("$payload/ChihayaScaling.png")) }
    legal = @{ licenseText = Get-Content "$payload/LICENSE" -Raw -Encoding utf8 }
}
$config = Join-Path $report 'installer.ninainstaller'
$project | ConvertTo-Json -Depth 12 | Set-Content $config -Encoding utf8
& $InstallerTool validate $config *> "$report/installer-validate.log"
if ($LASTEXITCODE -ne 0) {
    throw "Nina 安装器配置检查失败，日志目录：$report"
}
& $InstallerTool build $config *> "$report/installer-build.log"
if ($LASTEXITCODE -ne 0) {
    throw "x64 安装包生成失败，日志目录：$report"
}
$inspect = & $InstallerTool inspect $setup | ConvertFrom-Json
if ($LASTEXITCODE -ne 0 -or $inspect.application.version -ne $Version) {
    throw '生成的安装包信息检查失败。'
}
$inspect.application | ConvertTo-Json | Set-Content "$report/installer.json" -Encoding utf8

Copy-Item "$payload/*" -Destination $store -Recurse
$crtNames = @('msvcp140.dll', 'msvcp140_atomic_wait.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')
$crt = Get-ChildItem "${env:ProgramFiles}/Microsoft Visual Studio/*/*/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT" -Directory |
    Sort-Object FullName -Descending | Where-Object {
        $dir = $_.FullName
        @($crtNames | Where-Object { !(Test-Path -LiteralPath (Join-Path $dir $_)) }).Count -eq 0
    } | Select-Object -First 1
foreach ($name in $crtNames) {
    if (!(Test-Path -LiteralPath "$store/$name")) {
        if (!$crt) {
            throw '没有找到完整的 x64 MSVC 运行库，请安装对应的 Visual Studio C++ 工具。'
        }
        CopyPayload (Join-Path $crt.FullName $name) "$store/$name"
    }
    RequireX64 "$store/$name"
}
Add-Type -AssemblyName System.Drawing
$icon = [Drawing.Image]::FromFile("$store/ChihayaScaling.png")
try {
    foreach ($n in 44, 50, 150) {
        $bitmap = [Drawing.Bitmap]::new($n, $n)
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        try {
            $graphics.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $graphics.DrawImage($icon, 0, 0, $n, $n)
            $bitmap.Save("$store/Logo$n.png", [Drawing.Imaging.ImageFormat]::Png)
        } finally {
            $graphics.Dispose()
            $bitmap.Dispose()
        }
    }
} finally {
    $icon.Dispose()
}
$manifest = @"
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10"
 xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
 xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities"
 IgnorableNamespaces="uap rescap">
 <Identity Name="C4AEA416.ChihayaScaling" Publisher="CN=A6F19679-F6FF-43FC-BD55-2608BCF50775" Version="$StoreVersion" ProcessorArchitecture="x64"/>
 <Properties><DisplayName>ChihayaScaling</DisplayName><PublisherDisplayName>无损平方集团</PublisherDisplayName><Logo>Logo50.png</Logo></Properties>
 <Dependencies><TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.19041.0" MaxVersionTested="10.0.26100.0"/></Dependencies>
 <Resources><Resource Language="zh-CN"/><Resource Language="zh-TW"/><Resource Language="en-US"/><Resource Language="ja-JP"/></Resources>
 <Applications><Application Id="App" Executable="ChihayaScaling.exe" EntryPoint="Windows.FullTrustApplication">
  <uap:VisualElements DisplayName="ChihayaScaling" Description="ChihayaScaling" BackgroundColor="transparent" Square44x44Logo="Logo44.png" Square150x150Logo="Logo150.png"/>
 </Application></Applications>
 <Capabilities><rescap:Capability Name="runFullTrust"/></Capabilities>
</Package>
"@
$manifest | Set-Content "$store/AppxManifest.xml" -Encoding utf8
$msix = Join-Path $output "msix/ChihayaScaling-$Version-store-$StoreVersion-x64.msix"
& $makeappx.FullName pack /d $store /p $msix *> "$report/msix-build.log"
if ($LASTEXITCODE -ne 0) {
    throw "MSIX 生成失败，日志目录：$report"
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($msix)
try {
    foreach ($file in Get-ChildItem -LiteralPath $store -File -Recurse) {
        $name = [IO.Path]::GetRelativePath($store, $file.FullName).Replace('\', '/')
        $entry = $archive.GetEntry($name)
        if (!$entry) {
            throw "生成的 MSIX 缺少文件：$name"
        }
        $stream = $entry.Open()
        try {
            $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))
            if ($hash -ne (Get-FileHash -LiteralPath $file.FullName).Hash) {
                throw "生成的 MSIX 中文件内容不一致：$name"
            }
        } finally {
            $stream.Dispose()
        }
    }
} finally {
    $archive.Dispose()
}
Get-FileHash -LiteralPath $setup, $msix | Select-Object Path, Hash |
    ConvertTo-Json | Set-Content "$report/packages.json" -Encoding utf8
Write-Host ''
Write-Host '打包完成' -ForegroundColor Green
Write-Host "x64 安装包（普通下载安装用）：$setup"
Write-Host "微软商店提交包（未签名，上传合作伙伴中心用）：$msix"
Write-Host "打包记录和错误日志：$report"
Write-Host '再次提交同一份内容时，直接使用上面的 MSIX 文件，不要重新打包复用同一个商店包号。'
