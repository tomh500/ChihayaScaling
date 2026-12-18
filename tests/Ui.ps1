#requires -Version 7.4
param([ValidateSet("Debug","Release")] [string]$Configuration="Release",
    [ValidateSet("dx12","dx11-enhanced","dx11")][string]$Renderer="dx12")
$ErrorActionPreference="Stop"
Add-Type -AssemblyName System.Windows.Forms
if (!("ChihayaControls" -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ChihayaControls {
    [StructLayout(LayoutKind.Sequential)] struct Point { public int x,y; }
    [StructLayout(LayoutKind.Sequential)] struct Rect { public int x,y,r,b; }
    [DllImport("user32")] static extern bool GetClientRect(IntPtr h,out Rect r);
    [DllImport("user32")] static extern bool ClientToScreen(IntPtr h,ref Point p);
    [DllImport("user32")] static extern bool GetCursorPos(out Point p);
    [DllImport("user32")] static extern bool SetCursorPos(int x,int y);
    [DllImport("user32")] static extern bool RedrawWindow(IntPtr h,IntPtr rect,IntPtr region,uint flags);
    [DllImport("user32")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32")] static extern IntPtr ChildWindowFromPointEx(IntPtr h,Point p,int flags);
    [DllImport("user32")] static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32")] static extern IntPtr SendMessageW(IntPtr h,int m,int w,int l);
    [DllImport("user32",CharSet=CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h,int m,int w,string text);
    [DllImport("user32")] static extern bool RegisterHotKey(IntPtr h,int id,int mods,int vk);
    [DllImport("user32")] static extern bool UnregisterHotKey(IntPtr h,int id);
    [DllImport("user32",CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent,IntPtr after,string cls,string title);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h,out uint pid);
    [DllImport("user32")] static extern bool PostMessageW(IntPtr h,int m,int w,int l);
    public static void CloseMain(uint pid,string title) {
        // The preview can precede the control window in Z order.
        IntPtr h=IntPtr.Zero;
        while ((h=FindWindowEx(IntPtr.Zero,h,null,title))!=IntPtr.Zero) {
            GetWindowThreadProcessId(h,out uint owner);
            if(owner==pid) { PostMessageW(h,16,0,0); return; }
        }
    }
    static IntPtr window,parent,options;
    static double scale;
    public static void Attach(IntPtr h) {
        parent=window=h;
        GetClientRect(h,out var bounds);
        scale=bounds.r/1000.0;
        if(scale<=0) throw new Exception("Missing UI window");
        options=at(280,190);
    }
    public static void MainPanel(){window=parent;}
    public static void Options(int lines) {
        window=options;
        SendMessageW(window,277,6,0);
        for(int i=0;i<lines;i++) SendMessageW(window,277,1,0);
    }
    static int px(int x) => (int)Math.Round(x*scale);
    static IntPtr at(int x,int y) {
        IntPtr h=ChildWindowFromPointEx(window,new Point{x=px(x),y=px(y)},1);
        if(h==window || h==IntPtr.Zero) throw new Exception($"Missing widget {x},{y}");
        return h;
    }
    static IntPtr active(int x,int y) {
        var h=at(x,y);
        if(!IsWindowEnabled(h)) throw new Exception($"Disabled widget {x},{y}");
        return h;
    }
    public static bool Enabled(int x,int y) => IsWindowEnabled(at(x,y));
    public static void Click(int x,int y) => SendMessageW(active(x,y),0xf5,0,0);
    public static void Text(int x,int y,string text) => SendMessageW(active(x,y),12,0,text);
    public static int Index(int x,int y) => (int)SendMessageW(at(x,y),0x147,0,0);
    public static void Select(int x,int y,int index) {
        var h=active(x,y);
        void key(int k){SendMessageW(h,256,k,0);SendMessageW(h,257,k,0);}
        key(36);
        for(int i=0;i<index;i++) key(40);
        if(Index(x,y)!=index) throw new Exception($"Unexpected selection at {x},{y}");
    }
    public static bool Available(int vk) {
        if(!RegisterHotKey(IntPtr.Zero,0x531,0,vk)) return false;
        UnregisterHotKey(IntPtr.Zero,0x531);
        return true;
    }
    // Deliver the native notification only to the test instance. Registration
    // is checked separately against the OS, without pressing global keys.
    public static void Notify(int action,int vk) => SendMessageW(window,0x312,0x4651+action,vk<<16);
    public static void Region() {
        var old=SetThreadDpiAwarenessContext((IntPtr)(-4));
        GetCursorPos(out var pt);
        try {
            GetClientRect(window,out var b);
            var end=new Point{x=px(480),y=px(351)};
            ClientToScreen(window,ref end);
            SetCursorPos(end.x,end.y);
            // The actual canvas reads the cursor on its next paint.
            SendMessageW(window,513,1,px(360) | (px(270)<<16));
            RedrawWindow(window,IntPtr.Zero,IntPtr.Zero,0x101);
            SendMessageW(window,514,0,px(480) | (px(351)<<16));
        } finally {
            SetCursorPos(pt.x,pt.y);
            SetThreadDpiAwarenessContext(old);
        }
    }
}
'@
}
$root=[IO.Directory]::CreateTempSubdirectory("ChihayaUi-")
$form=[Windows.Forms.Form]::new()
$form.Text="ChihayaScaling UI test"
$form.FormBorderStyle="None"
$form.ClientSize=[Drawing.Size]::new(320,180)
$form.BackColor=[Drawing.Color]::MidnightBlue
$block=[Windows.Forms.Panel]::new()
$block.Size=[Drawing.Size]::new(48,48)
$block.BackColor=[Drawing.Color]::Orange
$form.Controls.Add($block)
$result=[ordered]@{}
$evidence=[ordered]@{}
function Wait-UiEvent([scriptblock]$Accept,[string]$Name) {
    Write-Verbose "Waiting for $Name"
    $watch=[Diagnostics.Stopwatch]::StartNew()
    while ($watch.Elapsed.TotalSeconds -lt 20) {
        $line=$process.StandardOutput.ReadLineAsync()
        while (!$line.Wait(20)) {
            $block.Left=($block.Left+13)%260
            [Windows.Forms.Application]::DoEvents()
            if ($watch.Elapsed.TotalSeconds -gt 20) {throw "Timeout reading $Name"}
        }
        if (!$line.Result) {throw "UI exited during $Name"}
        $event=$line.Result | ConvertFrom-Json -AsHashtable
        if ($event.state -eq "error") {throw "Engine error during $Name $($event.message)"}
        if (& $Accept $event) {return $event}
    }
    throw "Timeout waiting for $Name"
}
function Start-TestUi {
    $p=[Diagnostics.Process]::new()
    $p.StartInfo.FileName=& "$PSScriptRoot/Product.ps1" $Configuration
    $p.StartInfo.Arguments="--ui-probe"
    $p.StartInfo.WorkingDirectory=$root.FullName
    $p.StartInfo.UseShellExecute=$false
    $p.StartInfo.RedirectStandardInput=$p.StartInfo.RedirectStandardOutput=$true
    $p.StartInfo.StandardOutputEncoding=[Text.Encoding]::UTF8
    $null=$p.Start()
    $p.StandardInput.WriteLine($PID)
    $p.StandardInput.Close()
    return $p
}
function Stop-TestUi {
    if (!$process) {return}
    if (!$process.HasExited) {
        # Keep the status pipe drained until the UI thread processes WM_CLOSE.
        $drain=$process.StandardOutput.ReadToEndAsync()
        [ChihayaControls]::CloseMain($process.Id,[IO.Path]::GetFileNameWithoutExtension($process.StartInfo.FileName))
        if (!$process.WaitForExit(4000)) {
            $process.Refresh()
            $evidence.closeError="UI did not close ($($process.MainWindowTitle))"
            $process.Kill()
            $process.WaitForExit()
            $process.Dispose()
            return
        }
    }
    if ($process.ExitCode) {$evidence.closeError="UI exited with $($process.ExitCode)"}
    $process.Dispose()
}
try {
    $form.Show()
    [Windows.Forms.Application]::DoEvents()
    $process=Start-TestUi
    $null=Wait-UiEvent {param($s) $s.state -eq "idle"} "startup"
    $process.Refresh()
    [ChihayaControls]::Attach($process.MainWindowHandle)
    [ChihayaControls]::Select(889,70,1)
    [ChihayaControls]::Options(31)
    [ChihayaControls]::Select(100,162,2)
    $null=Wait-UiEvent {param($s) $s.saved.Ratio -eq 2} "unbound autosave"
    [ChihayaControls]::Select(100,162,3)
    Stop-TestUi
    $process=Start-TestUi
    $initial=Wait-UiEvent {param($s) $s.state -eq "idle"} "restart"
    $process.Refresh()
    [ChihayaControls]::Attach($process.MainWindowHandle)
    $evidence.language=(Get-Content -Raw "$root/settings.yml") -match 'en-US' -and [ChihayaControls]::Index(889,70) -eq 1
    [ChihayaControls]::Options(31)
    $evidence.defaultYaml=(Test-Path "$root/Profiles/default.yml") -and !$initial.saved.Executable -and
        $initial.saved.Ratio -eq 3 -and [ChihayaControls]::Index(100,162) -eq 3
    [ChihayaControls]::MainPanel()
    $disabled=![ChihayaControls]::Enabled(880,640)
    [ChihayaControls]::Select(340,70,1)
    $selected=[ChihayaControls]::Enabled(880,640)
    [ChihayaControls]::Options(0)
    [ChihayaControls]::Click(260,80) # Balanced
    [ChihayaControls]::Options(31)
    [ChihayaControls]::Select(110,34,0) # preview
    [ChihayaControls]::MainPanel()
    [ChihayaControls]::Click(440,120)
    [ChihayaControls]::Select(360,246,@("dx12","dx11-enhanced","dx11").IndexOf($Renderer))
    [ChihayaControls]::Click(310,120)
    [ChihayaControls]::Options(50)
    [ChihayaControls]::Select(430,70,3)
    [ChihayaControls]::Select(430,134,2)
    $route=![ChihayaControls]::Enabled(430,198) -and ![ChihayaControls]::Enabled(430,262)
    [ChihayaControls]::Select(430,134,0)
    $route=$route -and ([ChihayaControls]::Enabled(430,198) -eq ($Renderer -ne "dx11")) -and
        [ChihayaControls]::Enabled(430,262)
    [ChihayaControls]::Options(15)
    [ChihayaControls]::Click(100,270)
    [ChihayaControls]::Options(42)
    [ChihayaControls]::Click(100,198)
    [ChihayaControls]::MainPanel()
    [ChihayaControls]::Region()
    [ChihayaControls]::Click(310,120)
    [ChihayaControls]::Options(15)
    [ChihayaControls]::Click(100,270)
    [ChihayaControls]::Options(70)
    [ChihayaControls]::Select(430,164,1)
    $free=[ChihayaControls]::Available(134) -and [ChihayaControls]::Available(135)
    if ($free) {
        [ChihayaControls]::Text(215,185,"F23")
        [ChihayaControls]::Text(215,227,"F24")
        [ChihayaControls]::Click(85,185)
        [ChihayaControls]::Click(85,227)
    }
    [ChihayaControls]::MainPanel()
    [ChihayaControls]::Click(84,170)
    $saved=(Wait-UiEvent {param($s) $s.saved.Executable} "saved game YAML").saved
    [ChihayaControls]::Click(880,640)
    $launch=Wait-UiEvent {param($s) $s.request} "start"
    $r=$launch.request
    $evidence.launch=$launch
    $result['target-selection']=$disabled -and $selected -and $r.pid -eq $PID -and $r.hwnd -eq "$($form.Handle)"
    $result['preset-to-engine']=$r.model -eq "flyhighfg2s" -and $r.fast -and $r.target -eq 120 -and
        $r.internal -eq 480 -and $r.queue -eq 3 -and $r.filter -eq 0 -and $r.strength -eq 0.85
    $live=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.frames -gt 1} "live"
    $evidence.live=$live
    $result['gpu-selection']=$route -and $r.gpu -eq $saved.GpuId -and $r.gpu -match '^[0-9a-f]+:[0-9a-f]+$' -and
        !$live.gpu_fallback -and !$live.recovered -and $live.gpu -and $live.renderer -eq $Renderer
    $result['hud-region-to-engine']=$live.regions -eq 1 -and $r.regions.Count -eq 1 -and
        ($r.regions[0] -join ',') -eq '2500,2000,5000,5000'
    [ChihayaControls]::Click(760,640)
    $paused=Wait-UiEvent {param($s) $s.state -eq "paused" -and $s.manual} "pause"
    [ChihayaControls]::Click(760,640)
    $resumed=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.frames -gt $paused.frames} "resume"
    $result['pause-resume']=$resumed.frames -gt $paused.frames
    $evidence.pauseFrames=@($paused.frames,$resumed.frames)
    if ($free) {
        $registered=$launch.registered -eq 6 -and ![ChihayaControls]::Available(134) -and ![ChihayaControls]::Available(135)
        [ChihayaControls]::Notify(1,134)
        $null=Wait-UiEvent {param($s) $s.state -eq "paused" -and $s.manual} "hotkey pause"
        [ChihayaControls]::Notify(1,134)
        $null=Wait-UiEvent {param($s) $s.state -eq "running"} "hotkey resume"
        $result['global-hotkey']=$registered
        [ChihayaControls]::Notify(2,135)
        $null=Wait-UiEvent {param($s) $s.hidden} "hide OSD"
        [ChihayaControls]::Notify(2,135)
        $null=Wait-UiEvent {param($s) !$s.hidden} "show OSD"
        $result['osd-toggle']=$registered -and $r.osd -eq 1 -and !$live.hidden
    }
    [ChihayaControls]::Click(880,640)
    $null=Wait-UiEvent {param($s) $s.state -eq "idle" -and !$s.active} "stop"
    $result['start-stop']=$live.active -and $live.generated -gt 0 -and [ChihayaControls]::Enabled(880,640)
    [ChihayaControls]::Click(62,212)
    [ChihayaControls]::Click(85,537)
    $bound=(Wait-UiEvent {param($s) $s.saved.AutoStart} "saved binding").saved
    Stop-TestUi
    $process=Start-TestUi
    $again=Wait-UiEvent {param($s) $s.request} "automatic launch"
    $liveAgain=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.frames -gt 1} "automatic capture"
    $evidence.reload=$again
    $result['autostart-binding']=$bound.AutoStart -and $bound.Executable -eq [Environment]::ProcessPath -and
        $again.request.hwnd -eq "$($form.Handle)" -and $again.request.pid -eq $PID -and $liveAgain.active -and
        $liveAgain.renderer -eq $Renderer -and !$liveAgain.recovered
    $result['profile-roundtrip']=($r | ConvertTo-Json -Depth 8 -Compress) -ceq ($again.request | ConvertTo-Json -Depth 8 -Compress)
} catch {
    $evidence.error="$($_.Exception.Message) at line $($_.InvocationInfo.ScriptLineNumber)"
} finally {
    try { Stop-TestUi } finally {
        $form.Dispose()
        if ($root.Parent.FullName -eq [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetTempPath()) -and
            $root.Name.StartsWith("ChihayaUi-")) { $root.Delete($true) }
    }
}
if ($evidence.closeError -and $result.Contains('start-stop')) { $result['start-stop']=$false }
[pscustomobject]@{cases=$result;notes=$evidence}
