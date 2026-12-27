param([Parameter(Mandatory)][string]$Output,[string]$Vulkan=$env:VULKAN_SDK,[string]$Dxc)
$ErrorActionPreference='Stop'
function Build-FrayxelRuntime([string]$version, [string]$revision, [string]$destination) {
$source=Join-Path $PSScriptRoot "build/frayxel$version-src"
$url='https://github.com/shiquc/Frayxel-Frame-Generation.git'
if (!(Test-Path -LiteralPath $source)) {
    git init $source
    if ($LASTEXITCODE) {throw 'Cannot prepare the Frayxel source tree'}
    git -C $source fetch --no-tags --depth=1 $url $revision
    if ($LASTEXITCODE) {throw 'Cannot fetch the pinned Frayxel revision'}
    git -C $source -c core.autocrlf=false checkout --detach $revision
    if ($LASTEXITCODE) {throw 'Cannot check out the pinned Frayxel revision'}
}
$head=git -C $source rev-parse HEAD
$changes=git -C $source status --porcelain
if ($LASTEXITCODE -or $head -ne $revision -or $changes) {throw "Expected clean Frayxel $revision in $source"}

if (Test-Path "$PSScriptRoot/build/dxc/bin/x64/dxc.exe") {
    $Dxc="$PSScriptRoot/build/dxc/bin/x64/dxc.exe"
} elseif (Test-Path "$PSScriptRoot/build/vcpkg_installed/x64-windows/tools/directx-dxc/dxc.exe") {
    $Dxc="$PSScriptRoot/build/vcpkg_installed/x64-windows/tools/directx-dxc/dxc.exe"
} elseif (Test-Path "$Vulkan/Bin/dxc.exe") {
    $Dxc="$Vulkan/Bin/dxc.exe"
} elseif (!$Dxc -or !(Test-Path -LiteralPath $Dxc)) {
    $Dxc=(Get-Command dxc.exe -ErrorAction SilentlyContinue).Source
    if (!$Dxc) {
        $Dxc=Get-Item "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\dxc.exe" |
            Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
    }
}
if (!$Dxc) {throw 'A DirectX Shader Compiler is required; Vulkan builds also need SPIR-V support'}
$targets=@('frayxel_gpu','frayxel_d3d12')
$options=@('-DBUILD_TESTING=OFF','-DFRAYXEL_D3D12=ON',"-DFX_DXC=$Dxc")
if (!$Vulkan) {$Vulkan=Join-Path $PSScriptRoot 'build/VulkanSDK'}
$build=Join-Path $PSScriptRoot "build/frayxel$version-msvc"
if ((Test-Path "$Vulkan/Include/vulkan/vulkan.h") -and (Test-Path "$Vulkan/Lib/vulkan-1.lib")) {
    $env:VULKAN_SDK=$Vulkan
    $targets+='frayxel_vk'
    $options+='-DFRAYXEL_VULKAN=ON'
    $build+='-vk'
}
# Build only the native C++ libraries. Neither the SDK archives nor the sample player are used.
$env:DOTNET_CLI_UI_LANGUAGE='en-US'
$env:VSLANG='1033'
cmake -S $source -B $build -A x64 @options
if ($LASTEXITCODE) {throw 'Frayxel configure failed'}
cmake --build $build --config Release --target @targets
if ($LASTEXITCODE) {throw 'Frayxel build failed'}
New-Item -ItemType Directory -Path "$destination/models/frayxel" -Force | Out-Null
foreach ($target in $targets) {
    Copy-Item -LiteralPath "$build/Release/$target.dll" -Destination $destination -Force
}
Copy-Item -LiteralPath "$source/frayxel/motion.json" -Destination "$destination/models/frayxel/" -Force
Copy-Item -LiteralPath "$source/LICENSE" -Destination "$destination/LICENSE-Frayxel.txt" -Force
}
Build-FrayxelRuntime '075' '40be0bc8d3a07b5ec9baa494b97ce639125f2532' $Output
Build-FrayxelRuntime '081' '3a55c085edd488c5211131b61360f08f1499797d' "$Output/frayxel081"
# 0.8.1 predates fxGetVersion. Bind the executable to this build's exact DLLs.
$header = Join-Path $PSScriptRoot 'build/Frayxel081Hashes.h'
$lines = @('#pragma once')
foreach ($name in 'frayxel_gpu','frayxel_d3d12','frayxel_vk') {
    $file = "$Output/frayxel081/$name.dll"
    $hash = ''
    if (Test-Path -LiteralPath $file) {
        $sha = [System.Security.Cryptography.SHA256]::Create()
        try {
            $hash = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($file))).Replace('-', '')
        } finally {
            $sha.Dispose()
        }
    }
    $lines += 'inline constexpr char ' + $name + '_081[] = "' + $hash + '";'
}
$content = ($lines -join [Environment]::NewLine) + [Environment]::NewLine
if (![IO.File]::Exists($header) -or [IO.File]::ReadAllText($header) -cne $content) {
    [IO.File]::WriteAllText($header, $content, [Text.Encoding]::ASCII)
}
Copy-Item -LiteralPath "$PSScriptRoot/NOTICE-Frayxel.txt" -Destination $Output -Force
