#requires -Version 7.4
param([ValidateSet("Debug","Release")] [string]$Configuration="Release", [switch]$StartBehavior,
    [ValidateSet("dx12","dx11-enhanced","dx11")][string]$Renderer="dx12", [switch]$PlusOptimizations)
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
    [DllImport("user32")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32")] static extern IntPtr WindowFromPoint(Point p);
    [DllImport("user32")] static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
    public static void FocusTestWindow(IntPtr h) {
        if (!GetCursorPos(out var saved)) throw new Exception("Cursor unavailable");
        try {
            var point=new Point{x=40,y=40};
            if (!ClientToScreen(h,ref point) || WindowFromPoint(point)!=h || !SetCursorPos(point.x,point.y))
                throw new Exception("Test window is obscured");
            if (!GetCursorPos(out var actual) || WindowFromPoint(actual)!=h)
                throw new Exception("Cursor outside test window");
            mouse_event(2,0,0,0,UIntPtr.Zero);
            mouse_event(4,0,0,0,UIntPtr.Zero);
        } finally {SetCursorPos(saved.x,saved.y);}
    }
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
    static IntPtr window;
    static double scale;
    public static void Attach(IntPtr h) {
        window=h;
        GetClientRect(h,out var bounds);
        scale=bounds.r/960.0;
        if(scale<=0) throw new Exception("Missing UI window");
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
    public static bool Checked(int x,int y) => SendMessageW(at(x,y),0xf0,0,0)!=IntPtr.Zero;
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
            var end=new Point{x=b.r/2,y=(int)Math.Round(351*b.r/960.0)};
            ClientToScreen(window,ref end);
            SetCursorPos(end.x,end.y);
            // The actual canvas reads the cursor on its next paint.
            SendMessageW(window,513,1,(int)Math.Round(360*b.r/960.0) |
                ((int)Math.Round(270*b.r/960.0)<<16));
            RedrawWindow(window,IntPtr.Zero,IntPtr.Zero,0x101);
            SendMessageW(window,514,0,(int)Math.Round(480*b.r/960.0) |
                ((int)Math.Round(351*b.r/960.0)<<16));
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
function Test-StartBehavior {
    $form.FormBorderStyle="Sizable"
    $form.ClientSize=[Drawing.Size]::new(480,270)
    $form.Show()
    [Windows.Forms.Application]::DoEvents()
    $process=Start-TestUi
    try {
        $null=Wait-UiEvent {param($s) $s.state -eq "idle"} "startup"
        $process.Refresh()
        [ChihayaControls]::Attach($process.MainWindowHandle)
        [ChihayaControls]::Select(450,470,0)
        [ChihayaControls]::Click(80,580)
        if (![ChihayaControls]::Checked(255,485) -or [ChihayaControls]::Checked(618,485)) {throw "Unexpected defaults"}
        if ([ChihayaControls]::Checked(255,336)) {throw "Plus must default to off"}
        [ChihayaControls]::Click(255,336)
        [ChihayaControls]::Click(618,485)
        if (![ChihayaControls]::Enabled(860,30) -or [ChihayaControls]::Index(340,30) -ne 0) {throw "Requires a selection"}
        [ChihayaControls]::Click(860,30)
        $null=Wait-UiEvent {param($s) $s.active} "countdown"
        [ChihayaControls]::Click(860,30)
        $null=Wait-UiEvent {param($s) !$s.active -and $s.state -eq 'idle'} "cancel"
    } finally { Stop-TestUi }
    $process=Start-TestUi
    $other=[Windows.Forms.Form]::new()
    try {
        $null=Wait-UiEvent {param($s) $s.state -eq "idle"} "restart"
        $process.Refresh()
        [ChihayaControls]::Attach($process.MainWindowHandle)
        if (![ChihayaControls]::Enabled(860,30) -or [ChihayaControls]::Index(340,30) -ne 0) {throw "FocusStart not restored"}
        [ChihayaControls]::Click(80,580)
        if (![ChihayaControls]::Checked(255,336)) {throw "Plus preference not restored"}
        $watch=[Diagnostics.Stopwatch]::StartNew()
        [ChihayaControls]::Click(860,30)
        $null=Wait-UiEvent {param($s) $s.active} "second countdown"
        $other.Text=$form.Text
        $other.ClientSize=[Drawing.Size]::new(400,240)
        $other.Show()
        $null=[ChihayaControls]::SetForegroundWindow($other.Handle)
        [Windows.Forms.Application]::DoEvents()
        if ([ChihayaControls]::GetForegroundWindow() -ne $other.Handle) {
            $other.TopMost=$true
            [Windows.Forms.Application]::DoEvents()
            [ChihayaControls]::FocusTestWindow($other.Handle)
        }
        for ($i=0;$i -lt 30;$i++) {
            [Windows.Forms.Application]::DoEvents()
            Start-Sleep -Milliseconds 40
            if ([ChihayaControls]::GetForegroundWindow() -eq $other.Handle) {break}
        }
        if ([ChihayaControls]::GetForegroundWindow() -ne $other.Handle) {throw "Cannot focus second window"}
        $other.TopMost=$false
        $launch=Wait-UiEvent {param($s) $s.request} "focus launch"
        $elapsed=$watch.ElapsedMilliseconds
        if ($elapsed -lt 4950 -or $elapsed -gt 6000 -or $launch.request.hwnd -ne "$($other.Handle)" -or
            !$launch.request.auto_crop) {throw "Wrong target, crop or deadline at $elapsed ms"}
        $live=Wait-UiEvent {param($s) $s.state -eq "running"} "client capture"
        if (!$launch.request.plus_optimizations -or !$live.plus_optimizations -or [ChihayaControls]::Enabled(255,336)) {
            throw "Plus not applied or editable while capturing"
        }
        if ($live.width -ne 400 -or $live.height -ne 240) {throw "Expected 400x240, got $($live.width)x$($live.height)"}
        [ChihayaControls]::Click(860,30)
        $null=Wait-UiEvent {param($s) !$s.active} "stop"
        [ChihayaControls]::Click(255,336)
        [ChihayaControls]::Click(255,485)
        [ChihayaControls]::Click(618,485)
        [ChihayaControls]::Click(860,30)
        $manual=Wait-UiEvent {param($s) $s.request} "immediate launch"
        $raw=Wait-UiEvent {param($s) $s.state -eq "running"} "uncropped capture"
        if ($manual.request.plus_optimizations -ne $false -or $raw.plus_optimizations -ne $false) {throw "Plus still active"}
        if ($manual.request.auto_crop -or $raw.height -le $live.height -or $manual.request.hwnd -ne "$($other.Handle)") {
            throw "Raw frame not restored"
        }
        [ChihayaControls]::Click(860,30)
        $null=Wait-UiEvent {param($s) !$s.active} "stop raw"
        $saved=Get-Content -Raw "$root/settings.yml"
        if ($saved -notmatch 'PlusOptimizations: false') {throw "Plus preference not saved"}
        if ($saved -notmatch 'AutoCrop: false' -or $saved -notmatch 'FocusStart: false') {throw "Preferences not saved"}
        [pscustomobject]@{countdownMs=$elapsed;target=$launch.request.hwnd;client=@($live.width,$live.height)
            raw=@($raw.width,$raw.height);cancel=$true;restart=$true;preferences=$saved}
    } finally { Stop-TestUi; $other.Dispose() }
}
if ($StartBehavior) {
    try { Test-StartBehavior } finally {
        $form.Dispose()
        if ($root.Parent.FullName -eq [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetTempPath()) -and
            $root.Name.StartsWith("ChihayaUi-")) { $root.Delete($true) }
    }
    return
}
try {
    $form.Show()
    [Windows.Forms.Application]::DoEvents()
    $process=Start-TestUi
    $null=Wait-UiEvent {param($s) $s.state -eq "idle"} "startup"
    $process.Refresh()
    [ChihayaControls]::Attach($process.MainWindowHandle)
    [ChihayaControls]::Select(650,472,2)
    $null=Wait-UiEvent {param($s) $s.saved.Ratio -eq 2} "unbound autosave"
    [ChihayaControls]::Select(650,472,3)
    [ChihayaControls]::Click(80,580)
    if ($PlusOptimizations) {[ChihayaControls]::Click(255,336)}
    [ChihayaControls]::Select(310,242,1)
    Stop-TestUi
    $process=Start-TestUi
    $initial=Wait-UiEvent {param($s) $s.state -eq "idle"} "restart"
    $process.Refresh()
    [ChihayaControls]::Attach($process.MainWindowHandle)
    $evidence.defaultYaml=(Test-Path "$root/Profiles/default.yml") -and !$initial.saved.Executable -and
        $initial.saved.Ratio -eq 3 -and [ChihayaControls]::Index(650,472) -eq 3
    [ChihayaControls]::Click(80,580)
    $evidence.language=(Get-Content -Raw "$root/settings.yml") -match 'en-US' -and [ChihayaControls]::Index(310,242) -eq 1
    [ChihayaControls]::Click(80,580)
    $disabled=![ChihayaControls]::Enabled(860,30)
    [ChihayaControls]::Select(340,30,1)
    $selected=[ChihayaControls]::Enabled(860,30)
    [ChihayaControls]::Click(460,125) # Balanced
    [ChihayaControls]::Select(450,470,0) # preview
    [ChihayaControls]::Click(800,77)
    [ChihayaControls]::Select(350,489,@("dx12","dx11-enhanced","dx11").IndexOf($Renderer))
    [ChihayaControls]::Select(330,224,3)
    [ChihayaControls]::Select(340,310,2)
    $route=![ChihayaControls]::Enabled(660,225) -and ![ChihayaControls]::Enabled(660,310)
    [ChihayaControls]::Select(340,310,0)
    $route=$route -and ([ChihayaControls]::Enabled(660,225) -eq ($Renderer -ne "dx11")) -and
        [ChihayaControls]::Enabled(660,310)
    [ChihayaControls]::Click(900,76)
    [ChihayaControls]::Region()
    [ChihayaControls]::Click(540,77)
    [ChihayaControls]::Select(650,472,1)
    $free=[ChihayaControls]::Available(134) -and [ChihayaControls]::Available(135)
    if ($free) {
        [ChihayaControls]::Text(810,278,"F23")
        [ChihayaControls]::Text(810,325,"F24")
        [ChihayaControls]::Click(624,278)
        [ChihayaControls]::Click(624,325)
    }
    [ChihayaControls]::Click(84,380)
    $saved=(Wait-UiEvent {param($s) $s.saved.Executable} "saved game YAML").saved
    [ChihayaControls]::Click(860,30)
    $launch=Wait-UiEvent {param($s) $s.request} "start"
    $r=$launch.request
    $evidence.launch=$launch
    $live=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.frames -gt 1} "live"
    $evidence.live=$live
    if ($r.plus_optimizations -ne $PlusOptimizations.IsPresent -or $live.plus_optimizations -ne $PlusOptimizations.IsPresent) {
        throw 'UI and engine Plus mode mismatch'
    }
    $result['target-selection']=$disabled -and $selected -and $r.pid -eq $PID -and $r.hwnd -eq "$($form.Handle)"
    $result['preset-to-engine']=$r.model -eq "flyhighfg2s" -and $r.fast -and $r.target -eq 120 -and
        $r.internal -eq 480 -and $r.queue -eq 3 -and $r.filter -eq 0 -and $r.strength -eq 0.85
    $result['gpu-selection']=$route -and $r.gpu -eq $saved.GpuId -and $r.gpu -match '^[0-9a-f]+:[0-9a-f]+$' -and
        !$live.gpu_fallback -and !$live.recovered -and $live.gpu -and $live.renderer -eq $Renderer
    $result['hud-region-to-engine']=$live.regions -eq 1 -and $r.regions.Count -eq 1 -and
        ($r.regions[0] -join ',') -eq '2500,2000,5000,5000'
    [ChihayaControls]::Click(748,30)
    $paused=Wait-UiEvent {param($s) $s.state -eq "paused" -and $s.manual} "pause"
    [ChihayaControls]::Click(748,30)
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
    [ChihayaControls]::Click(860,30)
    $null=Wait-UiEvent {param($s) $s.state -eq "idle" -and !$s.active} "stop"
    $result['start-stop']=$live.active -and $live.generated -gt 0 -and [ChihayaControls]::Enabled(860,30)
    [ChihayaControls]::Click(62,340)
    [ChihayaControls]::Click(84,469)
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
