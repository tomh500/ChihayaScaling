param([Parameter(Mandatory)][string]$Output,[string]$Vulkan=$env:VULKAN_SDK,[string]$Dxc)
$ErrorActionPreference='Stop'
$source=Join-Path $PSScriptRoot 'build/frayxel075-src'
$revision='40be0bc8d3a07b5ec9baa494b97ce639125f2532'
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
$build=Join-Path $PSScriptRoot 'build/frayxel075-msvc'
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
New-Item -ItemType Directory -Path "$Output/models/frayxel" -Force | Out-Null
foreach ($target in $targets) {
    Copy-Item -LiteralPath "$build/Release/$target.dll" -Destination $Output -Force
}
Copy-Item -LiteralPath "$source/frayxel/motion.json" -Destination "$Output/models/frayxel/" -Force
Copy-Item -LiteralPath "$source/LICENSE" -Destination "$Output/LICENSE-Frayxel.txt" -Force
Copy-Item -LiteralPath "$PSScriptRoot/NOTICE-Frayxel.txt" -Destination $Output -Force
