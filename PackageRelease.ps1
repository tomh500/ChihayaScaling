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
    if ($value -match '^(?:Release )?(\d+\.\d+\.\d+(?:-last)?)(?:\.0)?$') {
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
            throw "Invalid PE file: $Path"
        }
        $stream.Position = $offset
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw "Expected an x64 executable or DLL: $Path"
        }
    } finally {
        $reader.Dispose()
    }
}

function CopyPayload([string]$From, [string]$To) {
    $parent = Split-Path -Parent $To
    New-Item -ItemType Directory -Path $parent -Force | Out-Null
    if (Test-Path -LiteralPath $To) {
        throw "Duplicate package path; preserve existing file: $To"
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
                throw "Missing MSIX manifest: $($file.FullName)"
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
        throw 'No Release executable found. Build Release|x64 first or pass -Source.'
    }
    $Source = $newest.DirectoryName
}
$Source = [IO.Path]::GetFullPath((Ask 'Release files directory' $Source))
$exe = Join-Path $Source 'ChihayaScaling.exe'
RequireX64 $exe
$builtVersion = FileVersion $exe
if (!$builtVersion) {
    throw 'The selected executable is not a formal Release version.'
}
if (!$Version) {
    $Version = Ask 'Release version' $builtVersion
}
if (($Version -notmatch '^\d+\.\d+\.\d+$' -and $Version -ne '0.1.4-last') -or $Version -ne $builtVersion) {
    throw "Version must match the built executable: $builtVersion"
}
$numericVersion = $Version -replace '-last$', ''
foreach ($part in $numericVersion.Split('.')) {
    if ([long]$part -gt 65535) {
        throw 'MSIX version components must not exceed 65535.'
    }
}
# 产品版本与商店包号独立；第四段保留为零，同一天按本地已生成包递增。
if (!$StoreVersion) {
    $today = Get-Date
    $candidate = [version]"$($today.Year).$($today.Month * 100 + $today.Day).1.0"
    if ($candidate -le $highestStoreVersion) {
        if ($highestStoreVersion.Build -ge 65535) {
            throw 'Store build counter exhausted. Specify a new -StoreVersion.'
        }
        $candidate = [version]"$($highestStoreVersion.Major).$($highestStoreVersion.Minor).$($highestStoreVersion.Build + 1).0"
    }
    $StoreVersion = Ask 'Store package version (independent of the app version)' $candidate.ToString()
}
if ($StoreVersion -notmatch '^\d+\.\d+\.\d+\.0$') {
    throw 'Store package version requires four numeric parts with a final zero.'
}
foreach ($part in $StoreVersion.Split('.')) {
    if ([long]$part -gt 65535) {
        throw 'Store package version components must not exceed 65535.'
    }
}
if ([version]$StoreVersion -le $highestStoreVersion) {
    throw "Store package version must exceed locally allocated $highestStoreVersion. Reuse the existing package without rebuilding, or choose a new package number."
}
$standards = & $exe --standards | ConvertFrom-Json
$selected = @($standards.standards | Where-Object { $_.release -eq $Version -and $_.available })
$expectedStandard = $null
if ($selected.Count -eq 1) {
    $expectedStandard = $selected[0].id
}
if ($Version -eq '0.1.4-last') {
    $expectedStandard = $standards.latest_release
}
if ($LASTEXITCODE -ne 0 -or $selected.Count -ne 1 -or $standards.default -ne $expectedStandard) {
    throw "The default standard must match the selected Release $Version."
}

if (!$NonInteractive) {
    while ($true) {
        $extra = (Read-Host 'Additional file or directory (empty finishes)').Trim().Trim('"')
        if (!$extra) {
            break
        }
        $AdditionalFiles += $extra
    }
}
if (!$InstallerTool) {
    $InstallerTool = Join-Path (Split-Path $repo -Parent) 'SQInstallerCreator/out/Release/SQInstaller.exe'
}
$InstallerTool = Ask 'Nina Installer CLI' $InstallerTool
if (!(Test-Path -LiteralPath $InstallerTool)) {
    throw "Nina Installer CLI not found: $InstallerTool"
}
$sdk = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10/bin'
$makeappx = Get-ChildItem "$sdk/*/x64/makeappx.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
if (!$makeappx) {
    throw 'Windows SDK MakeAppx is required.'
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss-fff'
$output = Join-Path $repo "x64/Release/packages/$Version/$stamp"
$stage = Join-Path $repo "x64/Release/staging/$Version/$stamp"
$payload = Join-Path $stage 'payload'
$store = Join-Path $stage 'store'
$report = Join-Path $output 'reports'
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
        throw "External commercial runtime must not be redistributed: $($file.Name)"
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
        throw "Required payload folder is missing: $from"
    }
    foreach ($file in Get-ChildItem -LiteralPath $from -File -Recurse) {
        if (($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
            throw "Symbolic payload files require explicit staging: $($file.FullName)"
        }
        $rel = [IO.Path]::GetRelativePath($Source, $file.FullName)
        CopyPayload $file.FullName (Join-Path $payload $rel)
    }
}
foreach ($name in 'yaml-cpp.dll', 'ChihayaScaling.png', 'LICENSE', 'NOTICE.txt', 'PRIVACY.txt',
                 'ChihayaScaling-LICENSE.txt', 'models/models.json', 'models/WEIGHTS_LICENSE.md') {
    if (!(Test-Path -LiteralPath (Join-Path $payload $name))) {
        throw "Required runtime file is missing: $name"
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
    throw 'Build output changed during staging. Retry after the build finishes.'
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
    throw "Installer validation failed: $report"
}
& $InstallerTool build $config *> "$report/installer-build.log"
if ($LASTEXITCODE -ne 0) {
    throw "Installer creation failed: $report"
}
$inspect = & $InstallerTool inspect $setup | ConvertFrom-Json
if ($LASTEXITCODE -ne 0 -or $inspect.application.version -ne $Version) {
    throw 'Installer inspection failed.'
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
            throw 'A complete installed x64 MSVC CRT is required.'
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
    throw "MSIX creation failed: $report"
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($msix)
try {
    foreach ($file in Get-ChildItem -LiteralPath $store -File -Recurse) {
        $name = [IO.Path]::GetRelativePath($store, $file.FullName).Replace('\', '/')
        $entry = $archive.GetEntry($name)
        if (!$entry) {
            throw "Missing MSIX payload: $name"
        }
        $stream = $entry.Open()
        try {
            $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))
            if ($hash -ne (Get-FileHash -LiteralPath $file.FullName).Hash) {
                throw "MSIX payload differs: $name"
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
Write-Host "x64 installer: $setup"
Write-Host "Unsigned Store MSIX: $msix"
Write-Host "Build records: $report"
