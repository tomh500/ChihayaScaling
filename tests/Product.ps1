param([string]$Configuration="Release")
$dir=Join-Path $PSScriptRoot "../x64/$Configuration"
$name=(Get-Content -Raw -LiteralPath "$dir/ChihayaScaling.product").Trim()
if ($name -cnotin "ChihayaScaling.exe","ChihayaScaling-Lite.exe","FluxScale-Chihaya.exe") {
    throw "Unexpected build product $name"
}
(Resolve-Path -LiteralPath "$dir/$name").Path
