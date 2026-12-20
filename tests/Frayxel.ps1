#requires -Version 7.4
param(
    [ValidateSet('dx12','dx11','vulkan')][string[]]$Api=@('dx12','dx11','vulkan'),
    [string]$ReferenceEngine,
    [switch]$Quick
)
$ErrorActionPreference='Stop'
$exe=if ($ReferenceEngine) {
    $spec=Get-Content -Raw "$PSScriptRoot/Parity.json" | ConvertFrom-Json
    if ((Get-FileHash $ReferenceEngine).Hash -ne $spec.referenceSha256) {throw 'Reference hash mismatch'}
    $ReferenceEngine
} else {& "$PSScriptRoot/Product.ps1"}
Add-Type -AssemblyName System.Windows.Forms
$form=[Windows.Forms.Form]::new()
$form.Text="Frayxel motion $PID"
$form.FormBorderStyle='None'
$form.ClientSize=[Drawing.Size]::new(640,360)
$form.BackColor='SteelBlue'
$box=[Windows.Forms.Panel]::new()
$box.Size=[Drawing.Size]::new(108,92)
$box.Top=105
$box.BackColor='Gold'
$form.Controls.Add($box)
$form.Show()
function Read-Reply {
    $line=$process.StandardOutput.ReadLineAsync()
    if (!$line.Wait(15000) -or !$line.Result) {throw "Engine disconnected, exit $($process.ExitCode)"}
    $line.Result | ConvertFrom-Json
}
function Send-Request($body) {
    $process.StandardInput.WriteLine(($body|ConvertTo-Json -Compress))
    $reply=Read-Reply
    if (!$reply.ok) {throw $reply.error.message}
    $reply.result
}
function Test-Mode($backend,$model,$factor,[bool]$wide=$false,[bool]$pixel=$false) {
    Write-Host "Testing $backend $model ${factor}x wide=$wide pixel=$pixel"
    $process=[Diagnostics.Process]::new()
    $process.StartInfo.FileName=$exe
    if (!$ReferenceEngine) {$process.StartInfo.Arguments='--engine'}
    $process.StartInfo.UseShellExecute=$false
    $process.StartInfo.CreateNoWindow=$true
    $process.StartInfo.RedirectStandardInput=$process.StartInfo.RedirectStandardOutput=$true
    $process.StartInfo.StandardOutputEncoding=[Text.Encoding]::UTF8
    $renderer=if ($backend -eq 'vulkan') {'vulkan'} else {'dx12'}
    $job=@{command='start';renderer=$renderer;backend=$renderer;gpu_fallback=$false;hwnd="$($form.Handle)"
        pid=$PID;fg=$true;fg_engine='frayxel';fx_ai=($model -eq 'AI');fx_dx11=($backend -eq 'dx11')
        fx_performance=($model -eq 'Performance');fx_wide=$wide;fx_pixel=$pixel;factor=$factor
        nosync=$true;scene=$false;osd=1;filter=3;model='flyhighfg2';fast=$true}
    try {
        $null=$process.Start()
        if ((Read-Reply).event -ne 'ready') {throw 'Handshake failed'}
        $form.Activate()
        $null=Send-Request $job
        $clock=[Diagnostics.Stopwatch]::StartNew()
        $first=$null
        while ($clock.Elapsed.TotalSeconds -lt 40) {
            $box.Left=[int](250+220*[Math]::Sin($clock.Elapsed.TotalSeconds*2.25))
            [Windows.Forms.Application]::DoEvents()
            Start-Sleep -Milliseconds 30
            $s=Send-Request @{command='status'}
            if ($s.state -eq 'error') {throw ($s | ConvertTo-Json -Depth 5 -Compress)}
            if ($s.state -ne 'running' -or $s.output_fps -le 0 -or $s.generated -le 0) {continue}
            if (!$first) {$first=$s.generated;continue}
            if ($s.generated -gt $first) {break}
        }
        $g=$s.generation
        if (!$first -or $s.generated -le $first -or $s.recovered -or $g.engine -ne 'frayxel' -or
            $g.api -ne $backend -or $g.model -ne "Frayxel $model" -or $g.factor -ne $factor -or
            $g.wide -ne $wide -or $g.pixel -ne $pixel) {throw ($s|ConvertTo-Json -Depth 5 -Compress)}
        [pscustomobject]@{
            api=$g.api;model=$g.model;factor=$g.factor;wide=$g.wide;pixel=$g.pixel;first=$first
            generated=$s.generated;frames=$s.frames;fps=$s.output_fps;pair=$s.gpu_pair_ms;mid=$s.gpu_mid_ms
            bytes=$g.image_bytes;gpu=$s.gpu;width=$s.width;height=$s.height
        }
        $null=Send-Request @{command='shutdown'}
        if (!$process.WaitForExit(5000) -or $process.ExitCode) {throw 'Abnormal shutdown'}
    } finally {
        if ($process.Id -and !$process.HasExited) {$process.Kill()}
        $process.Dispose()
    }
}
try {
    foreach ($backend in $Api) {
        if ($Quick) {Test-Mode $backend Standard 2;continue}
        foreach ($model in 'Standard','Performance') {
            foreach ($factor in 2,3,4) {Test-Mode $backend $model $factor}
        }
        if ($backend -eq 'dx11') {
            Test-Mode dx11 AI 2
            Test-Mode dx11 Standard 2 -wide $true
            Test-Mode dx11 Standard 2 -pixel $true
        }
    }
} finally {$form.Dispose()}
