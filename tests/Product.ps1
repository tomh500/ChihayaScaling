param([string]$Configuration="Release")
$dir=Join-Path $PSScriptRoot "../x64/$Configuration"
if (Test-Path -LiteralPath "$dir/app/ChihayaScaling.product") {
    $dir=Join-Path $dir 'app'
}
$name=(Get-Content -Raw -LiteralPath "$dir/ChihayaScaling.product").Trim()
if ($name -cnotin "ChihayaScaling.exe","ChihayaScalingPlus.exe","FluxScale-Chihaya.exe") {
    throw "Unexpected build product $name"
}
(Resolve-Path -LiteralPath "$dir/$name").Path
