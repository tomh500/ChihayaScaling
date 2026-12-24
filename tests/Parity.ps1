#requires -Version 7.4
param(
    [Parameter(Mandatory)][string]$ReferenceEngine,
    [ValidateSet("Release","Debug")][string]$Configuration="Release",
    [string[]]$Capture=@(),
    [switch]$Images,
    [switch]$Motion,
    [switch]$CursorWarp,
    [string]$RetryPrefix="",
    [switch]$RetryHud,
    [switch]$Scenes,
    [ValidateRange(1,3)][int]$ModelWorkers=1,
    [switch]$Ui,
    [string]$Gpu="",
    [string]$Report="",
    [switch]$RequireBase,
    [ValidateSet("dx12","dx11-enhanced","dx11")][string]$Renderer="dx12",
    [switch]$AllRenderers,
    [switch]$PlusOptimizations,
    [switch]$ComparePlus,
    [switch]$ComparePlusPerformance,
    [switch]$IncludeVulkan,
    [switch]$Performance,
    [ValidateRange(1,12)][int]$PerformancePairs=5,
    [ValidateSet(0,1)][int]$PerformanceStandard=0,
    [string]$PlayerEvidence="",
    [string]$BasedCandidate=""
)
$ErrorActionPreference="Stop"
. "$PSScriptRoot/Acceptance.ps1"
if ($RetryPrefix -and ($RequireBase -or $Performance -or $ComparePlus -or $PlusOptimizations -or $Images -or $Motion -or $Scenes -or $Ui)) {
    throw 'Focused retries only support capture, cursor warp and HUD diagnostics on the standard build'
}
if (($ComparePlus -or $Performance) -and !$AllRenderers) {throw 'Use -AllRenderers for a paired or performance run'}
if ($PlusOptimizations -and ($ComparePlus -or $RequireBase)) {throw 'Plus-only runs are diagnostic'}
if ($BasedCandidate -and !$Performance) {throw 'Use -Performance with -BasedCandidate'}
if (($ComparePlusPerformance -or $IncludeVulkan) -and !$Performance) {throw 'Use -Performance to compare renderers'}
if ($ComparePlusPerformance -and $PlusOptimizations) {throw 'Select either Plus only or paired performance'}
$manifest="$PSScriptRoot/Parity.json"
$manifestHash=(Get-FileHash -LiteralPath $manifest).Hash
$spec=Get-Content -Raw -LiteralPath $manifest | ConvertFrom-Json -AsHashtable
$exe=& "$PSScriptRoot/Product.ps1" $Configuration
$candidateHash=(Get-FileHash -LiteralPath $exe).Hash
$ReferenceEngine=(Resolve-Path -LiteralPath $ReferenceEngine).Path
if ((Get-FileHash -LiteralPath $ReferenceEngine).Hash -ne $spec.referenceSha256) {
    throw "Expected the FluxScale $($spec.referenceVersion) reference engine"
}
. "$PSScriptRoot/Reference.ps1"
Assert-FluxReference $spec
if ($AllRenderers) {
    if (!$Report) {throw 'Supply the report path prefix for the three engine reports'}
    $round=[guid]::NewGuid().ToString()
    $referenceSamples=[hashtable]::Synchronized(@{})
    $params=@{} + $PSBoundParameters
    foreach ($key in 'AllRenderers','RequireBase','Report','Renderer','ComparePlus','ComparePlusPerformance','IncludeVulkan','Performance','PerformancePairs','BasedCandidate','PlusOptimizations') {$params.Remove($key)}
    $passedAll=$true
    if ($Performance) {
        & "$PSScriptRoot/Performance.ps1" -ReferenceEngine $ReferenceEngine -Report "$Report-performance.json" `
            -Candidate $exe -BasedCandidate $BasedCandidate -ComparePlus:($ComparePlus -or $ComparePlusPerformance) `
            -IncludeVulkan:$IncludeVulkan -PlusOptimizations:$PlusOptimizations -RoundId $round -Pairs $PerformancePairs `
            -PerformanceStandard $PerformanceStandard
        if (!$PlusOptimizations) {
            $performanceRows=Get-Content -Raw -LiteralPath "$Report-performance.json" | ConvertFrom-Json
            foreach ($rendererName in 'dx12','dx11-enhanced','dx11') {
                $row=@($performanceRows | Where-Object {$_.variant -eq 'base' -and $_.name -eq $rendererName})
                if ($row.Count -ne 1 -or $row[0].round -ne $round -or $row[0].sha256 -ne $candidateHash) {
                    throw 'Missing or changed performance result'
                }
                if (!$row[0].performancePass) {$passedAll=$false}
                if ($PerformanceStandard -eq 1) {
                    if (!$row[0].equivalence.medianGpuMs.equivalent -or
                        !$row[0].equivalence.outputFps.equivalent) {$passedAll=$false}
                    if ($ComparePlusPerformance -or $ComparePlus) {
                        $plusRow=@($performanceRows | Where-Object {$_.variant -eq 'plus' -and $_.name -eq $rendererName})
                        if ($plusRow.Count -ne 1 -or $plusRow[0].round -ne $round -or
                            $plusRow[0].sha256 -ne $candidateHash) {
                            throw 'Missing or changed Plus performance result'
                        }
                        if (!$plusRow[0].performancePass) {$passedAll=$false}
                    }
                }
            }
        }
    }
    $variants=if ($ComparePlus) {$false,$true} else {$PlusOptimizations.IsPresent}
    foreach ($plus in $variants) {
        foreach ($backend in 'dx12','dx11-enhanced','dx11') {
            $file=if ($plus) {"$Report-plus-$backend.json"} else {"$Report-$backend.json"}
            Write-Host "Round $round $file"
            & $PSCommandPath @params -Renderer $backend -PlusOptimizations:$plus -Report $file
            $result=Get-Content -Raw -LiteralPath $file | ConvertFrom-Json -AsHashtable
            if ($result.candidateSha256 -ne $candidateHash -or $result.round -ne $round -or
                $result.manifestSha256 -ne $manifestHash -or $result.renderer -ne $backend -or
                $result.plusOptimizations -ne $plus) {throw 'Round changed'}
            if (!$plus -and !$result.eligible) {$passedAll=$false}
        }
    }
    if ($RequireBase -and !$passedAll) {throw 'At least one renderer missed a required behavior or performance gate'}
    return
}
if (!$referenceSamples) {
    $round=[guid]::NewGuid().ToString()
    $referenceSamples=[hashtable]::Synchronized(@{})
}
$vendor=git -C "$PSScriptRoot/.." rev-parse --verify "$($spec.upstream):vendor/flyhigh"
foreach ($entry in @{"models"=$spec.sourceModelsTree;"shaders"=$spec.sourceShadersTree;
                      "crates/flyhigh-engine/src"=$spec.sourceEngineTree}.GetEnumerator()) {
    $tree=git -C "$PSScriptRoot/.." rev-parse --verify "$($spec.source):$($entry.Key)"
    if ($LASTEXITCODE -or $tree -ne $entry.Value) { throw "FlyHigh snapshot mismatch for $($entry.Key)" }
}
$results=[ordered]@{}
$notes=[ordered]@{}
$criticalFailures=[Collections.Concurrent.ConcurrentQueue[string]]::new()
function Add-Case([string]$key) { $results.Add($key,"untested") }
function Set-Verdict([string]$key,[bool]$ok) {
    if ($results[$key] -ne "untested") { throw "Unknown or duplicate case $key" }
    $results[$key]=if ($ok) {"pass"} else {"fail"}
}
foreach ($t in $spec.protocol) { Add-Case "protocol/$($t.id)" }
foreach ($t in $spec.config) { Add-Case "config/$($t.id)" }
foreach ($m in $spec.capture.modes) {
    foreach ($t in $spec.capture.checks) { Add-Case "capture/$m/$t" }
}
foreach ($f in $spec.image.filters) {
    foreach ($t in $spec.image.patterns) { Add-Case "image/$f/$t" }
}
foreach ($t in $spec.image.geometry) { Add-Case "image/geometry/$t" }
foreach ($m in $spec.generation.models) {
    foreach ($t in $spec.generation.checks) { Add-Case "generation/$m/$t" }
}
foreach ($t in $spec.ui) { Add-Case "ui/$t" }
if ($results.Count -ne 200) { throw "Expected 200 distinct cases" }
# 保留旧报告的总数和字段，验收按各组独立计算。
$requiredPasses=$null
$total=$results.Count
if ($RetryPrefix) {
    $previous="$RetryPrefix-$Renderer.json"
    if ($Report -and [IO.Path]::GetFullPath($Report) -eq [IO.Path]::GetFullPath($previous)) {throw 'Choose a new report name'}
    $prior=Get-Content -LiteralPath $previous -Raw | ConvertFrom-Json -AsHashtable
    if ($prior.renderer -ne $Renderer -or $prior.manifestSha256 -ne $manifestHash -or
        $prior.referenceSha256 -ne $spec.referenceSha256 -or $prior.plusOptimizations -or
        $prior.configuration -ne $Configuration) {throw 'Incompatible retry source'}
    $Capture=@($Capture | Where-Object { $mode=$_
        @($spec.capture.checks | Where-Object {$prior.cases["capture/$mode/$_"] -in 'fail','untested'}).Count
    })
    foreach ($key in @($results.Keys)) {
        if ($prior.cases[$key] -notin 'fail','untested' -or !(
            ($key.StartsWith('capture/') -and $key.Split('/')[1] -in $Capture) -or
            ($CursorWarp -and $key.EndsWith('/cursor-warp')) -or ($RetryHud -and $key -eq 'ui/hud-region-to-engine')
        )) {$results.Remove($key)}
    }
    $total=$results.Count
    $requiredPasses=$null
}

function Invoke-Probe($path,$mode,$lines,$count) {
    $p=[Diagnostics.Process]::new()
    $info=$p.StartInfo
    $info.FileName=$path
    $info.Arguments=$mode
    $info.UseShellExecute=$false
    $info.CreateNoWindow=$true
    $info.RedirectStandardInput=$info.RedirectStandardOutput=$info.RedirectStandardError=$true
    $info.StandardInputEncoding=$info.StandardOutputEncoding=[Text.UTF8Encoding]::new($false)
    try {
        $null=$p.Start()
        $out=$p.StandardOutput.ReadToEndAsync()
        $err=$p.StandardError.ReadToEndAsync()
        foreach ($line in $lines) { $p.StandardInput.WriteLine($line) }
        $p.StandardInput.Close()
        if (!$p.WaitForExit(15000)) {
            $p.Kill()
            throw "Timeout running $path $mode"
        }
        if ($p.ExitCode) { throw "Probe failed $($p.ExitCode) $($err.Result)" }
        $rows=$out.Result.TrimEnd("`r","`n") -split "\r?\n"
        if ($rows.Count -ne $count) { throw "Expected $count replies, got $($rows.Count) from $path" }
        return $rows
    } finally { $p.Dispose() }
}

# Ignore JSON object order. Only the top-level config expectations are partial.
function Test-Same($a,$b,[switch]$Subset) {
    if ($null -eq $a -or $null -eq $b) { return ($null -eq $a -and $null -eq $b) }
    if ($a -is [Collections.IDictionary]) {
        if ($b -isnot [Collections.IDictionary] -or (!$Subset -and $a.Count -ne $b.Count)) { return $false }
        foreach ($key in $a.Keys) {
            if (!$b.Contains($key) -or !(Test-Same $a[$key] $b[$key])) { return $false }
        }
        return $true
    }
    if ($a -is [array]) {
        if ($b -isnot [array] -or $a.Length -ne $b.Length) { return $false }
        for ($i=0;$i -lt $a.Length;$i++) {
            if (!(Test-Same $a[$i] $b[$i])) { return $false }
        }
        return $true
    }
    if (($a -is [long] -or $a -is [double]) -and ($b -is [long] -or $b -is [double])) {
        return [Math]::Abs([double]$a-[double]$b) -lt 0.000001
    }
    return $a.Equals($b)
}
if (!$RetryPrefix) {
$lines=foreach ($t in $spec.protocol) { if ($null -ne $t.line) { $t.line } }
$ref=Invoke-Probe $ReferenceEngine "" $lines $spec.protocol.Count
$cpp=Invoke-Probe $exe "--engine" $lines $spec.protocol.Count
for ($i=0;$i -lt $cpp.Count;$i++) {
    $key="protocol/$($spec.protocol[$i].id)"
    $a=$ref[$i] | ConvertFrom-Json -AsHashtable
    $b=$cpp[$i] | ConvertFrom-Json -AsHashtable
    $ok=Test-Same $a $b
    Set-Verdict $key $ok
    if (!$ok) { $notes[$key]=@{reference=$a;candidate=$b} }
}
$lines=foreach ($t in $spec.config) { $t | ConvertTo-Json -Depth 16 -Compress }
$cpp=Invoke-Probe $exe "--settings-probe" $lines $spec.config.Count
for ($i=0;$i -lt $cpp.Count;$i++) {
    $t=$spec.config[$i]
    $key="config/$($t.id)"
    $b=$cpp[$i] | ConvertFrom-Json -AsHashtable
    $ok=Test-Same $t.expected $b -Subset
    Set-Verdict $key $ok
    if (!$ok) { $notes[$key]=@{reference=$t.expected;candidate=$b} }
}

}
function Test-PathUsed($s,$mode,$original) {
    $api=if ($mode.StartsWith("dxgi")) {"DXGI"} else {"WGC"}
    if ($s.capture_api -ne $api -or $s.hdr -ne ($mode -eq "wgc-hdr")) { return $false }
    if ($mode -eq "wgc-independent" -and !($s.cursor_draws -gt 0)) { return $false }
    if ($mode -in "wgc-cpu","wgc-d3d12") {
        $path=if ($original) {$s.transfer_path} else {$s.transfer}
        return $s.cross_gpu -and !$s.gpu_fallback -and !$s.recovered -and $path -eq $mode.Substring(4)
    }
    return $s.cross_gpu -eq $false
}
foreach ($m in $Capture) {
    if ($m -cnotin $spec.capture.modes) { throw "Invalid capture mode $m" }
    $options=@{Configuration=$Configuration;Desktop=$m.StartsWith("dxgi");Full=$m.EndsWith("-full")
               FocusedRetry=[bool]$RetryPrefix
               Hdr=($m -eq "wgc-hdr");NoCursor=($m -ne "wgc-independent")}
    if ($m -in "wgc-cpu","wgc-d3d12") {
        if (!$Gpu) { throw "Provide a second adapter with -Gpu for $m" }
        $options.Gpu=$Gpu
        $options.Transfer=if ($m -eq "wgc-cpu") {1} else {2}
    }
    $key="capture/$m"
    $fpsOnly=$RetryPrefix -and $results.Contains("$key/positive-fps-and-output") -and
        @($results.Keys -like "$key/*").Count -eq 1
    $options.FpsOnly=$fpsOnly
    $expectedCount=if ($fpsOnly) {1} else {4}
    try {
        if (!$referenceSamples.ContainsKey($key)) {
            $referenceSamples[$key]=@(& "$PSScriptRoot/Smoke.ps1" @options -ReferenceEngine $ReferenceEngine | ConvertFrom-Json)
        }
        $a=$referenceSamples[$key]
        if ($a.Count -ne $expectedCount -or !(Test-PathUsed $a[0] $m $true)) { throw "Reference route not confirmed" }
    } catch {
        $notes[$key]="Reference unavailable. $($_.Exception.Message)"
        continue
    }
    try {
        $b=@(& "$PSScriptRoot/Smoke.ps1" @options -Renderer $Renderer -PlusOptimizations:$PlusOptimizations `
                -CriticalFailures $criticalFailures -CaseName $key | ConvertFrom-Json)
        if ($b.Count -ne $expectedCount -or !(Test-PathUsed $b[0] $m $false)) { throw "Candidate route not confirmed" }
    } catch {
        $notes[$key]="Candidate incomplete. $($_.Exception.Message)"
        continue
    }
    $checks=@(
        ($a[0].width -eq $b[0].width -and $a[0].height -eq $b[0].height)
        ($a[0].fps -gt 0 -and $a[0].output_fps -gt 0 -and $b[0].fps -gt 0 -and $b[0].output_fps -gt 0)
        ($a[1].state -eq "paused" -and $b[1].state -eq "paused" -and $a[1].manual -and $b[1].manual -and $a[1].frames -ge $a[0].frames -and $b[1].frames -ge $b[0].frames)
        ($a[2].frames -gt $a[1].frames -and $b[2].frames -gt $b[1].frames)
        ($a[3].width -gt $a[0].width -and $a[3].width -eq $b[3].width -and $a[3].height -eq $b[3].height)
    )
    for ($i=0;$i -lt $checks.Count;$i++) {
        $id="$key/$($spec.capture.checks[$i])"
        if ($results.Contains($id)) {Set-Verdict $id $checks[$i]}
    }
    $notes[$key]=@{reference=$a;candidate=$b}
}

if ($Images) {
    if (!$referenceSamples.ContainsKey('images')) {
        $referenceSamples.images=@(& "$PSScriptRoot/Smoke.ps1" -Configuration $Configuration -ReferenceEngine $ReferenceEngine -Images)
    }
    $a=$referenceSamples.images
    $b=@(& "$PSScriptRoot/Smoke.ps1" -Configuration $Configuration -Renderer $Renderer -PlusOptimizations:$PlusOptimizations `
            -CriticalFailures $criticalFailures -CaseName image -Images)
    if ($a.Count -ne 11 -or $b.Count -ne 11) { throw "Incomplete image sample set" }
    function Compare-Preview($key,$index,$tile) {
        $r=$a[$index]
        $c=$b[$index]
        $notes[$key]=@{width=$r.w;height=$r.h;referenceScale=$r.scale;candidateScale=$c.scale
                       referenceBgr=$r.flat;candidateBgr=$c.flat;referenceSamples=$r.samples;candidateSamples=$c.samples}
        $ok=$c.settled -and $r.w -eq $c.w -and $r.h -eq $c.h -and [math]::Abs($r.scale-$c.scale) -lt 0.00001
        if ($ok -and $r.settled) {
            $delta=[PreviewDiff]::Compare($r.bytes,$c.bytes,$r.w,$r.h,$r.scale,$tile)
            $notes[$key].meanError=$delta[0]
            $notes[$key].p99Error=$delta[1]
            $ok=$delta[0] -le $spec.image.maxMeanError -and $delta[1] -le $spec.image.maxP99Error
        }
        # Keep the measured difference for diagnosis even if both previews
        # have the same color shift. A bad reference never earns a pass.
        if (!$r.settled -or $r.flat -ne "192,128,64") {
            $notes[$key].reason="Reference color patch did not match the known input"
            return
        }
        Set-Verdict $key $ok
    }
    for ($i=0;$i -lt 7;$i++) {
        for ($j=0;$j -lt 5;$j++) {
            Compare-Preview "image/$($spec.image.filters[$i])/$($spec.image.patterns[$j])" $i $j
        }
    }
    # Bilinear with no ratio limit doubles as the aspect-fit sample.
    foreach ($j in 0..4) { Compare-Preview "image/geometry/$($spec.image.geometry[$j])" @(1,7,8,9,10)[$j] -1 }
}

if ($Motion -or $Scenes -or $CursorWarp) {
    $criteria=$spec.generation.motion
    function Measure-Phases($s,$model,$factor) {
        $g=$s.generation
        $valid=$s.width -eq 256 -and $s.height -eq 160 -and $s.scale -eq 1 -and $s.factor -eq $factor -and
            $g.model -eq $model -and $g.width -eq 256 -and $g.height -eq 160 -and $g.k -eq 1 -and $g.pin -and
            $s.frames -ge $criteria.minFrames -and $s.generated -le $s.frames*($factor-1) -and
            $s.generated -ge $criteria.minGeneratedFraction*$s.frames*($factor-1)
        $phases=for ($i=0;$i -le $factor;$i++) {
            $center=119.5+16*$i/$factor
            $hits=@($s.points | Where-Object { [math]::Abs($_.x-$center) -le $criteria.maxCenterError -and
                        $_.solid -ge $criteria.minSolidWidth -and $_.solid -le $criteria.maxSolidWidth })
            if ($hits.Count -lt $criteria.minObservations) { $valid=$false }
            @{count=$hits.Count;center=($hits.x|Measure-Object -Average).Average}
        }
        return @{valid=$valid;phases=$phases;frames=$s.frames;generated=$s.generated;generation=$g;observations=$s.points.Count}
    }
    function Test-ModelFiles($path,$model) {
        $dir=if ($model -eq "flyhighfg") {"models"} else {"models/$model"}
        foreach ($name in "flyhighfg.bin","flyhighfg.json","graph.json") {
            $file=Join-Path (Split-Path -Parent $path) "$dir/$name"
            $expected=git -C "$PSScriptRoot/.." rev-parse --verify "$($spec.source):$dir/$name"
            if ($LASTEXITCODE) { throw "Unknown model file $dir/$name" }
            if ($name.EndsWith(".bin")) {
                $actual=git hash-object --no-filters -- $file
            } else {
                $text=(Get-Content -Raw -LiteralPath $file -Encoding utf8).Replace("`r`n","`n")
                $bytes=[Text.Encoding]::UTF8.GetBytes($text)
                $header=[Text.Encoding]::ASCII.GetBytes("blob $($bytes.Length)`0")
                $actual=[Convert]::ToHexString([Security.Cryptography.SHA1]::HashData([byte[]]($header+$bytes)))
            }
            if ($actual -ne $expected) { throw "Unexpected model file $file" }
        }
    }
    $models=foreach ($model in $spec.generation.models) {
        if ($RetryPrefix -and !$results.Contains("generation/$model/cursor-warp")) {continue}
        try {
            Test-ModelFiles $ReferenceEngine $model
            Test-ModelFiles $exe $model
            $model
        } catch { $notes["generation/$model"]=$_.Exception.Message }
    }
    if ($Scenes) { . "$PSScriptRoot/Scenes.ps1" }
    $smoke="$PSScriptRoot/Smoke.ps1"
    if ($CursorWarp) {
        foreach ($model in $models) {
            $key="generation/$model/cursor-warp"
            $options=@{Configuration=$Configuration;Model=$model;CursorWarp=$true;FocusedRetry=[bool]$RetryPrefix}
            try {
                if (!$referenceSamples.ContainsKey($key)) {
                    $referenceSamples[$key]=& $smoke @options -ReferenceEngine $ReferenceEngine
                }
                $a=$referenceSamples[$key]
                $notes[$key]=@{reference=$a}
                if ([math]::Abs($a.points[1]-$a.points[0]-0.7*$a.width/0.97) -gt 2) {throw 'Reference warp displacement mismatch'}
                $b=& $smoke @options -Renderer $Renderer -PlusOptimizations:$PlusOptimizations `
                    -CriticalFailures $criticalFailures -CaseName $key
                $notes[$key].candidate=$b
                Set-Verdict $key ($a.width -eq $b.width -and [math]::Abs($a.points[0]-$b.points[0]) -le 2 -and
                    [math]::Abs($a.points[1]-$b.points[1]) -le 2)
            } catch {$notes["$key/error"]=$_.Exception.Message}
        }
    }
    # Workers only collect WGC data for their own HWND. All scoring and
    # duplicate checks stay on the main thread, along with DXGI and UI.
    $runs=$models | Where-Object {$Motion -or $Scenes} | ForEach-Object -Parallel {
        $ErrorActionPreference="Stop"
        $model=$_
        $cache=$using:referenceSamples
        $sample=@{model=$model;errors=@{};original=@();candidate=@()}
        try {
            if ($using:Scenes) {
                foreach ($mode in "soft","decisive","straight","adaptive","pacer") {
                    $clipOptions=@{Configuration=$using:Configuration;Model=$model;Scenes=$mode}
                    try {
                        Write-Host "Measuring $model $mode scenes"
                        $key="$model/$mode"
                        if (!$cache.ContainsKey($key)) {
                            $cache[$key]=@(& $using:smoke @clipOptions -ReferenceEngine $using:ReferenceEngine)
                        }
                        $sample.original+=$cache[$key]
                        $clipOptions.PlusOptimizations=$using:PlusOptimizations
                        $sample.candidate+=@(& $using:smoke @clipOptions -Renderer $using:Renderer `
                            -CriticalFailures $using:criticalFailures -CaseName "generation/$model/scenes-$mode")
                    } catch {
                        $sample.errors[$mode]=$_.Exception.Message
                    }
                }
            }
            if ($using:Motion) {
                $options=@{Configuration=$using:Configuration;Model=$model;Motion=@(2,3,4)}
                if (!$cache.ContainsKey("$model/motion")) {
                    Write-Host "Measuring $model on the reference engine"
                    $cache["$model/motion"]=@(& $using:smoke @options -ReferenceEngine $using:ReferenceEngine)
                }
                $sample.a=$cache["$model/motion"]
                Write-Host "Measuring $model on the C++ engine"
                $options.PlusOptimizations=$using:PlusOptimizations
                $sample.b=@(& $using:smoke @options -Renderer $using:Renderer `
                    -CriticalFailures $using:criticalFailures -CaseName "generation/$model/motion")
            }
        } catch { $sample.error=$_.Exception.Message }
        $sample
    } -ThrottleLimit $ModelWorkers
    foreach ($sample in $runs) {
        $model=$sample.model
        $key="generation/$model"
        foreach ($mode in $sample.errors.Keys) { $notes["$key/scenes-$mode"]=$sample.errors[$mode] }
        try {
            if ($Scenes) { Compare-Scenes $model $sample.original $sample.candidate }
            if ($sample.error) { throw $sample.error }
            if (!$Motion) {continue}
            $a=$sample.a
            $b=$sample.b
            if ($a.Count -ne 3 -or $b.Count -ne 3) { throw "Incomplete motion samples" }
        } catch {
            $notes[$key]=$_.Exception.Message
            continue
        }
        foreach ($factor in 2..4) {
            $id="$key/motion-x$factor"
            $r=Measure-Phases $a[$factor-2] $model $factor
            $c=Measure-Phases $b[$factor-2] $model $factor
            $notes[$id]=@{reference=$r;candidate=$c}
            if (!$r.valid) {
                $notes[$id].reason="Reference motion did not meet the sampling requirements"
                continue
            }
            $ok=$c.valid
            for ($i=0;$i -le $factor;$i++) {
                if ([math]::Abs($r.phases[$i].center-$c.phases[$i].center) -gt $criteria.maxCenterError) { $ok=$false }
            }
            Set-Verdict $id $ok
        }
    }
}

if ($Ui -or ($RetryPrefix -and $results.Contains('ui/hud-region-to-engine'))) {
    $uiResult=& "$PSScriptRoot/Ui.ps1" -Configuration $Configuration -Renderer $Renderer -PlusOptimizations:$PlusOptimizations -HudOnly:([bool]$RetryPrefix)
    foreach ($name in $uiResult.cases.Keys) { Set-Verdict "ui/$name" $uiResult.cases[$name] }
    $notes.ui=$uiResult.notes
}
$passed=@($results.Values -eq "pass").Count
$failed=@($results.Values -eq "fail").Count
$eligible=$behavior=$player=$null
if (!$PlusOptimizations -and !$RetryPrefix) {
    $behavior=Get-BehaviorVerdict $results
    $critical=$criticalFailures.ToArray()
    $evidence=if ($PlayerEvidence) {Get-Content -LiteralPath $PlayerEvidence -Raw | ConvertFrom-Json -AsHashtable}
    $player=Get-PlayerVerdict $evidence $candidateHash $Renderer $critical
    $eligible=$behavior.pass -and $player.status -ne 'failed'
}
$summary=[ordered]@{
    round=$round;renderer=$Renderer;referenceVersion=$spec.referenceVersion
    upstream=$spec.upstream;fluxScaleVendorTree=$vendor;source=$spec.source
    sourceModelsTree=$spec.sourceModelsTree;sourceShadersTree=$spec.sourceShadersTree;sourceEngineTree=$spec.sourceEngineTree
    referenceSha256=$spec.referenceSha256
    manifestSha256=$manifestHash
    candidateSha256=$candidateHash
    utc=[DateTime]::UtcNow.ToString("o");configuration=$Configuration;modelWorkers=$ModelWorkers
    passed=$passed;failed=$failed;untested=$total-$passed-$failed
    plusOptimizations=$PlusOptimizations.IsPresent;diagnosticOnly=($PlusOptimizations -or $RetryPrefix)
    percent=if (!$RetryPrefix) {$passed/2};requiredPasses=$requiredPasses;checkpoint=$eligible
    eligible=$eligible;cases=$results;notes=$notes
    behavior=$behavior;player=$player
}
if ($RetryPrefix) { $summary.retryOf=$prior.round }
try {
    if ((Get-FileHash -LiteralPath $exe).Hash -ne $candidateHash) {throw "Candidate changed during the run"}
    if ((Get-FileHash -LiteralPath $manifest).Hash -ne $manifestHash) {throw "Manifest changed during the run"}
    Assert-FluxReference $spec
} catch {
    # 跑到一半上游更新时保留原始诊断，不能把过期样本算作正式验收。
    $summary.eligible=$summary.checkpoint=$false
    $summary.diagnosticOnly=$true
    $summary.invalidReason=$_.Exception.Message
    if ($Report) {$summary | ConvertTo-Json -Depth 32 | Set-Content -LiteralPath "$Report.invalid.json" -Encoding utf8}
    throw
}
if ($Report) { $summary | ConvertTo-Json -Depth 32 | Set-Content -LiteralPath $Report -Encoding utf8 }
foreach ($group in "protocol","config","capture","image","generation","ui") {
    $values=@(foreach ($key in $results.Keys) { if ($key.StartsWith("$group/")) { $results[$key] } })
    "$group  $(@($values -eq 'pass').Count)/$($values.Count) passed, $(@($values -eq 'fail').Count) failed"
}
"$passed/$total passed, $failed failed, $($summary.untested) untested"
if ($player) {"Behavior groups passed: $($behavior.pass), player validation: $($player.status)"}
if ($RequireBase -and !$summary.eligible) { throw "Standard behavior or player gate failed" }
