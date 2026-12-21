param([ValidateSet("Debug","Release")] [string]$Configuration="Debug", [switch]$Desktop, [string]$Model="", [string]$Gpu="", [ValidateRange(0,2)][int]$Transfer=0, [switch]$Full, [switch]$Smart, [switch]$Hdr, [switch]$NoCursor, [string]$ReferenceEngine="", [switch]$Images, [ValidateRange(0,10)][int[]]$ImageCases=(0..10), [ValidateRange(2,4)][int[]]$Motion,
    [ValidateSet("soft","decisive","adaptive","pacer","straight")][string[]]$Scenes,
    [switch]$CursorWarp, [switch]$FocusedRetry, [switch]$FpsOnly,
    [ValidateSet("dx12","dx11-enhanced","dx11","vulkan")][string]$Renderer="dx12", [switch]$PlusOptimizations,
    [switch]$SkipCore, [switch]$Fsr3Upscale, [switch]$CrossGpu,
    [Collections.Concurrent.ConcurrentQueue[string]]$CriticalFailures, [string]$CaseName)
$ErrorActionPreference="Stop"
. "$PSScriptRoot/Acceptance.ps1"
$exe=& "$PSScriptRoot/Product.ps1" $Configuration
$sampler=$exe
if($ReferenceEngine){
    $CriticalFailures=$null
    if ((Get-FileHash -LiteralPath $ReferenceEngine).Hash -ne (Get-Content -Raw "$PSScriptRoot/Parity.json"|ConvertFrom-Json).referenceSha256) { throw "Unexpected reference binary" }
    $exe=$ReferenceEngine
}elseif (!$FocusedRetry -and !$SkipCore){
    $test=Start-Process $exe -ArgumentList "--self-test" -WindowStyle Hidden -PassThru -Wait
    if ($test.ExitCode) {
        Add-EngineFailure $CriticalFailures "$CaseName self-test" $test $false
        throw "Core test failed $($test.ExitCode)"
    }
}

# A synthetic, animated window owned by this test. Never select a user's window.
Add-Type -AssemblyName System.Windows.Forms
if (!('CursorTarget' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class CursorTarget {
    [DllImport("user32")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr dpi);
    [DllImport("user32")] static extern bool SetWindowPos(IntPtr h,IntPtr z,int x,int y,int w,int height,int flags);
    [DllImport("user32")] static extern IntPtr WindowFromPoint(long p);
    public static bool Place(IntPtr h,int x,int y,int dx,int dy) {
        SetWindowPos(h,(IntPtr)(-1),x-dx,y-dy,0,0,0x11);
        return WindowFromPoint(((long)y<<32)|(uint)x)==h;
    }
}
'@
}
# 固定测试图使用物理像素。两端都要在创建窗口前关闭 DPI 虚拟化。
$oldDpi=[CursorTarget]::SetThreadDpiAwarenessContext(-4)
if ($Desktop -or $Full) { & "$PSScriptRoot/Ui.ps1" -ControlsOnly }
$form=[Windows.Forms.Form]::new()
$form.Text="ChihayaScaling capture test"
$form.StartPosition="CenterScreen"
$form.ClientSize=[Drawing.Size]::new(480,270)
$form.BackColor=[Drawing.Color]::MidnightBlue
$box=[Windows.Forms.Panel]::new()
$box.BackColor=[Drawing.Color]::Orange
$box.Size=[Drawing.Size]::new(72,72)
$form.Controls.Add($box)
if ($CursorWarp) {
    . "$PSScriptRoot/Images.ps1"
    if (!('CursorProbe' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class CursorProbe {
    [DllImport("user32.dll")] static extern bool GetCursorInfo([In,Out]int[] data);
    [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(long p);
    public static string Inspect() {
        var data=new int[]{24,0,0,0,0,0};
        GetCursorInfo(data);
        var hit=WindowFromPoint(((long)data[5]<<32)|(uint)data[4]);
        return $"flags={data[1]}, position={data[4]},{data[5]}, hit={hit}";
    }
}
'@
    }
    $form.FormBorderStyle="None"
    $form.StartPosition="Manual"
    $form.Location=[Drawing.Point]::new(16,16)
    $form.TopMost=$true
    $form.Cursor=[Windows.Forms.Cursors]::Arrow
}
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

$transport=@{pending=$false}
function Read-EngineLine {
    $transport.pending=$true
    $line=$p.StandardOutput.ReadLineAsync()
    if (!$line.Wait(10000) -or !$line.Result) {
        throw "Engine timed out or quit"
    }
    $transport.pending=$false
    return $line.Result | ConvertFrom-Json
}
function Invoke-EngineRequest($request) {
    if (!$ReferenceEngine -and $request.command -eq 'start') {
        $request.renderer=$Renderer
        $request.plus_optimizations=$PlusOptimizations.IsPresent
        $request.gpu_fallback=$false
        if ($Fsr3Upscale) { $request.fsr3_upscale=$true }
        if ($Model -eq 'fsr3') { $request.fsr3_generate=$true }
    }
    $json=$request | ConvertTo-Json -Compress
    $transport.pending=$true
    $p.StandardInput.WriteLine($json)
    $reply=Read-EngineLine
    if (!$reply.ok) { throw $reply.error.message }
    if (!$ReferenceEngine -and $reply.result.state -eq 'running' -and
        ($reply.result.renderer -ne $Renderer -or $reply.result.recovered)) { throw "Unexpected renderer or fallback" }
    if (!$ReferenceEngine -and $reply.result.state -eq 'running') {
        if ($Gpu.StartsWith('luid:') -and $reply.result.gpu_id -ne $Gpu) {
            throw "Unexpected GPU $($reply.result.gpu_id), requested $Gpu"
        }
        if ($reply.result.plus_optimizations -ne $PlusOptimizations.IsPresent) {throw "Unexpected Plus mode"}
        if ($Fsr3Upscale -and $reply.result.scale_shader -ne 'fsr3-3.1.6') {throw 'Unexpected FSR upscaler'}
        if ($Model -eq 'fsr3' -and !$reply.result.fsr3.generate) {throw 'Unexpected FSR generation'}
        if ($reply.result.filter -eq 3) {
            $shader=if ($PlusOptimizations) {'lanczosPlus'} else {'lanczos'}
            if ($reply.result.scale_shader -cne $shader) {throw 'Unexpected Lanczos shader'}
        }
        $compute=if ($Renderer -eq 'vulkan') {'Vulkan'} elseif ($Renderer -eq 'dx12') {'D3D12'} else {'D3D11'}
        $present=if ($Renderer -eq 'vulkan') {'Vulkan'} elseif ($Renderer -eq 'dx11') {'D3D11'} else {'D3D12'}
        if ($reply.result.compute_api -ne $compute -or $reply.result.present_api -ne $present) {throw "Unexpected API path"}
    }
    return $reply.result
}
function Wait-EngineState($expected,$width=0) {
    $timeout=if ($ReferenceEngine -and $Model -and $expected -eq "running") {240} elseif ($Model) {30} else {8}
    $timer=[Diagnostics.Stopwatch]::StartNew()
    for ($i=0;$timer.Elapsed.TotalSeconds -lt $timeout;$i++) {
        if (($Desktop -or $Full) -and $i%30 -eq 0 -and [ChihayaControls]::GetForegroundWindow() -ne $form.Handle) {
            $form.Activate()
            if (![ChihayaControls]::SetForegroundWindow($form.Handle)) {
                $form.BringToFront()
                try { [ChihayaControls]::FocusTestWindow($form.Handle) }
                catch { if ($timer.Elapsed.TotalSeconds -gt 5) {throw} }
            }
        }
        if ($Motion -or $Scenes) { $form.BackgroundImage=$patterns[$i%2] } elseif (!$Images) { $box.Left=($i*7)%360 }
        [Windows.Forms.Application]::DoEvents()
        if ($Motion -or $Scenes) { Start-Sleep -Milliseconds 66 } else { Start-Sleep -Milliseconds 32 }
        if ($i%3) { continue }
        $s=Invoke-EngineRequest @{command="status"}
        if ($s.state -eq "error") { throw ($s | ConvertTo-Json -Compress) }
        $ready=if ($Images) {$s.frames -ge 1} else {$s.frames -gt 1 -and (!$Model -or $s.generated -gt 0)}
        # The engine initially reports zero until its first half-second FPS sample.
        if ($FpsOnly -and $timer.Elapsed.TotalSeconds -lt 2) { $ready=$false }
        if (!$Images -and !$Model -and $expected -eq 'running' -and $timer.Elapsed.TotalSeconds -lt 1) { $ready=$false }
        if ($independent -and !$CursorWarp -and !$s.cursor_draws) {
            $ready=$false
            $pt=[Windows.Forms.Cursor]::Position
            $null=[CursorTarget]::Place($form.Handle,$pt.X,$pt.Y,240,135)
        }
        if ($s.state -eq $expected -and (!$width -or $s.width -ge $width) -and ($expected -ne "running" -or $ready)) {
            if (!$ReferenceEngine -and $expected -eq "running" -and $Smart -and (!$s.smart -or $s.pair_ms -le 0 -or $s.mid_ms -le 0)) { continue }
            $expectCross=$CrossGpu -or ($Gpu -and !$Gpu.StartsWith('luid:'))
            if (!$ReferenceEngine -and !$Images -and $expected -eq "running" -and $expectCross -and
                (!$s.cross_gpu -or $s.recovered -or ($Transfer -eq 2 -and $s.transfer -ne "d3d12"))) {
                throw "Requested cross-GPU path was not used"
            }
            $s | ConvertTo-Json -Compress
            return
        }
    }
    throw "Expected $expected, got $($s | ConvertTo-Json -Compress)"
}
$started=$false
$placedCursor=$null
try {
    if($Desktop -or $Full){
        $form.TopMost=$true
        $form.StartPosition='Manual'
        $form.Location=[Drawing.Point]::new(32,32)
    }
    if ($FpsOnly) {
        $form.StartPosition="Manual"
        $form.Location=[Drawing.Point]::new(32,32)
    }
    $independent=!$Desktop -and !$NoCursor -and !$Images -and !$Motion -and !$Scenes
    if ($independent -and !$CursorWarp) {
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
    if ($CursorWarp) {
        $null=Invoke-EngineRequest @{command="start";hwnd=$target.hwnd;pid=$PID;filter=1;ratio=1;osd=0
            independent=$true;cursor=$false;warp=$true;fg=$true;model=$Model;fast=$true;internal=1;factor=2}
        $state=Wait-EngineState "running" 480 | ConvertFrom-Json
        if ($state.generation.model -ne $Model -or $state.output_scale -ne 1) {throw 'Unexpected cursor test route'}
        # Measure the leading white edge of the pointer on a dark background at two positions.
        # 屏幕边缘会有任务栏等覆盖层。只在自己的窗口内采样，用户移动后不再抢回光标。
        $savedCursor=[Windows.Forms.Cursor]::Position
            $points=foreach ($fraction in 0.15,0.85) {
                $x=[int]($form.ClientSize.Width*$fraction)
                $pt=$form.PointToScreen([Drawing.Point]::new($x,135))
                if ($placedCursor -and $placedCursor -ne [Windows.Forms.Cursor]::Position) {throw 'Cursor moved during sampling'}
                if (![CursorTarget]::Place($form.Handle,$pt.X,$pt.Y,$x,135)) {throw 'Cursor test window is obscured'}
                [Windows.Forms.Cursor]::Position=$pt
                $placedCursor=$pt
                $frame=$null
                $before=$state.cursor_draws
                for ($i=0;$i -lt 90;$i++) {
                    $hit=[CursorTarget]::Place($form.Handle,$pt.X,$pt.Y,$x,135)
                    $box.Left=($i*11)%360
                    [Windows.Forms.Application]::DoEvents()
                    Start-Sleep -Milliseconds 65
                    $state=Invoke-EngineRequest @{command="status"}
                    if ($hit -and $pt -eq [Windows.Forms.Cursor]::Position) {
                        if ($state.cursor_draws -le $before+2) {continue}
                        $sample=Read-Preview $p.Id
                        if ($pt -eq [Windows.Forms.Cursor]::Position) { $frame=$sample; break }
                    }
                    if ($pt -ne [Windows.Forms.Cursor]::Position) {throw 'Cursor moved during sampling'}
                    $before=$state.cursor_draws
                }
                if (!$frame) {throw "No stable cursor sample ($before -> $($state.cursor_draws)), $([CursorProbe]::Inspect()), target=$($form.Handle), $($form.Bounds)"}
                $cx=[int]($frame.w/2+($fraction-0.5)*$state.width/0.97)
                $cy=[int]($frame.h/2)
                $first=100
                for ($j=$cy-8;$j -lt $cy+40;$j++) {
                    for ($k=$cx-16;$k -lt $cx+24;$k++) {
                        $b=8+3*($j*$frame.w+$k)
                        if ($frame.bytes[$b] -gt 180 -and $frame.bytes[$b+1] -gt 180 -and $frame.bytes[$b+2] -gt 180) {
                            $first=[math]::Min($first,($k-$cx))
                        }
                    }
                }
                if ($first -eq 100) {throw 'No cursor pixels in preview'}
                $first+$cx
            }
            @{points=$points;width=$state.width;generated=$state.generated;draws=$state.cursor_draws}
        $null=Invoke-EngineRequest @{command="stop"}
    } elseif ($Scenes) {
        Invoke-SceneTests
    } elseif ($Motion) {
        Invoke-MotionTests
    } elseif ($Images) {
        Invoke-ImageTests
    } else {
        $null=Invoke-EngineRequest @{command="start";hwnd=$target.hwnd;pid=$PID;dxgi=$Desktop.IsPresent;filter=4;osd=2;gpu=$Gpu;capture_gpu=1;transfer=$Transfer;gpu_fallback=$false;independent=(!$Desktop -and !$NoCursor);hdr=$Hdr.IsPresent;fg=[bool]$Model;model=$Model;smart=$Smart.IsPresent;full=$Full.IsPresent}
        Wait-EngineState "running" 480
        if (!$FpsOnly) {
        $null=Invoke-EngineRequest @{command="toggle_pause"}
        Wait-EngineState "paused"
        $null=Invoke-EngineRequest @{command="toggle_pause"}
        Wait-EngineState "running" 480
        $form.ClientSize=[Drawing.Size]::new(640,360)
        Wait-EngineState "running" 640
        }
        if ((Invoke-EngineRequest @{command="stop"}).state -ne "idle") { throw "Stop failed" }
    }
    $null=Invoke-EngineRequest @{command="shutdown"}
    $transport.pending=$true
    if (!$p.WaitForExit(10000)) {
        throw "Engine shutdown timed out"
    }
    if ($p.ExitCode) {
        throw "Engine exited with code $($p.ExitCode)"
    }
} catch {
    if ($started) {
        Add-EngineFailure $CriticalFailures $CaseName $p $transport.pending
    }
    throw
} finally {
    if ($placedCursor -and [Windows.Forms.Cursor]::Position -eq $placedCursor) { [Windows.Forms.Cursor]::Position=$savedCursor }
    if ($Motion -or $Scenes) { foreach ($bmp in $patterns) { $bmp.Dispose() } }
    if ($Images) { $form.BackgroundImage.Dispose() }
    $form.Dispose()
    if ($oldDpi) { $null=[CursorTarget]::SetThreadDpiAwarenessContext($oldDpi) }
    if ($started -and !$p.HasExited) {
        try {
            $p.StandardInput.Close()
        } catch {
            Add-EngineFailure $CriticalFailures $CaseName $p $true
        }
        if (!$p.WaitForExit(5000)) { $p.Kill() }
    }
    if ($started -and $log -and $log.Wait(2000) -and $log.Result) { Write-Verbose $log.Result }
    $p.Dispose()
}
