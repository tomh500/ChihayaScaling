param([Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$spec=Get-Content -LiteralPath "$PSScriptRoot/tests/Parity.json" -Raw | ConvertFrom-Json
$Output=[IO.Path]::GetFullPath($Output)
New-Item -ItemType Directory -Path $Output -Force | Out-Null

function Confirm-Revision([string]$Revision,[string]$Url) {
    $found=git -C $PSScriptRoot rev-parse --verify --quiet "$Revision^{commit}"
    if ($LASTEXITCODE) {
        git -C $PSScriptRoot fetch --quiet --no-tags $Url $Revision
        if ($LASTEXITCODE) {throw "Cannot fetch model revision $Revision"}
    }
}
function Export-Models([string]$Revision,[string[]]$Files) {
    $missing=$false
    foreach ($file in $Files) {
        $path=Join-Path $Output $file.Substring(7)
        $expected=git -C $PSScriptRoot rev-parse "$Revision`:$file"
        if ($LASTEXITCODE) {throw "Missing model blob $file"}
        if (!(Test-Path -LiteralPath $path)) {
            $missing=$true
        } else {
            $actual=git -C $PSScriptRoot hash-object --no-filters -- $path
            if ($LASTEXITCODE -or $actual -ne $expected) {$missing=$true}
        }
    }
    if (!$missing) {return}
    $temp=Join-Path $PSScriptRoot "build/models-$([guid]::NewGuid())"
    $zip="$temp.zip"
    try {
        git -C $PSScriptRoot -c core.autocrlf=false -c core.eol=lf archive --format=zip "--output=$zip" $Revision -- @Files
        if ($LASTEXITCODE) {throw "Cannot export model snapshot $Revision"}
        [IO.Compression.ZipFile]::ExtractToDirectory($zip,$temp)
        foreach ($file in $Files) {
            $relative=$file.Substring(7)
            $path=Join-Path $Output $relative
            New-Item -ItemType Directory -Path (Split-Path $path) -Force | Out-Null
            Copy-Item -LiteralPath (Join-Path $temp $file) -Destination $path -Force
            $actual=git -C $PSScriptRoot hash-object --no-filters -- $path
            $expected=git -C $PSScriptRoot rev-parse "$Revision`:$file"
            if ($LASTEXITCODE -or $actual -ne $expected) {throw "Model checksum mismatch: $relative"}
        }
    } finally {
        # Only remove this task's GUID directory inside build.
        $build=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'build'))+[IO.Path]::DirectorySeparatorChar
        $resolved=[IO.Path]::GetFullPath($temp)
        if (!$resolved.StartsWith($build,[StringComparison]::OrdinalIgnoreCase)) {throw 'Unexpected export path'}
        if (Test-Path -LiteralPath $temp) {Remove-Item -LiteralPath $temp -Recurse -Force}
        if (Test-Path -LiteralPath $zip) {Remove-Item -LiteralPath $zip -Force}
    }
}

Confirm-Revision $spec.source 'https://github.com/getflyhigh/flyhigh-engine.git'
Confirm-Revision $spec.upstream 'https://github.com/kldhsh123/FluxScale.git'
$sourceTree=git -C $PSScriptRoot rev-parse "$($spec.source):models"
$fluxTree=git -C $PSScriptRoot rev-parse "$($spec.upstream):models"
if ($LASTEXITCODE -or $sourceTree -ne $spec.sourceModelsTree -or $fluxTree -ne $spec.fluxScaleModelsTree) {
    throw 'Model tree does not match Parity.json'
}
$fly=@('models/models.json','models/WEIGHTS_LICENSE.md','models/README.md')
foreach ($dir in '','flyhighfg2/','flyhighfg2s/') {
    foreach ($file in 'graph.json','flyhighfg.bin','flyhighfg.json') {$fly+="models/$dir$file"}
}
Export-Models $spec.source $fly
$flux=@()
foreach ($model in 'fsfg-base','fsfg-lite','fsfg-pro') {
    foreach ($file in 'graph.json','manifest.json','motion.bin') {$flux+="models/$model/$file"}
}
foreach ($model in 'rife-v4.22-lite','rife-v4.26') {
    foreach ($file in 'LICENSE-RIFE.txt','manifest.json','weights.bin') {$flux+="models/$model/$file"}
}
Export-Models $spec.upstream $flux

# Keep the FSFG attribution and the exact license beside its weights.
$licenseRevision='b4d5b9a8b5a92cf54cf2ba4260c144e9dab0fb23'
Confirm-Revision $licenseRevision 'https://github.com/kldhsh123/FluxScale-Models.git'
$license=Join-Path $Output 'FSFG-LICENSE.txt'
$archive=Join-Path $PSScriptRoot "build/license-$([guid]::NewGuid()).zip"
$folder=$archive.Substring(0,$archive.Length-4)
try {
    git -C $PSScriptRoot -c core.autocrlf=false -c core.eol=lf archive --format=zip "--output=$archive" $licenseRevision LICENSE
    if ($LASTEXITCODE) {throw 'Cannot export FSFG license'}
    [IO.Compression.ZipFile]::ExtractToDirectory($archive,$folder)
    Copy-Item -LiteralPath (Join-Path $folder 'LICENSE') -Destination $license -Force
} finally {
    $build=[IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'build'))+[IO.Path]::DirectorySeparatorChar
    if (![IO.Path]::GetFullPath($folder).StartsWith($build,[StringComparison]::OrdinalIgnoreCase)) {
        throw 'Unexpected license export path'
    }
    if (Test-Path -LiteralPath $folder) {Remove-Item -LiteralPath $folder -Recurse -Force}
    if (Test-Path -LiteralPath $archive) {Remove-Item -LiteralPath $archive -Force}
}
Copy-Item -LiteralPath "$PSScriptRoot/NOTICE-Models.txt" -Destination $Output -Force
Write-Host "Verified FlyHigh $($spec.source), FluxScale $($spec.upstream) model snapshots."
