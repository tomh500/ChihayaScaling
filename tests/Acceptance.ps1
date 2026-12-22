#requires -Version 7.4
function Get-PerformanceAdapter($Status,$Adapters,[bool]$Reference) {
    if (!$Reference) {
        if ($Status.gpu_id -notmatch '^luid:([0-9a-f]{16})$' -or $Matches[1] -eq '0000000000000000') {
            throw "Missing candidate adapter LUID: $($Status.gpu_id)"
        }
        return $Matches[1]
    }

    # FluxScale 的采集状态用同名适配器在 DXGI 列表中的序号生成标签。
    $name=$Status.gpu
    $index=0
    if ($name -match '^(.+) \(#([1-9][0-9]*)\)$') {
        $name=$Matches[1]
        $index=[int]$Matches[2]
    }
    $devices=@($Adapters | Where-Object name -eq $name)
    if (($index -eq 0 -and $devices.Count -ne 1) -or
        ($index -gt 0 -and ($devices.Count -lt 2 -or $index -gt $devices.Count))) {
        throw "Cannot identify reference adapter: $($Status.gpu)"
    }
    if ($index -eq 0) {$index=1}
    $luid=$devices[$index-1].luid
    if ($luid -notmatch '^[0-9a-f]{16}$' -or $luid -eq '0000000000000000') {
        throw "Missing reference adapter LUID: $($Status.gpu)"
    }
    return $luid
}

function Get-ShortGpuTarget([string]$Renderer,[double]$BasePercent,[bool]$Plus) {
    $baseTarget=@{'dx11'=95; 'dx11-enhanced'=98.5; 'dx12'=101}[$Renderer]
    if ($null -eq $baseTarget -or !$Plus) {return $baseTarget}
    if ($BasePercent -le 100) {return 101}
    if ($BasePercent -le 105) {return $BasePercent*1.10}
    return $BasePercent*1.20
}

# 采样器与被测引擎是不同进程。采样失败时先检查引擎，再由调用方关闭管道。
function Add-EngineFailure($Failures,$CaseName,$Engine,[bool]$ContactLost) {
    if ($null -eq $Failures) {return}
    if ($Engine.WaitForExit(250)) {
        $Failures.Enqueue("$CaseName engine exited with code $($Engine.ExitCode)")
    } elseif ($ContactLost) {
        $Failures.Enqueue("$CaseName engine communication failed")
    }
}

# 一个样本来自一对独立启动的进程。单进程内反复读取的状态只用于计算该进程的统计量。
function Measure-PairedRatio([object[]]$Ratios) {
    $n=$Ratios.Count
    $result=[ordered]@{
        pairs=$n;confidence=0.90;geometricMean=$null;lower=$null;upper=$null
        verdict='insufficient';equivalent=$false
    }
    if ($n -lt 5) {return $result}
    if ($n -gt 12) {throw 'Expected at most 12 independent pairs'}
    $logs=foreach ($ratio in $Ratios) {
        if ($ratio -isnot [ValueType] -or $ratio -is [bool] -or ![double]::IsFinite($ratio) -or $ratio -le 0) {
            $result.verdict='invalid'
            return $result
        }
        [Math]::Log([double]$ratio)
    }
    # Student t 的 0.95 分位数，依次对应自由度 4 到 11。
    $critical=2.13184678632665,2.01504837333302,1.94318028051530,1.89457860506131,
              1.85954803752284,1.83311293265363,1.81246112281073,1.79588481870367
    $mean=($logs | Measure-Object -Average).Average
    $sum=0.0
    foreach ($x in $logs) {$sum+=($x-$mean)*($x-$mean)}
    $radius=$critical[$n-5]*[Math]::Sqrt($sum/($n*($n-1)))
    $result.geometricMean=[Math]::Exp($mean)
    $result.lower=[Math]::Exp($mean-$radius)
    $result.upper=[Math]::Exp($mean+$radius)
    if ($result.lower -ge 0.80 -and $result.upper -le 1.25) {
        $result.verdict='equivalent'
        $result.equivalent=$true
    } elseif ($result.lower -gt 1.25) {
        $result.verdict='superior'
    } elseif ($result.upper -lt 0.80) {
        $result.verdict='inferior'
    } else {
        $result.verdict='inconclusive'
    }
    return $result
}

function Get-BehaviorVerdict($Cases) {
    $sizes=[ordered]@{protocol=20;config=30;capture=40;image=40;generation=60;ui=10}
    $minimum=@{protocol=16;config=24;capture=36;image=36;generation=54}
    $groups=[ordered]@{}
    $passedAll=$true
    if ($Cases.Count -ne 200) {throw 'Expected 200 distinct cases'}
    foreach ($name in $sizes.Keys) {
        $values=@(foreach ($key in $Cases.Keys) {
            if ($key.StartsWith("$name/")) {$Cases[$key]}
        })
        if ($values.Count -ne $sizes[$name]) {throw "Unexpected case count for $name"}
        $passed=@($values -eq 'pass').Count
        $failed=@($values -eq 'fail').Count
        $ok=if ($minimum.ContainsKey($name)) {$passed -ge $minimum[$name]}
        if ($ok -eq $false) {$passedAll=$false}
        $groups[$name]=[ordered]@{
            passed=$passed;failed=$failed;untested=$values.Count-$passed-$failed
            required=$minimum[$name];pass=$ok
        }
    }
    return [ordered]@{pass=$passedAll;groups=$groups}
}

function Get-PlayerVerdict($Evidence,$CandidateHash,$Renderer,[string[]]$Critical) {
    $blocked=@($Critical)
    $pending=@()
    $entry=$null
    if ($null -ne $Evidence) {
        if ($Evidence.candidateSha256 -ne $CandidateHash -or $Evidence.plusOptimizations -isnot [bool] -or
            $Evidence.plusOptimizations) {throw 'Player evidence must match the standard executable'}
        $entry=$Evidence.renderers.$Renderer
    }
    foreach ($key in 'blackScreen','hang','inputLoss','crash','imageCorruption','recovery',
                     'startStop','inputResponse','longSession') {
        if ($entry.$key -eq 'fail') {
            $blocked+=$key
        } elseif ($entry.$key -ne 'pass' -or [string]::IsNullOrWhiteSpace($entry.source)) {
            $pending+=$key
        }
    }
    # 必须来自实际呈现间隔，捕获帧龄、GPU 执行时间等不能代替。
    $ratio=$null
    $timing=$entry.presentP95
    if ($timing -and ![string]::IsNullOrWhiteSpace($timing.source) -and
        $timing.referenceMs -is [ValueType] -and $timing.candidateMs -is [ValueType] -and
        $timing.referenceMs -isnot [bool] -and $timing.candidateMs -isnot [bool] -and
        [double]::IsFinite($timing.referenceMs) -and [double]::IsFinite($timing.candidateMs) -and
        $timing.referenceMs -gt 0 -and $timing.candidateMs -gt 0) {
        $ratio=[double]$entry.presentP95.candidateMs/[double]$entry.presentP95.referenceMs
        if ($ratio -gt 1.10) {$blocked+='presentP95'}
    } else {
        $pending+='presentP95'
    }
    $status=if ($blocked.Count) {'failed'} elseif ($pending.Count) {'pending'} else {'passed'}
    return [ordered]@{status=$status;blocked=$blocked;pending=$pending;presentP95Ratio=$ratio;evidence=$entry}
}
