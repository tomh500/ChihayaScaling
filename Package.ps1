param([Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$Installed, [string]$Vulkan, [string]$FsrEnabled,
      [string]$AllModels='false', [string]$Output, [string]$ChihayaCudaResources,
      [ValidateSet('Release','Debug')][string]$Configuration='Release')
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$out = Split-Path -LiteralPath $Exe
$name = [IO.Path]::GetFileNameWithoutExtension($Exe)
$files = [ordered]@{}
foreach ($file in "$name.exe",'NOTICE.txt','LICENSE','ChihayaScaling-LICENSE.txt','PRIVACY.txt','ChihayaScaling.png') {
    $files[$file] = Join-Path $out $file
}
$yamlRuntime = 'yaml-cpp.dll'
if ($Configuration -eq 'Debug') {
    $yamlRuntime = 'yaml-cppd.dll'
}
$files[$yamlRuntime] = Join-Path $out $yamlRuntime
foreach ($lib in 'ninaui','nlohmann-json','yaml-cpp') {
    $files["licenses/$lib.txt"] = Join-Path $Installed "share/$lib/copyright"
}
if ($FsrEnabled -eq 'true') {
    foreach ($file in 'amd_fidelityfx_upscaler_dx12.dll','amd_fidelityfx_framegeneration_dx12.dll',
                      'licenses/amd-fsr/license.md','licenses/amd-fsr/3rdpartynotice.md') {
        $files[$file] = Join-Path $out $file
    }
}

# Preserve the original three-model layout when AllModels is false.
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
    $index = Get-Content -LiteralPath $catalog -Raw | ConvertFrom-Json
    foreach ($model in 'Chihaya-sq','Chihaya-lemoe','Chihaya-yaoxi','Chihaya-tsuki') {
        foreach ($entry in $index.models.$model.sha256.PSObject.Properties) {
            $path = Join-Path $cudaRoot "base/Chihaya-CUDA/$model/$($entry.Name)"
            if (!(Test-Path -LiteralPath $path) -or (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $entry.Value) {
                throw "Missing or mismatched Chihaya resource: $model/$($entry.Name)"
            }
        }
    }
    $kernels = [ordered]@{
        MotionSR = '5249AA1BFB7517D3B60465853F9254C68A83EB678C0A5E1FB1D385CC2EA40E11'
        Swift = 'DE16EA4AC2BE561764F4BC0DBB05E40F4F6F84004EA7E74343E470A65AA171C7'
        Quarter = '8560F806C269B8B7B3EA16FDC98B904516A994CC8325E6EE7C35669B7BB52346'
    }
    foreach ($kernel in $kernels.GetEnumerator()) {
        $path = Join-Path $cudaRoot "base/Chihaya-CUDA/CUDA/$($kernel.Key)/kernel.cu"
        if (!(Test-Path -LiteralPath $path) -or (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $kernel.Value) {
            throw "Missing or mismatched Chihaya CUDA kernel: $($kernel.Key)"
        }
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
