param([string]$Compiler,[string]$Directory)
$ErrorActionPreference='Stop'
$compute=$false
$linux=[IO.Path]::GetExtension($Compiler) -eq ''
if ($linux) {
    $wsl="$env:WINDIR\System32\wsl.exe"
    if (Test-Path "$env:WINDIR\Sysnative\wsl.exe") {$wsl="$env:WINDIR\Sysnative\wsl.exe"}
    $Compiler=(& $wsl -d Ubuntu -e wslpath -a $Compiler)
    $root=(& $wsl -d Ubuntu -e wslpath -a $PSScriptRoot)
}
Push-Location $Directory
try {
    foreach ($entry in 'screen','enhance','lanczosPlus','bicubic','easu','rcas','nis',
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
            & $wsl -d Ubuntu -e $Compiler -D -V @flags -e $entry --vn "shader_$entry" "$root/$file.hlsl" -o "$entry.spv.h"
        } else {
            & $Compiler -D -V @flags -e $entry --vn "shader_$entry" $source -o "$entry.spv.h"
        }
        if ($LASTEXITCODE) {throw "SPIR-V compilation failed for $entry"}
    }
} finally {Pop-Location}
