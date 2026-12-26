param([Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$Installed, [string]$Vulkan, [string]$FsrEnabled,
      [string]$AllModels='false', [string]$Output, [string]$ChihayaCudaResources)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$out = Split-Path -LiteralPath $Exe
$name = [IO.Path]::GetFileNameWithoutExtension($Exe)
$files = [ordered]@{}
foreach ($file in "$name.exe",'yaml-cpp.dll','NOTICE.txt','LICENSE','ChihayaScaling-LICENSE.txt','PRIVACY.txt','ChihayaScaling.png') {
    $files[$file] = Join-Path $out $file
}
foreach ($lib in 'ninaui','nlohmann-json','yaml-cpp') {
    $files["licenses/$lib.txt"] = Join-Path $Installed "share/$lib/copyright"
}
if ($FsrEnabled -eq 'true') {
    foreach ($file in 'amd_fidelityfx_upscaler_dx12.dll','amd_fidelityfx_framegeneration_dx12.dll',
                      'licenses/amd-fsr/license.md','licenses/amd-fsr/3rdpartynotice.md') {
        $files[$file] = Join-Path $out $file
    }
}

# Package only the three known models. A partial model install is a build error.
$models = Join-Path $PSScriptRoot 'build/flyhigh/models'
if ($AllModels -eq 'true') {
    $models = Join-Path $out 'models'
} elseif (!(Test-Path -LiteralPath $models)) {
    $models = Join-Path $out 'models'
}
if (Test-Path -LiteralPath "$models/flyhighfg.bin") {
    foreach ($file in 'models.json','WEIGHTS_LICENSE.md','README.md') {
        $files["models/$file"] = Join-Path $models $file
    }
    foreach ($dir in '','flyhighfg2/','flyhighfg2s/') {
        foreach ($file in 'graph.json','flyhighfg.bin','flyhighfg.json') {
            $files["models/$dir$file"] = Join-Path $models "$dir$file"
        }
    }
} else {
    # The older portable layout keeps its original optional-model behavior.
    if (Get-ChildItem -LiteralPath $models -ErrorAction SilentlyContinue | Where-Object Name -notin 'frayxel','fsfg-base','fsfg-lite','fsfg-pro','rife-v4.22-lite','rife-v4.26') {
        throw 'Incomplete FlyHigh model files'
    }
    Write-Warning 'FlyHigh unavailable. Supply matching models in build/flyhigh/models.'
}
if ($AllModels -eq 'true') {
    $models=Join-Path $out 'models'
    foreach ($file in 'FSFG-LICENSE.txt','NOTICE-Models.txt') {
        $files["models/$file"]=Join-Path $models $file
    }
    foreach ($model in 'fsfg-base','fsfg-lite','fsfg-pro') {
        foreach ($file in 'graph.json','manifest.json','motion.bin') {
            $files["models/$model/$file"]=Join-Path $models "$model/$file"
        }
    }
    foreach ($model in 'rife-v4.22-lite','rife-v4.26') {
        foreach ($file in 'LICENSE-RIFE.txt','manifest.json','weights.bin') {
            $files["models/$model/$file"]=Join-Path $models "$model/$file"
        }
    }
}
$files['NOTICE-Frayxel.txt']=Join-Path $out 'NOTICE-Frayxel.txt'
if ($ChihayaCudaResources) {
    if ($AllModels -ne 'true') {
        throw 'Chihaya CUDA resources are available only in an explicitly selected development package.'
    }
    $cudaRoot = [IO.Path]::GetFullPath($ChihayaCudaResources)
    $catalog = Join-Path $cudaRoot 'base/Chihaya-CUDA/catalog.json'
    if (!(Test-Path -LiteralPath $catalog) -or (Get-FileHash -LiteralPath $catalog -Algorithm SHA256).Hash -ne 'AE35E46ACE563FEAD90E7AFEA3DC3DB064887546315E86AF7227898D8E988A1B') {
        throw 'Missing or mismatched Chihaya CUDA catalog.'
    }
    foreach ($file in Get-ChildItem -LiteralPath $cudaRoot -File -Recurse) {
        $relative = [IO.Path]::GetRelativePath($cudaRoot, $file.FullName).Replace('\', '/')
        $files["ChihayaCUDA/$relative"] = $file.FullName
    }
}
foreach ($prefix in '','frayxel081/') {
    if ($Vulkan -eq 'true') {
        $files["${prefix}frayxel_vk.dll"]=Join-Path $out "${prefix}frayxel_vk.dll"
    }
    foreach ($file in 'frayxel_d3d12.dll','frayxel_gpu.dll','LICENSE-Frayxel.txt','models/frayxel/motion.json') {
        $files["$prefix$file"] = Join-Path $out "$prefix$file"
    }
}

if (!$Output) {
    $root = Split-Path -Parent $out
    $Output = Join-Path $root "packages/portable/$name-win-x64.zip"
}
$zip = [IO.Path]::GetFullPath($Output)
New-Item -ItemType Directory -Path (Split-Path -Parent $zip) -Force | Out-Null
$temp = "$zip.$([guid]::NewGuid()).tmp"
try {
    $archive = [IO.Compression.ZipFile]::Open($temp,'Create')
    try {
        foreach ($file in $files.GetEnumerator()) {
            $null = [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$file.Value,$file.Key)
        }
    } finally { $archive.Dispose() }
    # Lossless Scaling is supplied by the user's Steam installation only.
    $check = [IO.Compression.ZipFile]::OpenRead($temp)
    try {
        if ($check.Entries.Count -ne $files.Count) { throw 'Unexpected package contents' }
        foreach ($entry in $check.Entries) {
            if ($entry.Name -match '^(Lossless.*|steam_api.*|fluxscale-engine)\.(dll|exe)$') {
                throw "External runtime must not be redistributed: $($entry.Name)"
            }
            if (!$files.Contains($entry.FullName) -or !$entry.Length) {
                throw "Unexpected or empty package entry: $($entry.FullName)"
            }
        }
    } finally { $check.Dispose() }
    Move-Item -LiteralPath $temp -Destination $zip -Force
    Write-Host "Portable package $zip"
} finally {
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp }
}
