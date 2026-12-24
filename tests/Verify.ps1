#requires -Version 7.4
param(
    [ValidateSet('Plan','Short','Full','Matrix')][string]$Stage='Plan',
    [ValidateSet('Release','Debug')][string]$Configuration='Release',
    [string]$ReferenceEngine='',
    [string]$Output='',
    [string]$PlayerEvidence='',
    [ValidateRange(5,12)][int]$Pairs=5,
    [switch]$Force
)
$ErrorActionPreference='Stop'
$candidate=& "$PSScriptRoot/Product.ps1" $Configuration
$main=(git -C "$PSScriptRoot/.." worktree list --porcelain |
    Where-Object { $_.StartsWith('worktree ') } | Select-Object -First 1).Substring(9)
if (!$Output) {$Output=Join-Path $main '_work/核查/2026-12-24'}
$Output=[IO.Path]::GetFullPath($Output)
$cache=Join-Path $Output 'records'
New-Item -ItemType Directory -Path $cache -Force | Out-Null

function Get-InputFingerprint {
    $files=[ordered]@{}
    foreach ($exe in @($candidate,$ReferenceEngine) | Where-Object {$_} | Select-Object -Unique) {
        $exe=(Resolve-Path -LiteralPath $exe).Path
        $folder=Split-Path -LiteralPath $exe
        $paths=@($exe)
        $paths+=@(Get-ChildItem -LiteralPath $folder -Filter '*.dll' -File | Select-Object -ExpandProperty FullName)
        $modelDir=Join-Path $folder 'models'
        if (Test-Path -LiteralPath $modelDir) {
            $paths+=@(Get-ChildItem -LiteralPath $modelDir -Recurse -File | Select-Object -ExpandProperty FullName)
        }
        foreach ($path in $paths | Sort-Object -Unique) {$files[$path]=(Get-FileHash -LiteralPath $path).Hash}
    }
    foreach ($path in Get-ChildItem -LiteralPath $PSScriptRoot -File | Sort-Object Name) {
        $files[$path.FullName]=(Get-FileHash -LiteralPath $path.FullName).Hash
    }
    if ($PlayerEvidence) {
        $path=(Resolve-Path -LiteralPath $PlayerEvidence).Path
        $files[$path]=(Get-FileHash -LiteralPath $path).Hash
    }
    $gpu=@(Get-CimInstance Win32_VideoController | Sort-Object PNPDeviceID |
        Select-Object PNPDeviceID,DriverVersion,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentRefreshRate)
    $envs=@(Get-ChildItem Env: | Where-Object {$_.Name.StartsWith('CHIHAYA_')} |
        Sort-Object Name | Select-Object Name,Value)
    $data=[ordered]@{files=$files;gpu=$gpu;os=[Environment]::OSVersion.VersionString
        configuration=$Configuration;pairs=$Pairs;playerEvidence=$PlayerEvidence;environment=$envs}
    $text=$data | ConvertTo-Json -Depth 12 -Compress
    return [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($text)))
}

function Invoke-Verification([string]$Name,[scriptblock]$Run) {
    $fingerprint=Get-InputFingerprint
    if (!$Force) {
        foreach ($file in Get-ChildItem -LiteralPath $cache -Filter '*.json' -File | Sort-Object LastWriteTimeUtc -Descending) {
            $prior=Get-Content -LiteralPath $file.FullName -Raw | ConvertFrom-Json
            if ($prior.name -ne $Name -or $prior.fingerprint -ne $fingerprint -or !$prior.completed) {continue}
            $intact=$true
            foreach ($artifact in $prior.artifacts) {
                if (!(Test-Path -LiteralPath $artifact.path) -or
                    (Get-FileHash -LiteralPath $artifact.path).Hash -ne $artifact.sha256) {$intact=$false;break}
            }
            if ($intact) {
                Write-Host "SKIP $Name : recorded $($prior.status); $($prior.folder)"
                if ($prior.status -eq 'failed') {$script:failures++}
                return
            }
        }
    }
    $folder=Join-Path $Output ("{0}-{1}-{2}" -f (Get-Date -Format 'yyyyMMdd-HHmmss'),$Name,[guid]::NewGuid().ToString('N').Substring(0,8))
    New-Item -ItemType Directory -Path $folder | Out-Null
    $status='executed'
    $errorText=''
    try {
        & $Run $folder *>&1 | Tee-Object -FilePath (Join-Path $folder 'run.log') | Out-Host
        if ((Get-InputFingerprint) -ne $fingerprint) {throw 'Inputs changed; results are diagnostic only'}
    } catch {
        $status='failed'
        $errorText=$_.Exception.Message
        Write-Warning "$Name : $errorText"
    }
    $artifacts=@(Get-ChildItem -LiteralPath $folder -Recurse -File | Sort-Object FullName |
        ForEach-Object {[ordered]@{path=$_.FullName;sha256=(Get-FileHash -LiteralPath $_.FullName).Hash}})
    $record=[ordered]@{name=$Name;fingerprint=$fingerprint;completed=$true;status=$status
        utc=[DateTime]::UtcNow.ToString('o');folder=$folder;error=$errorText;artifacts=$artifacts}
    $record | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $cache "$([guid]::NewGuid()).json") -Encoding utf8
    if ($status -eq 'failed') {$script:failures++}
}

function Run-Native([string]$Argument,[string]$Folder) {
    $name=$Argument.TrimStart('-')
    $p=Start-Process -FilePath $candidate -ArgumentList $Argument -Wait -PassThru -WindowStyle Hidden `
        -RedirectStandardOutput (Join-Path $Folder "$name.out") -RedirectStandardError (Join-Path $Folder "$name.err")
    if ($p.ExitCode) {throw "$Argument exited $($p.ExitCode)"}
    Write-Host "$Argument : exit 0"
}

$failures=0
if ($Stage -eq 'Plan') {
    Write-Host 'No tests were run. Choose one stage:'
    Write-Host '  -Stage Short   core, model, FSR and UI smoke checks'
    Write-Host '  -Stage Full    one complete 200-case round on each DirectX backend, paired performance and Vulkan performance'
    Write-Host '  -Stage Matrix  per-model normal/Plus performance on supported backends'
    Write-Host 'Matrix reports GPU targets and confidence intervals separately; it does not certify player experience or image quality.'
    Write-Host 'Full and Matrix require -ReferenceEngine <FluxScale 0.2.9 engine.exe>.'
    Write-Host 'Completed checks with identical binaries, models, scripts, GPU/driver, display and options are skipped.'
    Write-Host 'Use -Force only to request another round. Old reports are always kept.'
    Write-Host "Candidate: $candidate"
    Write-Host "Output: $Output"
    return
}
if ($Stage -eq 'Short') {
    foreach ($argument in '--standards','--self-test','--model-test','--fsr3-test','--fsr3-test-low','--smoke') {
        $current=$argument
        Invoke-Verification $current.TrimStart('-') {param($folder) Run-Native $current $folder}
    }
} else {
    if (!$ReferenceEngine) {throw 'Supply -ReferenceEngine for the immutable FluxScale reference'}
    $ReferenceEngine=(Resolve-Path -LiteralPath $ReferenceEngine).Path
    if ($Stage -eq 'Full') {
        Invoke-Verification 'full-200-all-directx' {
            param($folder)
            $invoke=@{ReferenceEngine=$ReferenceEngine;Configuration=$Configuration;AllRenderers=$true
                Capture=@('wgc','dxgi','wgc-cpu','wgc-d3d12','wgc-full','dxgi-full','wgc-hdr','wgc-independent')
                Images=$true;Motion=$true;CursorWarp=$true;Scenes=$true;Ui=$true;Performance=$true
                ComparePlusPerformance=$true;IncludeVulkan=$true;PerformancePairs=$Pairs;PerformanceStandard=1
                RequireBase=$true;Report=(Join-Path $folder 'parity')}
            if ($PlayerEvidence) {$invoke.PlayerEvidence=$PlayerEvidence}
            & "$PSScriptRoot/Parity.ps1" @invoke
            foreach ($renderer in 'dx11','dx11-enhanced','dx12') {
                $report=Get-Content -LiteralPath (Join-Path $folder "parity-$renderer.json") -Raw | ConvertFrom-Json
                if (@($report.cases.PSObject.Properties).Count -ne 200) {throw "Incomplete $renderer report"}
                Write-Host "$renderer : $($report.passed)/200, failed=$($report.failed), untested=$($report.untested)"
            }
        }
    } else {
        $jobs=@()
        foreach ($model in 'flyhighfg','flyhighfg2','flyhighfg2s','fsfg-base','fsfg-lite','fsfg-pro') {
            foreach ($renderer in 'dx11','dx11-enhanced','dx12','vulkan') {
                $jobs+=@{model=$model;renderer=$renderer}
            }
        }
        foreach ($model in 'rife-v4.22-lite','rife-v4.26') {
            foreach ($renderer in 'dx11','dx11-enhanced','dx12') {$jobs+=@{model=$model;renderer=$renderer}}
        }
        foreach ($model in 'FrayxelStandard','FrayxelPerformance') {
            foreach ($renderer in 'dx12','vulkan') {$jobs+=@{model=$model;renderer=$renderer}}
        }
        $jobs+=@{model='FrayxelAI';renderer='dx12'}
        foreach ($job in $jobs) {
            $current=$job
            Invoke-Verification "$($current.model)-$($current.renderer)" {
                param($folder)
                $invoke=@{ReferenceEngine=$ReferenceEngine;Candidate=$candidate;Report=(Join-Path $folder 'performance.json')
                    ModelOnly=$true;Renderer=$current.renderer;Pairs=$Pairs;PerformanceStandard=1}
                if ($current.model -eq 'fsfg-base') {$invoke.FsfgHeight=240} else {$invoke.Model=$current.model}
                & "$PSScriptRoot/Performance.ps1" @invoke
                $rows=@(Get-Content -LiteralPath $invoke.Report -Raw | ConvertFrom-Json)
                if (@($rows | Where-Object {$_.variant -in 'base','plus'}).Count -ne 2) {
                    throw 'Missing ordinary/Plus performance rows'
                }
                if (@($rows | Where-Object {$_.performancePass -eq $false}).Count) {
                    throw 'At least one model performance gate failed; inspect the paired report'
                }
                if ($current.renderer -ne 'vulkan' -and !$current.model.StartsWith('rife-')) {
                    if (@($rows | Where-Object {$_.variant -in 'base','plus' -and $null -eq $_.performancePass}).Count) {
                        throw 'Missing valid paired GPU target result'
                    }
                }
            }
        }
    }
}
if ($failures) {throw "$failures verification scopes failed; raw reports were retained"}
