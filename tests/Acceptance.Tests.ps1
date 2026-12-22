#requires -Version 7.4
$ErrorActionPreference='Stop'
. "$PSScriptRoot/Acceptance.ps1"

$gpuA='000000000000013b'
$gpuB='000000000000021c'
$adapters=@(
    @{name='Test GPU';luid=$gpuA}
    @{name='Other GPU';luid='00000000000002ec'}
    @{name='Test GPU';luid=$gpuB}
)
if ((Get-PerformanceAdapter @{gpu='Test GPU (#2)'} $adapters $true) -ne $gpuB -or
    (Get-PerformanceAdapter @{gpu='Test GPU (#1)'} $adapters $true) -ne $gpuA -or
    (Get-PerformanceAdapter @{gpu='Test GPU'} @($adapters[0]) $true) -ne $gpuA -or
    (Get-PerformanceAdapter @{gpu='Test GPU';gpu_id="luid:$gpuA"} $null $false) -ne $gpuA) {
    throw 'Adapter lookup'
}
foreach ($label in 'Test GPU','Test GPU (#3)','Unknown GPU') {
    $resolved=$false
    try {$resolved=!!(Get-PerformanceAdapter @{gpu=$label} $adapters $true)} catch {}
    if ($resolved) {throw "Ambiguous or invalid adapter accepted: $label"}
}

foreach ($case in @(
    @('dx11',    100,     $false, 95),
    @('dx11-enhanced', 99,$false, 98.5),
    @('dx12',    101,     $false, 101),
    @('dx11',    100,     $true, 101),
    @('dx11',    100.001, $true, 110.0011),
    @('dx12',    105,     $true, 115.5),
    @('dx12',    105.001, $true, 126.0012)
)) {
    $target=Get-ShortGpuTarget $case[0] $case[1] $case[2]
    if ([Math]::Abs($target-$case[3]) -gt 1e-9) {throw "Wrong short threshold: $case"}
}
if ($null -ne (Get-ShortGpuTarget vulkan 120 $true)) {throw 'Vulkan has no required short threshold'}

foreach ($boundary in 0.8,1.0,1.25) {
    $interval=Measure-PairedRatio (@($boundary)*5)
    if (!$interval.equivalent) {throw "Inclusive boundary failed: $boundary"}
}
foreach ($case in @(
    @{ratios=@(1.0)*4;expected='insufficient'}
    @{ratios=@(1.26)*5;expected='superior'}
    @{ratios=@(0.79)*5;expected='inferior'}
    @{ratios=@(0.5,2,1,1,1);expected='inconclusive'}
    @{ratios=@(1,1,0,1,1);expected='invalid'}
    @{ratios=@(1,1,[double]::NaN,1,1);expected='invalid'}
)) {
    $interval=Measure-PairedRatio $case.ratios
    if ($interval.equivalent -or $interval.verdict -ne $case.expected) {throw $case.expected}
}
$interval=Measure-PairedRatio @(0.9,1.0,1.0,1.0,1.1)
if ([Math]::Abs($interval.geometricMean-[Math]::Pow(0.99,0.2)) -gt 1e-10 -or
    $interval.lower -ge 0.94 -or $interval.upper -le 1.06 -or !$interval.equivalent) {throw 'Paired interval'}

$cases=@{}
$thresholds=@{protocol=16;config=24;capture=36;image=36;generation=54;ui=0}
$sizes=@{protocol=20;config=30;capture=40;image=40;generation=60;ui=10}
foreach ($name in $sizes.Keys) {
    for ($i=0;$i -lt $sizes[$name];$i++) {
        $cases["$name/$i"]=if ($i -lt $thresholds[$name]) {'pass'} else {'untested'}
    }
}
$result=Get-BehaviorVerdict $cases
if (!$result.pass -or $null -ne $result.groups.ui.pass -or $result.groups.capture.untested -ne 4) {throw 'Group boundary'}
foreach ($name in 'protocol','config','capture','image','generation') {
    $cases["$name/0"]='fail'
    if ((Get-BehaviorVerdict $cases).pass) {throw "Missing gate: $name"}
    $cases["$name/0"]='pass'
}
$player=@{source='test';blackScreen='pass';hang='pass';inputLoss='pass';crash='pass'
          imageCorruption='pass';recovery='pass';startStop='pass';inputResponse='pass';longSession='pass'
          presentP95=@{source='test';referenceMs=10;candidateMs=11}}
$data=@{candidateSha256='test';plusOptimizations=$false;renderers=@{dx12=$player}}
if ((Get-PlayerVerdict $null 'test' dx12 @()).status -ne 'pending') {throw 'Missing player data'}
if ((Get-PlayerVerdict $data 'test' dx12 @()).status -ne 'passed') {throw 'P95 boundary'}
if ((Get-PlayerVerdict $data 'test' dx12 @('timeout')).status -ne 'failed') {throw 'Critical timeout'}
foreach ($key in 'blackScreen','hang','inputLoss','crash','imageCorruption','recovery','startStop','inputResponse','longSession') {
    $player[$key]='fail'
    if ((Get-PlayerVerdict $data 'test' dx12 @()).status -ne 'failed') {throw $key}
    $player[$key]='pass'
}
$player.presentP95.candidateMs=11.01
if ((Get-PlayerVerdict $data 'test' dx12 @()).status -ne 'failed') {throw 'P95 regression'}
$player.presentP95.candidateMs=0
if ((Get-PlayerVerdict $data 'test' dx12 @()).status -ne 'pending') {throw 'Invalid P95'}

# 采样引擎失联时即使其余 57 个插帧项目通过，也必须否决。复现并行任务与主线程间的传递。
foreach ($i in 54..56) {$cases["generation/$i"]='pass'}
$behavior=Get-BehaviorVerdict $cases
if (!$behavior.pass -or $behavior.groups.generation.passed -ne 57) {throw 'Invalid crash fixture'}
$failures=[Collections.Concurrent.ConcurrentQueue[string]]::new()
$scriptPath="$PSScriptRoot/Acceptance.ps1"
'motion','write' | ForEach-Object -Parallel {
    $ErrorActionPreference='Stop'
    . $using:scriptPath
    $stage=$_
    $child=[Diagnostics.Process]::new()
    $child.StartInfo.FileName=(Get-Process -Id $PID).Path
    $child.StartInfo.UseShellExecute=$false
    $child.StartInfo.CreateNoWindow=$true
    $child.StartInfo.RedirectStandardInput=$true
    $child.StartInfo.Arguments='-NoProfile -NonInteractive -Command "exit 43"'
    try {
        $null=$child.Start()
        if (!$child.WaitForExit(10000) -or $child.ExitCode -ne 43) {throw 'Child exit fixture failed'}
        try {
            if ($stage -eq 'motion') {throw 'Motion sampler exited with 1'}
            $child.StandardInput.WriteLine('status')
            $child.StandardInput.Flush()
        } catch {
            Add-EngineFailure $using:failures $stage $child ($stage -eq 'write')
        }
    } finally {
        $child.Dispose()
    }
}
if ($failures.Count -ne 2) {throw 'Lost worker failure'}
$player.presentP95.candidateMs=10
$crash=Get-PlayerVerdict $data 'test' dx12 $failures.ToArray()
if ($crash.status -ne 'failed' -or $crash.blocked.Count -ne 2) {throw 'Candidate crash was ignored'}
$current=[Diagnostics.Process]::GetCurrentProcess()
try {
    Add-EngineFailure $failures 'sampler only' $current $false
    Add-EngineFailure $null 'reference' $current $true
    if ($failures.Count -ne 2) {throw 'Sampler or reference failure attributed to candidate'}
    Add-EngineFailure $failures 'broken pipe' $current $true
    if ($failures.Count -ne 3) {throw 'Lost contact with a live process was ignored'}
} finally {
    $current.Dispose()
}
'Acceptance checks passed'
