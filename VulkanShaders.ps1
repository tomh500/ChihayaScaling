param([string]$Compiler,[string]$Directory)
$ErrorActionPreference='Stop'
$compute=$false
$linux=[IO.Path]::GetExtension($Compiler) -eq ''
if ($linux) {
    $wsl="$env:WINDIR\System32\wsl.exe"
    if (Test-Path "$env:WINDIR\Sysnative\wsl.exe") {$wsl="$env:WINDIR\Sysnative\wsl.exe"}
    $distro=$env:CHIHAYA_WSL
    if (!$distro -and (Test-Path "$PSScriptRoot/build/wsl-distro.txt")) {
        $distro=(Get-Content "$PSScriptRoot/build/wsl-distro.txt" -First 1).Trim()
    }
    $options=if ($distro) {'-d',$distro} else {@()}
    $Compiler=(& $wsl @options -e wslpath -a $Compiler)
    $root=(& $wsl @options -e wslpath -a $PSScriptRoot)
    if (!$root -or !$Compiler) {throw 'WSL paths unavailable. Check CHIHAYA_WSL.'}
}
Push-Location $Directory
try {
    foreach ($entry in 'screen','enhance','lanczos','lanczosPlus','bicubic','easu','rcas','nis',
                        'evaluate','convolution','matchCells','inputPlanes','convolutionPlus',
                        'convolutionUnit','detectHud','lockHud','compose') {
        $file='Scaling'
        $flags=@('-S','frag','--shift-sampler-binding','1','--shift-UBO-binding','2')
        if ($entry -eq 'screen') {$flags=@('-S','vert','--invert-y')}
        if ($entry -eq 'evaluate') {$compute=$true}
        if ($compute) {
            $file=if ($entry -eq 'convolutionPlus') {'GenerationPlus'} else {'Generation'}
            $flags=@('-S','comp','-DCHI_SPIRV=1','--shift-sampler-binding','6')
        }
        $source=Join-Path $PSScriptRoot "$file.hlsl"
        if ($linux) {
            & $wsl @options -e $Compiler -D -V @flags -e $entry --vn "shader_$entry" "$root/$file.hlsl" -o "$entry.spv.h"
        } else {
            & $Compiler -D -V @flags -e $entry --vn "shader_$entry" $source -o "$entry.spv.h"
        }
        if ($LASTEXITCODE) {throw "SPIR-V compilation failed for $entry"}
    }
} finally {Pop-Location}
