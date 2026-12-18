param([ValidateSet("Debug","Release")] [string]$Configuration="Debug", [switch]$Desktop, [string]$Model="", [string]$Gpu="", [ValidateRange(0,2)][int]$Transfer=0, [switch]$Full, [switch]$Smart, [switch]$Hdr, [switch]$NoCursor, [string]$ReferenceEngine="", [switch]$Images, [ValidateRange(0,10)][int[]]$ImageCases=(0..10), [ValidateRange(2,4)][int[]]$Motion,
    [ValidateSet("soft","decisive","adaptive","pacer","straight")][string[]]$Scenes,
    [ValidateSet("dx12","dx11-enhanced","dx11","vulkan")][string]$Renderer="dx12", [switch]$PlusOptimizations,
    [switch]$SkipCore)
$ErrorActionPreference="Stop"
$exe=& "$PSScriptRoot/Product.ps1" $Configuration
$sampler=$exe
if($ReferenceEngine){
    if ((Get-FileHash -LiteralPath $ReferenceEngine).Hash -ne (Get-Content -Raw "$PSScriptRoot/Parity.json"|ConvertFrom-Json).referenceSha256) { throw "Unexpected reference binary" }
    $exe=$ReferenceEngine
}elseif (!$SkipCore){
    $test=Start-Process $exe -ArgumentList "--self-test" -WindowStyle Hidden -PassThru -Wait
    if ($test.ExitCode) { throw "Core test failed $($test.ExitCode)" }
}

# A synthetic, animated window owned by this test. Never select a user's window.
Add-Type -AssemblyName System.Windows.Forms
$form=[Windows.Forms.Form]::new()
$form.Text="ChihayaScaling capture test"
$form.StartPosition="CenterScreen"
$form.ClientSize=[Drawing.Size]::new(480,270)
$form.BackColor=[Drawing.Color]::MidnightBlue
$box=[Windows.Forms.Panel]::new()
$box.BackColor=[Drawing.Color]::Orange
$box.Size=[Drawing.Size]::new(72,72)
$form.Controls.Add($box)
if ($Motion -or $Scenes) {
    if (!$Model -or $Images -or $Desktop -or $Full) { throw "Motion needs a model and WGC preview" }
    . "$PSScriptRoot/Motion.ps1"
    if ($Scenes) { . "$PSScriptRoot/Scenes.ps1" }
    # Swap complete bitmaps without presenting the form's erase pass.
    $form.GetType().GetProperty("DoubleBuffered",[Reflection.BindingFlags]"Instance,NonPublic").SetValue($form,$true)
    $form.BackgroundImageLayout="None"
    $form.FormBorderStyle="None"
    $form.ClientSize=[Drawing.Size]::new(256,160)
    $box.Visible=$false
    $patterns=@(New-MotionPattern 88; New-MotionPattern 104)
    $form.BackgroundImage=$patterns[0]
}
if ($Images) {
    . "$PSScriptRoot/Images.ps1"
    $form.FormBorderStyle="None"
    $form.ClientSize=[Drawing.Size]::new(400,180)
    # Keep the input outside the centered preview. Avoid compositor occlusion
    # and keep the test pattern active while the sampler is reading the output.
    $form.StartPosition="Manual"
    $workArea=[Windows.Forms.Screen]::PrimaryScreen.WorkingArea
    $form.Location=[Drawing.Point]::new(($workArea.Right-400),($workArea.Bottom-180))
    $form.BackgroundImage=New-TestPattern
    $box.Visible=$false
}
$p=[Diagnostics.Process]::new()
$p.StartInfo.FileName=$exe
if (!$ReferenceEngine) { $p.StartInfo.Arguments="--engine" }
$p.StartInfo.UseShellExecute=$false
$p.StartInfo.CreateNoWindow=$true
$p.StartInfo.RedirectStandardInput=$true
$p.StartInfo.RedirectStandardOutput=$true
$p.StartInfo.RedirectStandardError=$true
$p.StartInfo.StandardOutputEncoding=[Text.Encoding]::UTF8

function Read-EngineLine {
    $line=$p.StandardOutput.ReadLineAsync()
    if (!$line.Wait(10000) -or !$line.Result) { throw "Engine timed out or quit" }
    return $line.Result | ConvertFrom-Json
}
function Invoke-EngineRequest($request) {
    if (!$ReferenceEngine -and $request.command -eq 'start') {
        $request.renderer=$Renderer
        $request.plus_optimizations=$PlusOptimizations.IsPresent
        $request.gpu_fallback=$false
    }
    $p.StandardInput.WriteLine(($request | ConvertTo-Json -Compress))
    $reply=Read-EngineLine
    if (!$reply.ok) { throw $reply.error.message }
    if (!$ReferenceEngine -and $reply.result.state -eq 'running' -and
        ($reply.result.renderer -ne $Renderer -or $reply.result.recovered)) { throw "Unexpected renderer or fallback" }
    if (!$ReferenceEngine -and $reply.result.state -eq 'running') {
        if ($reply.result.plus_optimizations -ne $PlusOptimizations.IsPresent) {throw "Unexpected Plus mode"}
        if ($reply.result.filter -eq 3) {
            $shader=if ($PlusOptimizations) {'lanczosPlus'} else {'lanczos'}
            if ($reply.result.scale_shader -cne $shader) {throw 'Unexpected Lanczos shader'}
        }
        $compute=if ($Renderer -eq 'dx12') {'D3D12'} else {'D3D11'}
        $present=if ($Renderer -eq 'vulkan') {'Vulkan'} elseif ($Renderer -eq 'dx11') {'D3D11'} else {'D3D12'}
        if ($reply.result.compute_api -ne $compute -or $reply.result.present_api -ne $present) {throw "Unexpected API path"}
    }
    return $reply.result
}
function Wait-EngineState($expected,$width=0) {
    $timeout=if ($ReferenceEngine -and $Model -and $expected -eq "running") {240} elseif ($Model) {30} else {8}
    $timer=[Diagnostics.Stopwatch]::StartNew()
    for ($i=0;$timer.Elapsed.TotalSeconds -lt $timeout;$i++) {
        if ($Motion -or $Scenes) { $form.BackgroundImage=$patterns[$i%2] } elseif (!$Images) { $box.Left=($i*7)%360 }
        [Windows.Forms.Application]::DoEvents()
        if ($Motion -or $Scenes) { Start-Sleep -Milliseconds 66 } else { Start-Sleep -Milliseconds 32 }
        if ($i%3) { continue }
        $s=Invoke-EngineRequest @{command="status"}
        if ($s.state -eq "error") { throw ($s | ConvertTo-Json -Compress) }
        $ready=if ($Images) {$s.frames -ge 1} else {$s.frames -gt 1 -and (!$Model -or $s.generated -gt 0)}
        if ($s.state -eq $expected -and (!$width -or $s.width -ge $width) -and ($expected -ne "running" -or $ready)) {
            if (!$ReferenceEngine -and $expected -eq "running" -and $Smart -and (!$s.smart -or $s.pair_ms -le 0 -or $s.mid_ms -le 0)) { continue }
            if (!$ReferenceEngine -and !$Images -and $expected -eq "running" -and $Gpu -and (!$s.cross_gpu -or $s.recovered -or ($Transfer -eq 2 -and $s.transfer -ne "d3d12"))) { throw "Requested cross-GPU path was not used" }
            $s | ConvertTo-Json -Compress
            return
        }
    }
    throw "Expected $expected, got $($s | ConvertTo-Json -Compress)"
}
$started=$false
try {
    if($Desktop){$form.TopMost=$true}
    if (!$Desktop -and !$NoCursor -and !$Images -and !$Motion -and !$Scenes) {
        # Put the synthetic target under the pointer without moving the user's cursor.
        $pt=[Windows.Forms.Cursor]::Position
        $form.StartPosition="Manual"
        $form.Location=[Drawing.Point]::new(($pt.X-240),($pt.Y-135))
        $form.TopMost=$true
    }
    $form.Show()
    $form.Activate()
    [Windows.Forms.Application]::DoEvents()
    $started=$p.Start()
    $log=$p.StandardError.ReadToEndAsync()
    if ((Read-EngineLine).event -ne "ready") { throw "Missing handshake" }
    $target=(Invoke-EngineRequest @{command="list_windows"}).windows | Where-Object { $_.hwnd -eq "$($form.Handle)" -and $_.pid -eq $PID }
    if (!$target) { throw "Missing test window" }
    if ($Scenes) {
        Invoke-SceneTests
    } elseif ($Motion) {
        Invoke-MotionTests
    } elseif ($Images) {
        Invoke-ImageTests
    } else {
        $null=Invoke-EngineRequest @{command="start";hwnd=$target.hwnd;pid=$PID;dxgi=$Desktop.IsPresent;filter=4;osd=2;gpu=$Gpu;capture_gpu=1;transfer=$Transfer;gpu_fallback=$false;independent=(!$Desktop -and !$NoCursor);hdr=$Hdr.IsPresent;fg=[bool]$Model;model=$Model;smart=$Smart.IsPresent;full=$Full.IsPresent}
        Wait-EngineState "running" 480
        $null=Invoke-EngineRequest @{command="toggle_pause"}
        Wait-EngineState "paused"
        $null=Invoke-EngineRequest @{command="toggle_pause"}
        Wait-EngineState "running" 480
        $form.ClientSize=[Drawing.Size]::new(640,360)
        Wait-EngineState "running" 640
        if ((Invoke-EngineRequest @{command="stop"}).state -ne "idle") { throw "Stop failed" }
    }
    $null=Invoke-EngineRequest @{command="shutdown"}
    if (!$p.WaitForExit(10000)) { throw "Engine shutdown timed out" }
    if ($p.ExitCode) { throw "Engine exited with code $($p.ExitCode)" }
} finally {
    if ($Motion -or $Scenes) { foreach ($bmp in $patterns) { $bmp.Dispose() } }
    if ($Images) { $form.BackgroundImage.Dispose() }
    $form.Dispose()
    if ($started -and !$p.HasExited) {
        $p.StandardInput.Close()
        if (!$p.WaitForExit(5000)) { $p.Kill() }
    }
    if ($started -and $log -and $log.Wait(2000) -and $log.Result) { Write-Verbose $log.Result }
    $p.Dispose()
}
