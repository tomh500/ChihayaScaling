#requires -Version 7.4
param(
    [Parameter(Mandatory)][string]$ReferenceEngine,
    [Parameter(Mandatory)][string]$Report,
    [string]$Candidate="",
    [switch]$PlusOptimizations,
    [switch]$ComparePlus,
    [switch]$IncludeVulkan,
    [switch]$Quick,
    [ValidateSet(0,192,240,288)][int]$FsfgHeight=0,
    [ValidateRange(2,4)][int]$Multiplier=2,
    [string]$BasedCandidate="",
    [ValidateRange(1,12)][int]$Pairs=5,
    [ValidateSet(0,1)][int]$PerformanceStandard=0,
    [guid]$RoundId=[guid]::NewGuid(),
    [ValidateSet('flyhighfg','flyhighfg2','flyhighfg2s','FrayxelStandard','FrayxelPerformance','FrayxelAI',
        'fsfg-base','fsfg-lite','fsfg-pro','rife-v4.22-lite','rife-v4.26')]
    [string]$Model='flyhighfg2s',
    [switch]$ModelOnly,
    [switch]$LiteCo8Ordinary,
    [switch]$LiteSpatialOrdinary,
    [switch]$BaseX8Ordinary,
    [switch]$LiteEnhancedOrdinary,
    [switch]$LiteDx12Ordinary,
    [switch]$BaseDirectLdsOrdinary,
    [switch]$BaseDirectLds2dOrdinary,
    [switch]$BaseDirectLdsRowsOrdinary,
    [switch]$ProDirectLds2dOrdinary,
    [switch]$FrayStandardRingOrdinary,
    [switch]$FrayStandardAnchorOrdinary,
    [switch]$FrayPerformanceAnchorOrdinary,
    [ValidateSet('dx12','dx11-enhanced','dx11','vulkan')][string]$Renderer='dx12'
)
$ErrorActionPreference="Stop"
$Report = [IO.Path]::GetFullPath($Report)
if (Test-Path -LiteralPath $Report) {
    throw "Preserve the existing report; select a new path: $Report"
}
$reportDirectory = Split-Path -Parent $Report
New-Item -ItemType Directory -Force -Path $reportDirectory | Out-Null
. "$PSScriptRoot/Acceptance.ps1"
if ($PerformanceStandard -eq 1 -and $PlusOptimizations) {
    throw 'PerformanceStandard 1 requires the ordinary run; use -ComparePlus'
}
if ($FsfgHeight -and $PSBoundParameters.ContainsKey('Model')) {
    throw 'Select either -Model or -FsfgHeight'
}
if ($PSBoundParameters.ContainsKey('Renderer') -and !$ModelOnly) {
    throw '-Renderer requires -ModelOnly'
}
$Renderer=$Renderer.ToLowerInvariant()
# FluxScale 没有 DX11 后端，两种 DX11 模式沿用 DX12 参照。
$referenceBackend='dx12'
if ($Renderer -eq 'vulkan') {
    $referenceBackend='vulkan'
}
$rendererApis=@{
    'dx12'=@('D3D12','D3D12')
    'dx11-enhanced'=@('D3D11','D3D12')
    'dx11'=@('D3D11','D3D11')
    'vulkan'=@('Vulkan','Vulkan')
}
if ($ModelOnly) {
    if ($BasedCandidate -or $IncludeVulkan -or $PlusOptimizations) {
        throw 'ModelOnly measures one renderer against the reference, base and Plus together'
    }
    $ComparePlus=$true
}
if ($LiteCo8Ordinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx11' -or $Model -ne 'fsfg-lite' -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or
        $env:CHIHAYA_LITE_DX11_CO8 -ne '1') {
        throw 'LiteCo8Ordinary requires Quick, ModelOnly, fsfg-lite, dx11 and CHIHAYA_LITE_DX11_CO8=1'
    }
    # 该候选只改普通模式。Plus 已有合格结果，不进入本轮队列。
    $ComparePlus=$false
}
if ($LiteSpatialOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx11' -or $Model -ne 'fsfg-lite' -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or $LiteCo8Ordinary -or
        $env:CHIHAYA_LITE_DX11_SPATIAL -ne '1' -or $env:CHIHAYA_LITE_DX11_CO8 -eq '1') {
        throw 'LiteSpatialOrdinary requires Quick, ModelOnly, fsfg-lite, dx11, SPATIAL=1 and CO8 disabled'
    }
    $ComparePlus=$false
}
if ($BaseX8Ordinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx11' -or $FsfgHeight -ne 240 -or
        $PSBoundParameters.ContainsKey('Model') -or $PlusOptimizations -or $BasedCandidate -or
        !$Quick -or $LiteCo8Ordinary -or $LiteSpatialOrdinary -or
        $env:CHIHAYA_BASE_DX11_X8_NORMAL -ne '1') {
        throw 'BaseX8Ordinary requires Quick, ModelOnly, FsfgHeight 240, dx11 and BASE_DX11_X8_NORMAL=1'
    }
    $Model='fsfg-base'
    $ComparePlus=$false
}
if ($LiteEnhancedOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx11-enhanced' -or $Model -ne 'fsfg-lite' -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or $LiteCo8Ordinary -or
        $LiteSpatialOrdinary -or $BaseX8Ordinary -or
        $env:CHIHAYA_LITE_ENHANCED_SPATIAL -ne '1') {
        throw 'LiteEnhancedOrdinary requires only fsfg-lite ordinary DX11 Enhanced, Quick, and ENHANCED_SPATIAL=1'
    }
    $ComparePlus=$false
}
if ($LiteDx12Ordinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx12' -or $Model -ne 'fsfg-lite' -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or $LiteCo8Ordinary -or
        $LiteSpatialOrdinary -or $BaseX8Ordinary -or $LiteEnhancedOrdinary -or
        $env:CHIHAYA_LITE_DX12_SPATIAL -ne '1') {
        throw 'LiteDx12Ordinary requires only fsfg-lite ordinary DX12, Quick, and DX12_SPATIAL=1'
    }
    $ComparePlus=$false
}
if ($BaseDirectLdsOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx11' -or $FsfgHeight -ne 240 -or
        $PSBoundParameters.ContainsKey('Model') -or $PlusOptimizations -or $BasedCandidate -or
        !$Quick -or $LiteCo8Ordinary -or $LiteSpatialOrdinary -or $BaseX8Ordinary -or
        $LiteEnhancedOrdinary -or $LiteDx12Ordinary -or
        $env:CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL -ne '1' -or
        $env:CHIHAYA_BASE_DX11_X8_NORMAL -eq '1') {
        throw 'BaseDirectLdsOrdinary requires only ordinary Base DX11, FsfgHeight 240, DIRECT_LDS_NORMAL=1 and X8 disabled'
    }
    $Model='fsfg-base'
    $ComparePlus=$false
}
if ($BaseDirectLds2dOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx11' -or $FsfgHeight -ne 240 -or
        $PSBoundParameters.ContainsKey('Model') -or $PlusOptimizations -or $BasedCandidate -or
        !$Quick -or $LiteCo8Ordinary -or $LiteSpatialOrdinary -or $BaseX8Ordinary -or
        $LiteEnhancedOrdinary -or $LiteDx12Ordinary -or $BaseDirectLdsOrdinary -or
        $env:CHIHAYA_BASE_DX11_DIRECT_LDS_2D_NORMAL -ne '1' -or
        $env:CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL -eq '1' -or
        $env:CHIHAYA_BASE_DX11_X8_NORMAL -eq '1') {
        throw 'BaseDirectLds2dOrdinary requires only ordinary Base DX11, FsfgHeight 240, DIRECT_LDS_2D_NORMAL=1 with 1D/X8 disabled'
    }
    $Model='fsfg-base'
    $ComparePlus=$false
}
if ($BaseDirectLdsRowsOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx11' -or $FsfgHeight -ne 240 -or
        $PSBoundParameters.ContainsKey('Model') -or $PlusOptimizations -or $BasedCandidate -or
        !$Quick -or $LiteCo8Ordinary -or $LiteSpatialOrdinary -or $BaseX8Ordinary -or
        $LiteEnhancedOrdinary -or $LiteDx12Ordinary -or $BaseDirectLdsOrdinary -or $BaseDirectLds2dOrdinary -or
        $env:CHIHAYA_BASE_DX11_DIRECT_LDS_ROWS_NORMAL -ne '1' -or
        $env:CHIHAYA_BASE_DX11_DIRECT_LDS_2D_NORMAL -eq '1' -or
        $env:CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL -eq '1' -or
        $env:CHIHAYA_BASE_DX11_X8_NORMAL -eq '1') {
        throw 'BaseDirectLdsRowsOrdinary requires only ordinary Base DX11, FsfgHeight 240, ROWS_NORMAL=1 with older candidates disabled'
    }
    $Model='fsfg-base'
    $ComparePlus=$false
}
if ($ProDirectLds2dOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx12' -or $Model -ne 'fsfg-pro' -or $FsfgHeight -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or $LiteCo8Ordinary -or $LiteSpatialOrdinary -or
        $BaseX8Ordinary -or $LiteEnhancedOrdinary -or $LiteDx12Ordinary -or
        $BaseDirectLdsOrdinary -or $BaseDirectLds2dOrdinary -or $BaseDirectLdsRowsOrdinary -or
        $FrayStandardRingOrdinary -or $FrayStandardAnchorOrdinary -or $FrayPerformanceAnchorOrdinary -or
        $env:CHIHAYA_PRO_DX12_DIRECT_LDS_2D_NORMAL -ne '1' -or
        $env:CHIHAYA_PRO_720P_TILE -eq '1' -or $env:CHIHAYA_PRO_720P_PLUS -eq '1' -or
        $env:CHIHAYA_PRO_720P_FLOW -eq '1') {
        throw 'ProDirectLds2dOrdinary requires only ordinary Pro DX12 Quick and the new LDS_2D flag with old experiments disabled'
    }
    $ComparePlus=$false
}
if ($FrayStandardRingOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx12' -or $Model -ne 'FrayxelStandard' -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or
        $env:CHIHAYA_FRAY_STANDARD_RING3 -ne '1' -or
        (Test-Path Env:CHIHAYA_FRAY_STANDARD) -or (Test-Path Env:CHIHAYA_FRAY_STANDARD_V2)) {
        throw 'FrayStandardRingOrdinary requires Quick, ModelOnly, FrayxelStandard, dx12, RING3=1 and no old Standard experiments'
    }
    $ComparePlus=$false
}
if ($FrayStandardAnchorOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx12' -or $Model -ne 'FrayxelStandard' -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or $FrayStandardRingOrdinary -or
        $env:CHIHAYA_FRAY_STANDARD_ANCHOR -ne '1' -or
        ($env:CHIHAYA_FRAY_STANDARD_RING3 -and $env:CHIHAYA_FRAY_STANDARD_RING3 -ne '0') -or
        (Test-Path Env:CHIHAYA_FRAY_STANDARD) -or (Test-Path Env:CHIHAYA_FRAY_STANDARD_V2)) {
        throw 'FrayStandardAnchorOrdinary requires only Standard ordinary DX12 Quick, ANCHOR=1, RING3=0 and no old experiments'
    }
    $ComparePlus=$false
}
if ($FrayPerformanceAnchorOrdinary) {
    if (!$ModelOnly -or $Renderer -ne 'dx12' -or $Model -ne 'FrayxelPerformance' -or
        $PlusOptimizations -or $BasedCandidate -or !$Quick -or
        $FrayStandardRingOrdinary -or $FrayStandardAnchorOrdinary -or
        $env:CHIHAYA_FRAY_PERFORMANCE_ANCHOR -ne '1' -or
        (Test-Path Env:CHIHAYA_FRAY_PERFORMANCE)) {
        throw 'FrayPerformanceAnchorOrdinary requires only Performance ordinary DX12 Quick, PERFORMANCE_ANCHOR=1 and no old Performance experiment'
    }
    $ComparePlus=$false
}
$Model=$Model.ToLowerInvariant()
$frayxel=$Model.StartsWith('frayxel')
$rife=$Model.StartsWith('rife-')
$fixedFsfg=$Model -in 'fsfg-lite','fsfg-pro'
if ($Renderer -eq 'vulkan' -and ($rife -or $Model -eq 'frayxelai')) {
    throw "Unsupported Vulkan model: $Model"
}
if (($rife -or $fixedFsfg) -and !$ModelOnly) {
    throw "$Model requires -ModelOnly"
}
if ($fixedFsfg) {
    $FsfgHeight=240
}
if ($frayxel -and !$ModelOnly) {
    throw 'Frayxel requires -ModelOnly'
}
$modelDir="models/$Model"
if ($Model -eq 'flyhighfg') {
    $modelDir='models'
}
if ($PlusOptimizations -and $ComparePlus) {throw 'Select either a Plus-only run or a paired comparison'}
if (!$Candidate) { $Candidate=& "$PSScriptRoot/Product.ps1" }
if (!$FsfgHeight -and $Multiplier -ne 2) {throw 'Select an FSFG height for 3x or 4x'}
Add-Type -AssemblyName System.Windows.Forms
$spec=Get-Content "$PSScriptRoot/Parity.json" -Raw | ConvertFrom-Json
if ((Get-FileHash $ReferenceEngine).Hash -ne $spec.referenceSha256) {throw 'Reference hash mismatch'}
. "$PSScriptRoot/Reference.ps1"
Assert-FluxReference $spec
$runs=[ordered]@{}
if ($BasedCandidate) {$runs.based=$BasedCandidate}
if (!$PlusOptimizations) {$runs.base=$Candidate}
if ($ComparePlus -or $PlusOptimizations) {$runs.plus=$Candidate}
$hashes=@{}
foreach ($path in ($runs.Values | Select-Object -Unique)) {
    $hashes[$path]=(Get-FileHash $path).Hash
    if ($FsfgHeight -and !$fixedFsfg) {
        foreach ($file in 'graph.json','manifest.json','motion.bin') {
            $src=Join-Path (Split-Path $ReferenceEngine) "models/fsfg-base/$file"
            $dst=Join-Path (Split-Path $path) "models/fsfg-base/$file"
            if ($file.EndsWith('.bin')) {
                if ((Get-FileHash $src).Hash -ne (Get-FileHash $dst).Hash) {
                    throw "FSFG mismatch $file"
                }
            } else {
                $a=(Get-Content -LiteralPath $src -Raw).Replace("`r`n","`n")
                $b=(Get-Content -LiteralPath $dst -Raw).Replace("`r`n","`n")
                if ($a -cne $b) {
                    throw "FSFG mismatch $file"
                }
            }
        }
        continue
    }
    if ($fixedFsfg) {
        $files=@('graph.json','manifest.json','motion.bin')
    } elseif ($rife) {
        $files=@('manifest.json','weights.bin')
    } elseif ($frayxel) {
        if ($Model -ne 'frayxelai') {
            continue
        }
        $modelDir='models/frayxel'
        $files=@('motion.json')
    } else {
        $files=@('graph.json','flyhighfg.json','flyhighfg.bin')
    }
    foreach ($f in $files) {
        $a=Join-Path (Split-Path $ReferenceEngine) "$modelDir/$f"
        $b=Join-Path (Split-Path $path) "$modelDir/$f"
        if ($f.EndsWith(".bin")) {
            if ((Get-FileHash $a).Hash -ne (Get-FileHash $b).Hash) {throw "Model mismatch $f"}
        } elseif ((Get-Content $a -Raw).Replace("`r`n","`n") -cne (Get-Content $b -Raw).Replace("`r`n","`n")) {
            throw "Model mismatch $f"
        }
    }
}
. "$PSScriptRoot/Scenes.ps1"
function Read-Reply {
    $line=$engine.StandardOutput.ReadLineAsync()
    if (!$line.Wait(12000) -or !$line.Result) {throw 'Engine did not reply'}
    $line.Result | ConvertFrom-Json
}
function Send-Request($data) {
    $engine.StandardInput.WriteLine(($data | ConvertTo-Json -Compress))
    $reply=Read-Reply
    if (!$reply.ok) {throw ($reply.error | ConvertTo-Json -Compress)}
    $reply.result
}
function Get-MatrixPerformance($GpuRatio,[string]$Backend,$BasePercent,[bool]$Plus,[bool]$Diagnostic) {
    $required=$null
    if (!$Plus -or $null -ne $BasePercent) {
        $required=Get-ShortGpuTarget $Backend $BasePercent $Plus
    }
    $percent=$null
    $lower=$null
    $upper=$null
    $pass=$null
    if ($null -ne $GpuRatio.geometricMean) {
        $percent=100.0*$GpuRatio.geometricMean
        $lower=100.0*$GpuRatio.lower
        $upper=100.0*$GpuRatio.upper
    }
    if ($Diagnostic) {
        $required=$null
    }
    # 门槛用未舍入的普通成绩分档；置信区间另报，不把点估计达标当作等效结论。
    if ($null -ne $required -and $null -ne $percent) {
        $pass=$percent -ge $required
    }
    return [ordered]@{
        geometricMeanPercent=$percent;lowerPercent=$lower;upperPercent=$upper
        confidence=0.90;requiredPercent=$required;performancePass=$pass
        diagnosticOnly=$Diagnostic;decision='geometric mean point estimate'
    }
}
function Measure-Preview($exe,$name,$variant) {
    $engine=[Diagnostics.Process]::new()
    $engine.StartInfo.FileName=(Resolve-Path $exe).Path
    if ($name -ne 'FluxScale') {$engine.StartInfo.Arguments='--engine'}
    $engine.StartInfo.UseShellExecute=$false
    $engine.StartInfo.CreateNoWindow=$true
    $engine.StartInfo.RedirectStandardInput=$engine.StartInfo.RedirectStandardOutput=$engine.StartInfo.RedirectStandardError=$true
    $engine.StartInfo.StandardOutputEncoding=[Text.Encoding]::UTF8
    $started=$engine.Start()
    try {
        $log=$engine.StandardError.ReadToEndAsync()
        if ((Read-Reply).event -ne "ready") {throw "Handshake failed"}
        $adapterList=@()
        if ($variant -eq 'reference') {$adapterList=(Send-Request @{command='adapters'}).adapters}
        $target=(Send-Request @{command='list_windows'}).windows | Where-Object { $_.hwnd -eq "$($form.Handle)" -and $_.pid -eq $PID }
        if (!$target) {throw 'Missing test window'}
        $options=@{command="start";hwnd=$target.hwnd;pid=$PID;filter=1;ratio=1;full=$false;cursor=$false
            fg=$true;model=$Model;fast=$true;internal=1;factor=2;osd=0;blend="soft";contrail="on";smart=$false}
        if ($ModelOnly -or $PerformanceStandard -eq 1) {
            $options.backend=$referenceBackend
        }
        if ($frayxel) {
            $options.fg_engine='frayxel'
            $options.model='flyhighfg2'
            $options.fx_ai=$Model -eq 'frayxelai'
            $options.fx_dx11=$options.fx_ai
            $options.fx_performance=$Model -eq 'frayxelperformance'
            $fxApi='dx12'
            if ($options.fx_dx11) {
                $fxApi='dx11'
            }
        } elseif ($rife) {
            $options.fg_engine='rife'
            $options.internal=360
            $options.contrail='off'
            # 上游按 32 / 64 像素分别对齐，720p 输入均缩到宽 640。
            $alignedHeight=352
            if ($Model -eq 'rife-v4.26') {
                $alignedHeight=384
            }
        } elseif ($FsfgHeight) {
            if (!$fixedFsfg) {
                $options.model='fsfg-base'
            }
            $options.fg_engine='fluxscale'
            $options.internal=$FsfgHeight
            $options.factor=$Multiplier
            $options.anchor='contours'
            $options.static_hud=$true
            $options.linear=$true
        }
        if ($name -ne 'FluxScale') {
            $options.renderer=$name
            $options.gpu_fallback=$false
            if ($variant -ne 'based') {$options.plus_optimizations=($variant -eq 'plus')}
        }
        $timer=[Diagnostics.Stopwatch]::StartNew()
        $null=Send-Request $options
        $samples=@()
        $ready=$first=$prev=$null
        $gpuLuid=$null
        $next=0
        for ($i=0;$timer.Elapsed.TotalSeconds -lt 270;$i++) {
            $form.BackgroundImage=$pictures[$i%2]
            [Windows.Forms.Application]::DoEvents()
            if ($i%6 -eq 0) {
                $s=Send-Request @{command="status"}
                if ($i % 450 -eq 0) {
                    Write-Host "$variant $name $($s.state) frames=$($s.frames) generated=$($s.generated)"
                }
                if ($s.state -eq 'error') {throw ($s | ConvertTo-Json -Compress)}
                if ($s.state -eq 'running' -and $s.generated -gt 0) {
                    if ($null -eq $ready) {
                        $ready=$timer.Elapsed.TotalSeconds
                        Write-Host "$variant $name first reported generation at $ready s, $($s.gpu), $($s.width)x$($s.height)"
                    }
                    if (($timer.Elapsed.TotalSeconds-$ready) -ge 3 -and $s.frames -ne $prev) {
                        $wrongModel=$s.generation.model -ne $options.model
                        if ($frayxel) {
                            $g=$s.generation
                            $wrongModel=$g.engine -ne 'frayxel' -or $g.api -ne $fxApi -or
                                $g.model -ne "Frayxel $($Model.Substring(7))" -or $g.factor -ne $Multiplier -or
                                $g.width -ne 1280 -or $g.height -ne 720 -or $g.wide -or $g.pixel
                        } elseif ($rife) {
                            $g=$s.generation
                            $displayName=$Model.Replace('rife-', 'RIFE ')
                            $wrongModel=$g.model -notin $Model,$displayName -or $g.width -ne 640 -or $g.height -ne $alignedHeight -or
                                (($variant -eq 'reference' -or $null -ne $g.engine) -and $g.engine -ne 'rife')
                        } elseif ($FsfgHeight) {
                            $expectedWidth=[int](8*[math]::Round(1280*$FsfgHeight/720/8))
                            $wrongModel=$wrongModel -or $s.generation.height -ne $FsfgHeight -or
                                $s.generation.width -ne $expectedWidth -or
                                $s.generation.anchor -ne 'contours' -or !$s.generation.linear -or $s.generation.k -ne 1
                        } else {
                            $wrongModel=$wrongModel -or $s.generation.width -ne 1280 -or $s.generation.height -ne 720 -or $s.generation.blend -ne 'soft'
                        }
                        $wrongDispatch=$false
                        if ($variant -in 'base','plus') {
                            $wrongDispatch=$s.plus_optimizations -ne ($variant -eq 'plus')
                            if (!$FsfgHeight -and !$rife) {
                                $nodes=$s.generation.plus_nodes
                                $wrongDispatch=$wrongDispatch -or $null -eq $nodes -or $nodes -lt 0 -or
                                    (($variant -eq 'base' -or $frayxel) -and $nodes -ne 0) -or
                                    (!$ModelOnly -and $variant -eq 'plus' -and $nodes -eq 0)
                            }
                        }
                        if ($ModelOnly) {
                            $wrongDispatch=$wrongDispatch -or $s.gpu_fallback
                            if ($variant -eq 'reference') {
                                $wrongDispatch=$wrongDispatch -or $s.backend -ne $referenceBackend
                            } else {
                                $apis=$rendererApis[$Renderer]
                                $wrongDispatch=$wrongDispatch -or $s.requested_renderer -ne $Renderer -or
                                    $s.compute_api -ne $apis[0] -or $s.present_api -ne $apis[1]
                            }
                        }
                        if ($LiteCo8Ordinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.lite_co8_nodes -le 0 -or
                                $null -eq $s.generation.lite_co8_nodes -or $s.plus_optimizations
                        }
                        if ($BaseX8Ordinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.base_x8_nodes -ne 26 -or
                                $s.plus_optimizations -or $s.generation.model -ne 'fsfg-base'
                        }
                        if ($BaseDirectLdsOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.base_direct_lds_nodes -ne 26 -or
                                $s.generation.base_x8_nodes -ne 0 -or
                                $s.plus_optimizations -or $s.generation.model -ne 'fsfg-base'
                        }
                        if ($BaseDirectLds2dOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.base_direct_lds_2d_nodes -ne 26 -or
                                $s.generation.base_direct_lds_nodes -ne 0 -or $s.generation.base_x8_nodes -ne 0 -or
                                $s.plus_optimizations -or $s.generation.model -ne 'fsfg-base'
                        }
                        if ($BaseDirectLdsRowsOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.base_direct_lds_rows_nodes -ne 26 -or
                                $s.generation.base_direct_lds_2d_nodes -ne 0 -or
                                $s.generation.base_direct_lds_nodes -ne 0 -or $s.generation.base_x8_nodes -ne 0 -or
                                $s.plus_optimizations -or $s.generation.model -ne 'fsfg-base'
                        }
                        if ($LiteEnhancedOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.lite_enhanced_nodes -ne 17 -or
                                $s.plus_optimizations -or $s.generation.model -ne 'fsfg-lite'
                        }
                        if ($LiteDx12Ordinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.lite_dx12_nodes -ne 17 -or
                                $s.plus_optimizations -or $s.generation.model -ne 'fsfg-lite'
                        }
                        if ($LiteSpatialOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.lite_spatial_nodes -ne 17 -or
                                $s.generation.lite_co8_nodes -ne 0 -or $s.plus_optimizations
                        }
                        if ($ProDirectLds2dOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.pro_direct_lds_2d_nodes -ne 30 -or
                                $s.generation.r3_tile_nodes -ne 0 -or $s.generation.r3_head5 -or
                                $s.plus_optimizations -or $s.generation.model -ne 'fsfg-pro'
                        }
                        if ($FrayStandardRingOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.input_path -ne 'standard-v2-three-slot-converted' -or
                                $s.generation.api -ne 'dx12' -or $s.generation.width -ne 1280 -or
                                $s.generation.height -ne 720 -or $s.generation.factor -ne 2 -or
                                $s.plus_optimizations
                        }
                        if ($FrayStandardAnchorOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.input_path -ne 'standard-fine-anchor-converted-sync' -or
                                $s.generation.api -ne 'dx12' -or $s.generation.width -ne 1280 -or
                                $s.generation.height -ne 720 -or $s.generation.factor -ne 2 -or
                                $s.plus_optimizations
                        }
                        if ($FrayPerformanceAnchorOrdinary -and $variant -eq 'base') {
                            $wrongDispatch=$wrongDispatch -or $s.generation.input_path -ne 'performance-sparse-anchor-converted-sync' -or
                                $s.generation.api -ne 'dx12' -or $s.generation.width -ne 1280 -or
                                $s.generation.height -ne 720 -or $s.generation.factor -ne 2 -or
                                $s.plus_optimizations
                        }
                        if ($ModelOnly -and $Model -eq 'fsfg-pro' -and $name -in 'dx11','dx11-enhanced','dx12' -and
                            $variant -in 'base','plus') {
                            $proTileEnabled=$false
                            if ($variant -eq 'base') {
                                $proTileEnabled=$env:CHIHAYA_PRO_720P_TILE -eq '1'
                            } else {
                                $proTileEnabled=$env:CHIHAYA_PRO_720P_PLUS -eq '1'
                            }
                            if ($proTileEnabled) {
                                $wrongDispatch=$wrongDispatch -or $s.generation.r3_tile_mode -ne 3 -or
                                    $s.generation.r3_tile_nodes -ne 29 -or
                                    ($variant -eq 'plus' -and $s.generation.plus_nodes -le 0)
                            } else {
                                $wrongDispatch=$wrongDispatch -or $s.generation.r3_tile_nodes -ne 0 -or
                                    $s.generation.r3_tile_mode -ne 0 -or
                                    ($variant -eq 'plus' -and $s.generation.plus_nodes -ne 0)
                            }
                            if ($variant -eq 'plus' -and $proTileEnabled) {
                                $flowEnabled=$env:CHIHAYA_PRO_720P_FLOW -eq '1'
                                $wrongDispatch=$wrongDispatch -or
                                    ($flowEnabled -and $s.generation.r3_pyramid_fusions -le 0) -or
                                    (!$flowEnabled -and $s.generation.r3_pyramid_fusions -ne 0)
                            }
                        }
                        if ($ModelOnly -and $Model -eq 'frayxelstandard' -and $variant -eq 'plus' -and
                            $env:CHIHAYA_FRAY_STANDARD_V2 -eq '5') {
                            $wrongDispatch=$wrongDispatch -or
                                $s.generation.input_path -ne 'standard-half-direct-deferred'
                        }
                        if ($s.width -ne 1280 -or $s.height -ne 720 -or $wrongModel -or $wrongDispatch -or
                            $s.capture_api -ne 'WGC' -or
                            $s.gpu_pair_ms -le 0 -or $s.gpu_mid_ms -le 0 -or $s.recovered -or
                            ($name -ne 'FluxScale' -and $s.renderer -ne $name)) {
                            throw ($s | ConvertTo-Json -Compress)
                        }
                        $prev=$s.frames
                        $sampleLuid=Get-PerformanceAdapter $s $adapterList ($variant -eq 'reference')
                        if ($gpuLuid -and $gpuLuid -ne $sampleLuid) {throw 'Adapter changed during measurement'}
                        $gpuLuid=$sampleLuid
                        if (!$first) {$first=$s; $begin=$timer.Elapsed.TotalSeconds}
                        $samples+=($s | Select-Object frames,generated,cuts,gpu_pair_ms,gpu_mid_ms,gpu_extra_ms,output_fps,fps,skipped,capture_ms,capture_p95_ms,capture_valid,capture_invalid,capture_min_negative_ms,fetch_ms,fetch_p95_ms,invalid_capture_samples,invalid_delay_samples,work_ms,max_work_ms,copy_ms,queue_ms,overload,delay_ms,surface_ms,surface_p95_ms,low_fps)
                        if (($Quick -and $samples.Count -ge 5) -or $timer.Elapsed.TotalSeconds-$begin -ge 15) {break}
                    }
                }
            }
            $next+=1000.0/30
            $sleep=$next-$timer.Elapsed.TotalMilliseconds
            if ($sleep -gt 0) {Start-Sleep -Milliseconds ([int]$sleep)} else {$next=$timer.Elapsed.TotalMilliseconds}
        }
        if ($samples.Count -lt $(if ($Quick) {5} else {15}) -or $timer.Elapsed.TotalSeconds -ge 270) {throw "Incomplete $name measurement"}
        $null=Send-Request @{command="stop"}
        $null=Send-Request @{command="shutdown"}
        $deviceLog=$null
        if ($variant -eq 'reference' -and $log.Wait(6000)) {
            $deviceLog=$log.Result -split "\r?\n" | Where-Object {$_ -match 'f16=.*coop='} | Select-Object -Last 1
        }
        $total=@($samples | ForEach-Object {
            if ($Multiplier -gt 2 -and ($null -eq $_.gpu_extra_ms -or $_.gpu_extra_ms -lt 0)) {
                throw 'Missing cost of additional intermediate frames'
            }
            $_.gpu_pair_ms+$_.gpu_mid_ms+($Multiplier-2)*[double]$_.gpu_extra_ms
        } | Sort-Object)
        $median=($total[[math]::Floor(($total.Count-1)/2)]+$total[[math]::Floor($total.Count/2)])/2
        $frames=$s.frames-$first.frames
        $generated=$s.generated-$first.generated
        if ($frames -le 0 -or $generated -le 0) {throw "No useful frames from $variant $name"}
        if ($ModelOnly -and ($samples | Measure-Object output_fps -Average).Average -le 0) {
            throw "Missing output FPS from $variant $name"
        }
        if ($ModelOnly -and !$FsfgHeight -and !$frayxel -and !$rife -and $variant -eq 'plus' -and $s.generation.plus_nodes -eq 0) {
            Write-Warning "$Model Plus used the shared graph (plus_nodes=0)"
        }
        [pscustomobject]@{name=$name;sha256=(Get-FileHash $exe).Hash;gpu=$s.gpu;gpuLuid=$gpuLuid;generation=$s.generation;ready=$ready
            variant=$variant;round=$RoundId.ToString();plusOptimizations=$s.plus_optimizations
            quick=[bool]$Quick;motionHeight=$FsfgHeight;multiplier=$Multiplier
            backend=$s.backend;computeApi=$s.compute_api;presentApi=$s.present_api;captureApi=$s.capture_api
            coop=$s.coop;autotune=$s.autotune;tunedUnit=$s.tuned_unit;deviceLog=$deviceLog
            frames=$frames;generated=$generated;generatedPerInput=$generated/$frames;cuts=$s.cuts-$first.cuts
            reportedDelayMs=($samples | Where-Object {$null -ne $_.delay_ms} | Measure-Object delay_ms -Average).Average
            medianGpuMs=$median;outputFps=($samples | Measure-Object output_fps -Average).Average;samples=$samples}
    } finally {
        if ($started -and !$engine.HasExited) {
            $engine.StandardInput.Close()
            if (!$engine.WaitForExit(6000)) {$engine.Kill()}
        }
        $engine.Dispose()
    }
}
if (!('BenchmarkDpi' -as [type])) {
    Add-Type 'public static class BenchmarkDpi {
        [System.Runtime.InteropServices.DllImport("user32")]
        public static extern System.IntPtr SetThreadDpiAwarenessContext(System.IntPtr value);
    }'
}
$oldDpi=[BenchmarkDpi]::SetThreadDpiAwarenessContext(-4)
$form=[Windows.Forms.Form]::new()
$form.Text="ChihayaScaling 720p test"
$form.StartPosition="CenterScreen"
$form.FormBorderStyle="None"
$form.ClientSize=[Drawing.Size]::new(1280,720)
$form.BackgroundImageLayout="None"
$form.GetType().GetProperty("DoubleBuffered",[Reflection.BindingFlags]"Instance,NonPublic").SetValue($form,$true)
$pictures=foreach ($i in 0,1) {
    $bmp=New-Scene $i
    try {[Drawing.Bitmap]::new($bmp,1280,720)} finally {$bmp.Dispose()}
}
$rows=@()
try {
    $form.BackgroundImage=$pictures[0]
    $form.Show()
    [Windows.Forms.Application]::DoEvents()
    $baseline=Measure-Preview $ReferenceEngine 'FluxScale' 'reference'
    if ($baseline.sha256 -ne $spec.referenceSha256) {throw 'Reference changed during measurement'}
    $rows=@($baseline)
    $backends=@('dx12','dx11-enhanced','dx11')
    if ($IncludeVulkan) {$backends+='vulkan'}
    if ($Quick -or $FsfgHeight -or $ModelOnly) {$backends=@($Renderer)}
    foreach ($name in $backends) {
        foreach ($variant in $runs.Keys) {
            $path=$runs[$variant]
            $row=Measure-Preview $path $name $variant
            if ($name -eq 'vulkan' -and ($row.presentApi -ne 'Vulkan' -or $row.computeApi -ne 'Vulkan')) {throw 'Expected native Vulkan'}
            if ($baseline.gpuLuid -ne $row.gpuLuid -or $hashes[$path] -ne $row.sha256) {
                throw "Adapter or executable changed: $($baseline.gpu) [$($baseline.gpuLuid)] vs $($row.gpu) [$($row.gpuLuid)]"
            }
            $rows+=$row
        }
    }
    foreach ($row in $rows) {
        $row | Add-Member -NotePropertyName upstream -NotePropertyValue $spec.upstream
        $row | Add-Member -NotePropertyName referenceVersion -NotePropertyValue $spec.referenceVersion
        if ($rife) {
            # 上游 RIFE 用 Instant 计量提交路径，不能据此判定 GPU 性能达标。
            $row | Add-Member -NotePropertyName timingNote -NotePropertyValue 'Reference RIFE uses host elapsed time including submission. Ratio is diagnostic only.'
        }
        $row | Add-Member -NotePropertyName percent -NotePropertyValue (100*$baseline.medianGpuMs/$row.medianGpuMs)
    }
    if ($PerformanceStandard -eq 1) {
        foreach ($name in $backends) {
            $referenceBackend='dx12'
            if ($name -eq 'vulkan') {
                $referenceBackend='vulkan'
            }
            $group=@($rows | Where-Object {$_.name -eq $name -and $_.variant -in $runs.Keys})
            foreach ($row in $group) {
                $row | Add-Member -NotePropertyName pairedRuns -NotePropertyValue @()
                $row | Add-Member -NotePropertyName pairFailures -NotePropertyValue @()
            }
            for ($i=1;$i -le $Pairs;$i++) {
                $reference=$null
                $trials=[ordered]@{}
                $order=@('reference')+@($runs.Keys)
                if ($i%2 -eq 0) {
                    [array]::Reverse($order)
                }
                try {
                    foreach ($variant in $order) {
                        if ($variant -eq 'reference') {
                            $reference=Measure-Preview $ReferenceEngine 'FluxScale' 'reference'
                            if ($reference.sha256 -ne $spec.referenceSha256 -or $reference.gpuLuid -ne $baseline.gpuLuid) {
                                throw 'Reference adapter or executable changed between pairs'
                            }
                        } else {
                            $path=$runs[$variant]
                            $trial=Measure-Preview $path $name $variant
                            $trials[$variant]=$trial
                            if ($trial.sha256 -ne $hashes[$path] -or $trial.gpuLuid -ne $baseline.gpuLuid) {
                                throw 'Candidate adapter or executable changed between pairs'
                            }
                            if ($name -eq 'vulkan' -and ($trial.presentApi -ne 'Vulkan' -or $trial.computeApi -ne 'Vulkan')) {
                                throw 'Expected native Vulkan'
                            }
                        }
                    }
                    foreach ($row in $group) {
                        $trial=$trials[$row.variant]
                        $fpsRatio=$null
                        if ($reference.outputFps -gt 0) {
                            $fpsRatio=$trial.outputFps/$reference.outputFps
                        }
                        $row.pairedRuns+= [pscustomobject]@{
                            index=$i;referenceFirst=[bool]($i%2);order=$order
                            reference=$reference;candidate=$trial
                            gpuRatio=$reference.medianGpuMs/$trial.medianGpuMs;fpsRatio=$fpsRatio
                        }
                    }
                    $rows | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $Report
                } catch {
                    foreach ($row in $group) {
                        $row.pairFailures+= [pscustomobject]@{
                            index=$i;order=$order;reference=$reference;completedCandidates=$trials
                            error=$_.ToString();stack=$_.ScriptStackTrace
                        }
                    }
                    throw
                }
            }
            foreach ($row in $group) {
                $gpuRatio=Measure-PairedRatio @($row.pairedRuns | ForEach-Object {$_.gpuRatio})
                $fpsRatio=Measure-PairedRatio @($row.pairedRuns | ForEach-Object {$_.fpsRatio})
                $row | Add-Member -NotePropertyName equivalence -NotePropertyValue @{
                    medianGpuMs=$gpuRatio;outputFps=$fpsRatio
                }
                $row | Add-Member -NotePropertyName pairedPercent -NotePropertyValue $null
                if ($null -ne $gpuRatio.geometricMean) {
                    $row.pairedPercent=100.0*$gpuRatio.geometricMean
                }
            }
            $ordinary=$group | Where-Object variant -eq 'base'
            foreach ($row in $group) {
                $result=Get-MatrixPerformance $row.equivalence.medianGpuMs $name $ordinary.pairedPercent ($row.variant -eq 'plus') $rife
                $row | Add-Member -NotePropertyName performanceConfidence -NotePropertyValue $result
                $row | Add-Member -NotePropertyName requiredPercent -NotePropertyValue $result.requiredPercent
                $row | Add-Member -NotePropertyName performancePass -NotePropertyValue $result.performancePass
                $row | Add-Member -NotePropertyName performanceStandard -NotePropertyValue $PerformanceStandard
            }
        }
        $baseline | Add-Member -NotePropertyName requiredPercent -NotePropertyValue $null
        $baseline | Add-Member -NotePropertyName performancePass -NotePropertyValue $null
    }
    # 保留原有单轮 percent 给 Plus 规则。普通版另起独立进程交替先后次序，避免复用同一个参照。
    $base=$rows | Where-Object variant -eq 'base'
    foreach ($row in $rows) {
        if ($PerformanceStandard -ne 0) {
            continue
        }
        $required=$null
        $ok=$null
        if (!$ModelOnly -and !$Quick -and !$FsfgHeight -and $row.variant -in 'based','base' -and $row.name -ne 'vulkan') {
            $path=$runs[$row.variant]
            $paired=for ($i=1;$i -le $Pairs;$i++) {
                if ($i%2) {
                    $reference=Measure-Preview $ReferenceEngine 'FluxScale' 'reference'
                    $trial=Measure-Preview $path $row.name $row.variant
                } else {
                    $trial=Measure-Preview $path $row.name $row.variant
                    $reference=Measure-Preview $ReferenceEngine 'FluxScale' 'reference'
                }
                if ($reference.sha256 -ne $spec.referenceSha256 -or $trial.sha256 -ne $hashes[$path] -or
                    $reference.gpuLuid -ne $baseline.gpuLuid -or $trial.gpuLuid -ne $baseline.gpuLuid) {
                    throw 'Adapter or executable changed between pairs'
                }
                [pscustomobject]@{
                    index=$i;referenceFirst=[bool]($i%2);reference=$reference;candidate=$trial
                    gpuRatio=$reference.medianGpuMs/$trial.medianGpuMs
                    fpsRatio=if ($reference.outputFps -gt 0) {$trial.outputFps/$reference.outputFps}
                }
            }
            $gpuRatio=Measure-PairedRatio @($paired | ForEach-Object {$_.gpuRatio})
            $fpsRatio=Measure-PairedRatio @($paired | ForEach-Object {$_.fpsRatio})
            $row | Add-Member -NotePropertyName pairedRuns -NotePropertyValue @($paired)
            $row | Add-Member -NotePropertyName equivalence -NotePropertyValue @{
                medianGpuMs=$gpuRatio;outputFps=$fpsRatio
            }
            $ok=$gpuRatio.equivalent -and $fpsRatio.equivalent
            Write-Host "$($row.variant) $($row.name) GPU $($gpuRatio.verdict), FPS $($fpsRatio.verdict)"
        }
        if (!$ModelOnly -and $row.variant -eq 'plus' -and !$Quick -and !$FsfgHeight) {
            if ($row.name -eq 'dx11') {$required=101}
            if ($ComparePlus -and $row.name -eq 'dx11-enhanced') {
                $required=[Math]::Max(108.0,1.01*($base | Where-Object name -eq 'dx11-enhanced').percent)
            }
            if ($ComparePlus -and $row.name -eq 'dx12') {
                $required=1.12*($base | Where-Object name -ne 'vulkan' | Measure-Object percent -Maximum).Maximum
            }
        }
        if ($Quick -and $ModelOnly -and !$rife -and !$frayxel -and $row.variant -in 'base','plus') {
            $required=Get-ShortGpuTarget $row.name $base.percent ($row.variant -eq 'plus')
        }
        $row | Add-Member -NotePropertyName requiredPercent -NotePropertyValue $required
        if ($null -ne $required) {$ok=$row.percent -ge $required}
        $row | Add-Member -NotePropertyName performancePass -NotePropertyValue $ok
    }
    Assert-FluxReference $spec
    $rows | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $Report
    if ($PerformanceStandard -eq 1) {
        $rows | Select-Object variant,name,pairedPercent,
            @{name='lower90';expression={$_.performanceConfidence.lowerPercent}},
            @{name='upper90';expression={$_.performanceConfidence.upperPercent}},
            requiredPercent,performancePass | Format-Table
    } else {
        $rows | Select-Object variant,name,frames,generated,outputFps,medianGpuMs,percent,requiredPercent,performancePass | Format-Table
    }
} catch {
    if ($PerformanceStandard -eq 1) {
        $rows+= [pscustomobject]@{
            variant='failure';round=$RoundId.ToString();performanceStandard=$PerformanceStandard
            error=$_.ToString();stack=$_.ScriptStackTrace;performancePass=$null
        }
        $rows | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $Report
    }
    throw
} finally {
    $form.Dispose()
    if ($oldDpi) {$null=[BenchmarkDpi]::SetThreadDpiAwarenessContext($oldDpi)}
    foreach ($bmp in $pictures) {$bmp.Dispose()}
}
