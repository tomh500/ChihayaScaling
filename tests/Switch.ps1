#requires -Version 7.4
param(
    [ValidateSet('dx12','dx11-enhanced','dx11','vulkan')][string]$Renderer='dx12',
    [ValidateRange(2,100)][int]$Cycles=4,
    [ValidateRange(0,300)][int]$IdleSeconds=0,
    [string]$Candidate,
    [switch]$Autotune,
    [switch]$Fsr3,
    [ValidateSet('rife-v4.22-lite','rife-v4.26')][string]$Rife
)
$ErrorActionPreference='Stop'
if ($Rife -and ($Fsr3 -or $Autotune -or $Renderer -eq 'vulkan')) {
    throw 'RIFE switch tests require DirectX without FSR3 or autotuning'
}
if (!$Candidate) {$Candidate=& "$PSScriptRoot/Product.ps1"}
Add-Type -AssemblyName System.Windows.Forms
if (!('SwitchStats' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class SwitchStats {
    [DllImport("user32")] public static extern int GetGuiResources(IntPtr p, int flag);
}
'@
}
$form=[Windows.Forms.Form]::new()
$form.Text='ChihayaScaling switch test'
$form.FormBorderStyle='None'
$form.ClientSize=[Drawing.Size]::new(480,270)
$form.Show()
$engine=[Diagnostics.Process]::new()
$engine.StartInfo.FileName=$Candidate
$engine.StartInfo.Arguments='--engine'
$engine.StartInfo.UseShellExecute=$false
$engine.StartInfo.CreateNoWindow=$true
$engine.StartInfo.RedirectStandardInput=$engine.StartInfo.RedirectStandardOutput=$true
$engine.StartInfo.StandardOutputEncoding=[Text.Encoding]::UTF8
$cache=Join-Path ([IO.Path]::GetTempPath()) "ChihayaTune-$([guid]::NewGuid())"
function Read-Answer {
    $line=$engine.StandardOutput.ReadLineAsync()
    if (!$line.Wait(15000) -or !$line.Result) {throw 'Engine did not reply'}
    $line.Result | ConvertFrom-Json
}
function Send-Command($body,[string]$expectedError) {
    $engine.StandardInput.WriteLine(($body | ConvertTo-Json -Compress))
    $reply=Read-Answer
    if ($expectedError) {
        if ($reply.ok -or $reply.error.message -ne $expectedError) {throw "Expected $expectedError"}
    } elseif (!$reply.ok) {throw $reply.error.message}
    $reply.result
}
function Set-Mode([bool]$mode) {
    $reply=Send-Command @{command='set_plus_optimizations';plus_optimizations=$mode}
    if ($reply.requested_plus -ne $mode) {throw 'Wrong request acknowledgement'}
}
function Get-Sample($stage,$state) {
    $engine.Refresh()
    [pscustomobject]@{
        renderer=$Renderer;stage=$stage;state=$state.state;plus=$state.plus_optimizations;width=$state.width
        shader=$state.scale_shader;plusNodes=$state.generation.plus_nodes;generated=$state.generated
        arenaBytes=$state.generation.arena_bytes
        handles=$engine.HandleCount;privateMiB=[math]::Round($engine.PrivateMemorySize64/1MB,2)
        gdi=[SwitchStats]::GetGuiResources($engine.Handle,0);user=[SwitchStats]::GetGuiResources($engine.Handle,1)
        cacheHit=$state.tune_cache_hit;tunedUnit=$state.tuned_unit
    }
}
function Wait-Mode([bool]$mode,$stage,[bool]$paused=$false,[int]$minWidth=0) {
    $watch=[Diagnostics.Stopwatch]::StartNew()
    $shader=if ($Fsr3) {'fsr3-3.1.6'} elseif ($mode) {'lanczosPlus'} else {'lanczos'}
    for ($i=0;$watch.Elapsed.TotalSeconds -lt 40;$i++) {
        $form.BackColor=if ($i%2) {'DarkSeaGreen'} else {'SteelBlue'}
        [Windows.Forms.Application]::DoEvents()
        Start-Sleep -Milliseconds 35
        $s=Send-Command @{command='status'}
        if ($s.state -eq 'error' -or $s.switch_error) {throw ($s | ConvertTo-Json -Compress)}
        if ($s.plus_optimizations -ne $mode -or $s.scale_shader -cne $shader) {continue}
        if ($minWidth -and $s.width -lt $minWidth) {continue}
        if ($paused -and $s.state -eq 'paused' -and $s.manual) {return Get-Sample $stage $s}
        if ($paused -or $s.state -ne 'running' -or $s.generated -lt 1) {continue}
        if ($Fsr3) {
            if ($s.renderer -ne 'dx12' -or $s.recovered -or $s.generation.model -ne 'fsr3' -or
                !$s.fsr3.upscale -or !$s.fsr3.generate -or $s.autotune -or $s.tune_cache_hit) {
                throw ($s | ConvertTo-Json -Compress)
            }
            return Get-Sample $stage $s
        }
        if ($Rife) {
            $g=$s.generation
            # 发布权重的普通图复用 b，Plus 图在 temp 打包。每个位置占 8 字节。
            $expectedBytes=(16 + [int]$mode) * 8 * $g.width * $g.height
            if ($s.renderer -ne $Renderer -or $s.recovered -or $g.model -ne $Rife -or
                $expectedBytes -le 0 -or $g.arena_bytes -ne $expectedBytes) {
                throw ($s | ConvertTo-Json -Compress)
            }
            return Get-Sample $stage $s
        }
        if ($s.renderer -ne $Renderer -or $s.recovered -or $null -eq $s.generation.plus_nodes -or
            ($s.generation.plus_nodes -gt 0) -ne $mode) {throw ($s | ConvertTo-Json -Compress)}
        if ($Autotune -and !$mode -and $s.tune_cache_hit -ne ($stage -like 'restart-*')) {throw "Unexpected cache state $stage"}
        return Get-Sample $stage $s
    }
    throw "$stage timeout $($s | ConvertTo-Json -Compress)"
}
try {
    $null=$engine.Start()
    if ((Read-Answer).event -ne 'ready') {throw 'Handshake failed'}
    $start=@{command='start';renderer=$Renderer;gpu_fallback=$false;hwnd="$($form.Handle)";pid=$PID
        fg=$true;model='flyhighfg2s';fast=$true;internal=1;filter=3;scene=$false;factor=2
        autotune=$Autotune.IsPresent;tune_cache=$cache}
    if ($Rife) {
        $start.fg_engine='rife'
        $start.model=$Rife.ToLowerInvariant()
    } elseif ($Fsr3) {
        $start.fsr3_upscale=$true
        $start.fsr3_generate=$true
    }
    $null=Send-Command @{command='set_plus_optimizations';plus_optimizations=$true} 'engine.inactive'
    $null=Send-Command $start
    Wait-Mode $false 'start'
    $null=Send-Command $start 'engine.active'
    $null=Send-Command @{command='set_plus_optimizations';plus_optimizations='bad'} 'plus_optimizations'
    for ($n=1;$n -le $Cycles;$n++) {
        foreach ($mode in $true,$false) {
            for ($i=0;$i -lt 11;$i++) {Set-Mode ($mode -xor ($i%2 -eq 1))}
            Wait-Mode $mode "burst-$n"
        }
    }
    $null=Send-Command @{command='toggle_pause'}
    Wait-Mode $false 'pause' $true
    Set-Mode $true
    Wait-Mode $true 'pause-switch' $true
    $null=Send-Command @{command='toggle_pause'}
    Wait-Mode $true 'resume'
    $form.WindowState='Minimized'
    [Windows.Forms.Application]::DoEvents()
    Start-Sleep -Milliseconds 300
    Set-Mode $false
    Start-Sleep -Milliseconds 350
    if ((Send-Command @{command='status'}).state -ne 'paused') {throw 'Minimized window did not stay paused'}
    $form.WindowState='Normal'
    Wait-Mode $false 'restore'
    Set-Mode $true
    $last=Wait-Mode $true 'before-resize'
    $last
    $form.ClientSize=[Drawing.Size]::new(640,360)
    Wait-Mode $true 'resize' -minWidth ($last.width+1)
    $form.ClientSize=[Drawing.Size]::new(480,270)
    [Windows.Forms.Application]::DoEvents()
    for ($n=1;$n -le $Cycles;$n++) {
        Set-Mode $true
        $idle=Send-Command @{command='stop'}
        if ($idle.state -ne 'idle') {throw 'Stop lost to switch'}
        Start-Sleep -Milliseconds 250
        Get-Sample "stop-$n" $idle
        if ($n -lt $Cycles) {
            $null=Send-Command $start
            Wait-Mode $false "restart-$n"
        }
    }
    # WGC 关闭后可能还有异步回收。在同一进程里保留空闲样本，便于和最后一次停止比较。
    for ($second=1;$second -le $IdleSeconds;$second++) {
        Start-Sleep -Seconds 1
        [Windows.Forms.Application]::DoEvents()
        if ($second%5 -eq 0 -or $second -eq $IdleSeconds) {Get-Sample "idle-${second}s" $idle}
    }
    $null=Send-Command @{command='shutdown'}
    if (!$engine.WaitForExit(5000) -or $engine.ExitCode) {throw 'Unexpected exit'}
} finally {
    $form.Dispose()
    if ($engine.Id -and !$engine.HasExited) {$engine.Kill()}
    $engine.Dispose()
    if (Test-Path -LiteralPath $cache) {
        Get-ChildItem -LiteralPath $cache -File -Filter 'fh025-*.yml*' | Remove-Item
        Remove-Item -LiteralPath $cache
    }
}
