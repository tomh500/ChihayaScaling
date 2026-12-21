#requires -Version 7.4
param([ValidateSet("Debug","Release")] [string]$Configuration="Release", [switch]$StartBehavior, [switch]$HudOnly,
    [ValidateSet("dx12","dx11-enhanced","dx11")][string]$Renderer="dx12", [switch]$PlusOptimizations, [switch]$ControlsOnly,
    [switch]$Lsfg, [switch]$ForegroundHotkey)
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
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32")] static extern IntPtr WindowFromPoint(Point p);
    [DllImport("user32")] static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
    public static void FocusTestWindow(IntPtr h) {
        if (!GetCursorPos(out var saved)) throw new Exception("Cursor unavailable");
        try {
            // 合成图的前 72 行有移动的子控件。焦点测试只点击窗体自己的空白区。
            var point=new Point{x=40,y=120};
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
    public static bool Answer(uint pid,bool yes) {
        IntPtr h=IntPtr.Zero;
        while ((h=FindWindowEx(IntPtr.Zero,h,null,"Lossless Scaling"))!=IntPtr.Zero) {
            GetWindowThreadProcessId(h,out uint owner);
            if(owner!=pid || !IsWindowVisible(h) || !GetClientRect(h,out var b)) continue;
            int x=320;
            if(yes) {
                x=460;
            }
            var button=ChildWindowFromPointEx(h,new Point{x=x*b.r/548,y=199*b.b/240},1);
            if(button==IntPtr.Zero || button==h) continue;
            SendMessageW(button,0xf5,0,0);
            return true;
        }
        return false;
    }
    public static void CloseMain(uint pid,string title) {
        // The preview can precede the control window in Z order.
        IntPtr h=IntPtr.Zero;
        while ((h=FindWindowEx(IntPtr.Zero,h,null,title))!=IntPtr.Zero) {
            GetWindowThreadProcessId(h,out uint owner);
            if(owner==pid) { PostMessageW(h,16,0,0); return; }
        }
    }
    static IntPtr window,form;
    static int height;
    static double scale;
    public static void Attach(IntPtr h) {
        window=h;
        GetClientRect(h,out var bounds);
        scale=bounds.r/1080.0;
        height=bounds.b;
        form=ChildWindowFromPointEx(window,new Point{x=px(210),y=px(20)},1);
        if(scale<=0) throw new Exception("Missing UI window");
    }
    static int px(int x) => (int)Math.Round(x*scale);
    static IntPtr at(int x,int y) {
        IntPtr h=ChildWindowFromPointEx(form,new Point{x=px(x),y=px(y)},1);
        if(h==form || h==IntPtr.Zero) throw new Exception($"Missing widget {x},{y}");
        return h;
    }
    public static bool Visible(int x,int y) {
        var h=ChildWindowFromPointEx(form,new Point{x=px(x),y=px(y)},1);
        return h!=form && h!=IntPtr.Zero;
    }
    public static void Page(int index) {
        int y=px(86+44*index);
        if(index==7) {
            y=height-px(32);
        }
        var h=ChildWindowFromPointEx(window,new Point{x=px(80),y=y},1);
        if(h==window || h==IntPtr.Zero) throw new Exception("Missing navigation");
        SendMessageW(h,0xf5,0,0);
    }
    static IntPtr active(int x,int y) {
        var h=at(x,y);
        if(!IsWindowEnabled(h)) throw new Exception($"Disabled widget {x},{y}");
        return h;
    }
    public static bool Enabled(int x,int y) => IsWindowEnabled(at(x,y));
    public static int[] ClientPixels(IntPtr h) {
        var old=SetThreadDpiAwarenessContext((IntPtr)(-4));
        try {
            GetClientRect(h,out var rect);
            return new[]{rect.r,rect.b};
        } finally {SetThreadDpiAwarenessContext(old);}
    }
    public static bool Checked(int x,int y) => SendMessageW(at(x,y),0xf0,0,0)!=IntPtr.Zero;
    public static void Click(int x,int y) => SendMessageW(active(x,y),0xf5,0,0);
    public static void Text(int x,int y,string text) => SendMessageW(active(x,y),12,0,text);
    public static int Index(int x,int y) => (int)SendMessageW(at(x,y),0x147,0,0);
    public static int Count(int x,int y) => (int)SendMessageW(at(x,y),0x146,0,0);
    public static void ChooseCustom() {
        var h=active(740,36);
        SendMessageW(h,256,35,0);
        SendMessageW(h,257,35,0);
        if(Index(740,36)!=4) throw new Exception("Manual custom selection was reset");
    }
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
        try {
            GetClientRect(window,out var b);
            int dip(int n) => (int)Math.Round(n*b.r/1080.0);
            SendMessageW(form,513,1,dip(160) | (dip(310)<<16));
            SendMessageW(form,512,1,dip(280) | (dip(391)<<16));
            SendMessageW(form,514,0,dip(280) | (dip(391)<<16));
        } finally {
            SetThreadDpiAwarenessContext(old);
        }
    }
}
'@
}
if ($ControlsOnly) {return}
if ($Lsfg) {
    # A missing supportedOS manifest can pass Init and Activate but prevent capture.
    $productPath=& "$PSScriptRoot/Product.ps1" $Configuration
    $probe=& $productPath --lsfg-check | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0 -or $probe.status -ne 'lsReady') {throw "LSFG preflight: $($probe.status)"}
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
        if (!$line.Result) {
            if ($process.WaitForExit(1000)) {throw "UI exited during $Name with code $($process.ExitCode)"}
            throw "UI status pipe closed during $Name"
        }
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
    if ($Lsfg) {$p.StartInfo.Environment['CHIHAYA_PROBE_LSFG']='1'}
    $null=$p.Start()
    $p.StandardInput.WriteLine($PID)
    $p.StandardInput.Close()
    return $p
}
function Answer-Lsfg([bool]$Yes) {
    for ($i=0;$i -lt 140;$i++) {
        if ([ChihayaControls]::Answer($process.Id,$Yes)) {return}
        Start-Sleep -Milliseconds 50
    }
    throw "Missing LSFG prompt"
}
function Wait-Lsfg {
    $s=Wait-UiEvent {param($s) !$s.lsfgChecking} "LSFG probe"
    if (!$s.lsfgReady) {throw "LSFG unavailable ($($s.lsfgStatus))"}
    $process.Refresh()
    [ChihayaControls]::Attach($process.MainWindowHandle)
    if ([ChihayaControls]::Count(280,150) -ne ($lsSeries+1) -or [ChihayaControls]::Count(720,230) -ne ($baseFilters+11)) {throw "Lossless choices"}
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
        if ([ChihayaControls]::Index(740,36) -ne 4 -or [ChihayaControls]::Visible(280,316)) {throw "Custom / fixed mode"}
        [ChihayaControls]::Page(3)
        if ([ChihayaControls]::Index(720,472) -ne 1) {throw "Default OSD should be compact"}
        [ChihayaControls]::Page(0)
        [ChihayaControls]::Select(740,36,1)
        $model=[ChihayaControls]::Index(280,190)
        [ChihayaControls]::ChooseCustom()
        if ([ChihayaControls]::Index(280,190) -ne $model) {throw "Custom changed model"}
        [ChihayaControls]::Select(280,230,1)
        if (![ChihayaControls]::Visible(280,316) -or ![ChihayaControls]::Visible(390,360)) {throw "Missing adaptive controls"}
        [ChihayaControls]::Select(280,230,0)
        [ChihayaControls]::Select(280,148,1)
        [ChihayaControls]::Select(280,230,1)
        [ChihayaControls]::Select(280,274,2)
        [ChihayaControls]::Click(390,316)
        [ChihayaControls]::Click(390,358)
        [ChihayaControls]::Select(280,190,2)
        if ([ChihayaControls]::Visible(280,230) -or [ChihayaControls]::Visible(280,274) -or
            [ChihayaControls]::Visible(390,358)) {throw 'Frayxel AI exposed flow controls'}
        [ChihayaControls]::Select(280,190,1)
        if ([ChihayaControls]::Index(280,274) -ne 2 -or ![ChihayaControls]::Checked(390,316) -or
            ![ChihayaControls]::Checked(390,358)) {throw 'Frayxel flow options lost'}
        [ChihayaControls]::Select(280,148,0)
        if ([ChihayaControls]::Index(280,190) -ne $model -or [ChihayaControls]::Index(280,230) -ne 0) {
            throw 'FlyHigh settings lost after Frayxel'
        }
        [ChihayaControls]::Page(1)
        [ChihayaControls]::Select(280,190,0)
        [ChihayaControls]::Page(7)
        if ([ChihayaControls]::Visible(760,88)) {throw "Settings toolbar"}
        if (![ChihayaControls]::Checked(804,348) -or ![ChihayaControls]::Checked(804,308)) {throw "Unexpected defaults"}
        if ([ChihayaControls]::Checked(804,554)) {throw "Plus must default to off"}
        [ChihayaControls]::Click(804,554)
        [ChihayaControls]::Page(0)
        if (![ChihayaControls]::Enabled(760,88) -or [ChihayaControls]::Enabled(340,88) -or
            [ChihayaControls]::Enabled(630,88)) {throw "Foreground selection should lock both controls"}
        [ChihayaControls]::Click(760,88)
        $null=Wait-UiEvent {param($s) $s.active} "countdown"
        if ([ChihayaControls]::Visible(530,88) -and [ChihayaControls]::Enabled(530,88)) {throw "Countdown toolbar"}
        [ChihayaControls]::Click(760,88)
        $null=Wait-UiEvent {param($s) !$s.active -and $s.state -eq 'idle'} "cancel"
    } finally { Stop-TestUi }
    $process=Start-TestUi
    $other=[Windows.Forms.Form]::new()
    try {
        $null=Wait-UiEvent {param($s) $s.state -eq "idle"} "restart"
        $process.Refresh()
        [ChihayaControls]::Attach($process.MainWindowHandle)
        if (![ChihayaControls]::Enabled(760,88) -or [ChihayaControls]::Enabled(340,88)) {throw "FocusStart not restored"}
        if ((Get-Content -Raw "$root/Profiles/default.yml") -notmatch 'CustomPreset: true') {throw "Custom not saved"}
        [ChihayaControls]::Page(7)
        if (![ChihayaControls]::Checked(804,554)) {throw "Plus preference not restored"}
        [ChihayaControls]::Page(0)
        $watch=[Diagnostics.Stopwatch]::StartNew()
        [ChihayaControls]::Click(760,88)
        $null=Wait-UiEvent {param($s) $s.active} "second countdown"
        $other.Text=$form.Text
        $other.ClientSize=[Drawing.Size]::new(400,240)
        $other.TopMost=$true
        $other.Show()
        $null=[ChihayaControls]::SetForegroundWindow($other.Handle)
        [Windows.Forms.Application]::DoEvents()
        if ([ChihayaControls]::GetForegroundWindow() -ne $other.Handle) {
            [Windows.Forms.Application]::DoEvents()
            [ChihayaControls]::FocusTestWindow($other.Handle)
        }
        for ($i=0;$i -lt 30;$i++) {
            [Windows.Forms.Application]::DoEvents()
            Start-Sleep -Milliseconds 40
            if ([ChihayaControls]::GetForegroundWindow() -eq $other.Handle) {break}
        }
        if ([ChihayaControls]::GetForegroundWindow() -ne $other.Handle) {throw "Cannot focus second window"}
        $launch=Wait-UiEvent {param($s) $s.request} "focus launch"
        $other.TopMost=$false
        $elapsed=$watch.ElapsedMilliseconds
        if ($elapsed -lt 4950 -or $elapsed -gt 6000 -or $launch.request.hwnd -ne "$($other.Handle)" -or
            !$launch.request.auto_crop) {throw "Wrong target, crop or deadline at $elapsed ms"}
        $live=Wait-UiEvent {param($s) $s.state -eq "running"} "client capture"
        [ChihayaControls]::Page(7)
        if (!$launch.request.plus_optimizations -or !$live.plus_optimizations -or ![ChihayaControls]::Enabled(804,554)) {
            throw "Plus not applied or control unavailable while capturing"
        }
        [ChihayaControls]::Click(804,554)
        $null=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.plus_optimizations -eq $false} "live Plus off"
        [ChihayaControls]::Click(804,554)
        $null=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.plus_optimizations} "live Plus on"
        $pixels=[ChihayaControls]::ClientPixels($other.Handle)
        if ($live.width -ne $pixels[0] -or $live.height -ne $pixels[1]) {throw "Expected $($pixels -join 'x'), got $($live.width)x$($live.height)"}
        [ChihayaControls]::Page(0)
        [ChihayaControls]::Click(760,88)
        $null=Wait-UiEvent {param($s) !$s.active} "stop"
        [ChihayaControls]::Page(7)
        [ChihayaControls]::Click(804,554)
        [ChihayaControls]::Click(804,348)
        [ChihayaControls]::Click(804,308)
        [ChihayaControls]::Page(0)
        [ChihayaControls]::Click(760,88)
        $manual=Wait-UiEvent {param($s) $s.request} "immediate launch"
        $raw=Wait-UiEvent {param($s) $s.state -eq "running"} "uncropped capture"
        if ($manual.request.plus_optimizations -ne $false -or $raw.plus_optimizations -ne $false) {throw "Plus still active"}
        if ($manual.request.auto_crop -or $raw.height -le $live.height -or $manual.request.hwnd -ne "$($other.Handle)") {
            throw "Raw frame not restored"
        }
        [ChihayaControls]::Click(760,88)
        $null=Wait-UiEvent {param($s) !$s.active} "stop raw"
        $saved=Get-Content -Raw "$root/settings.yml"
        if ($saved -notmatch 'PlusOptimizations: false') {throw "Plus preference not saved"}
        if ($saved -notmatch 'AutoCrop: false' -or $saved -notmatch 'FocusStart: false') {throw "Preferences not saved"}
        [pscustomobject]@{countdownMs=$elapsed;target=$launch.request.hwnd;client=@($live.width,$live.height)
            raw=@($raw.width,$raw.height);cancel=$true;restart=$true;preferences=$saved}
    } finally { Stop-TestUi; $other.Dispose() }
}
if ($ForegroundHotkey) {
    try {
        $null=New-Item -ItemType Directory "$root/Profiles"
        @('ToggleEnabled: true','ToggleKey: CTRL+SHIFT+F8','Countdown: 10','Generate: true','Full: false','SuperResolutionEnabled: false',"Renderer: $Renderer") | Set-Content "$root/Profiles/default.yml"
        Set-Content "$root/settings.yml" 'FocusStart: false'
        $form.Show()
        $process=Start-TestUi
        $null=Wait-UiEvent {param($s) $s.state -eq 'idle'} 'startup'
        $process.Refresh()
        [ChihayaControls]::Attach($process.MainWindowHandle)
        $form.TopMost=$true
        $form.Activate()
        [Windows.Forms.Application]::DoEvents()
        if ([ChihayaControls]::GetForegroundWindow() -ne $form.Handle) {[ChihayaControls]::FocusTestWindow($form.Handle)}
        if ([ChihayaControls]::GetForegroundWindow() -ne $form.Handle) {throw 'Target did not receive focus'}
        foreach ($round in 1,2) {
            $watch=[Diagnostics.Stopwatch]::StartNew()
            [Windows.Forms.SendKeys]::SendWait('^+{F8}')
            $launch=Wait-UiEvent {param($s) $s.request} 'foreground hotkey'
            $elapsed=$watch.ElapsedMilliseconds
            if ($launch.request.hwnd -ne "$($form.Handle)" -or $launch.request.pid -ne $PID -or $elapsed -ge 5000) {
                throw "Unexpected hotkey target or delay $elapsed ms"
            }
            $live=Wait-UiEvent {param($s) $s.state -eq 'running' -and $s.generated -gt 0} 'interpolation'
            [Windows.Forms.SendKeys]::SendWait('^+{F8}')
            $null=Wait-UiEvent {param($s) !$s.active -and $s.state -eq 'idle'} 'hotkey stop'
            if ($live.renderer -ne $Renderer) {throw "Unexpected renderer $($live.renderer)"}
            [pscustomobject]@{round=$round; renderer=$live.renderer; startMs=$elapsed; generated=$live.generated; stopped=$true}
        }
        Stop-TestUi
        $process=$null
        if ($evidence.closeError) {throw $evidence.closeError}
    } finally {
        if ($process) {
            if (!$process.HasExited) {$process.Kill(); $process.WaitForExit()}
            $process.Dispose()
        }
        $form.Dispose()
        $root.Delete($true)
    }
    return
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
    if ($Lsfg) {
        $form.ClientSize=[Drawing.Size]::new(640,360)
        $form.StartPosition='CenterScreen'
    }
    $form.Show()
    [Windows.Forms.Application]::DoEvents()
    $process=Start-TestUi
    if ($Lsfg) {
        Answer-Lsfg $false
        $null=Wait-UiEvent {param($s) $s.state -eq 'idle'} "decline"
        Stop-TestUi
        $process=Start-TestUi
        $s=Wait-UiEvent {param($s) $s.state -eq 'idle'} "decline persisted"
        $process.Refresh()
        [ChihayaControls]::Attach($process.MainWindowHandle)
        $baseFilters=7
        $lsSeries=[ChihayaControls]::Count(280,150)
        if ([ChihayaControls]::Count(280,150) -eq 3) {$baseFilters=8}
        if ($s.lsfgChecking -or $s.lsfgReady -or [ChihayaControls]::Count(280,190) -ne 3 -or
            [ChihayaControls]::Count(720,230) -ne $baseFilters -or
            (Get-Content -Raw "$root/settings.yml") -notmatch 'LosslessEnabled: false') {throw "Consent ignored"}
        Stop-TestUi
        Remove-Item -LiteralPath "$root/settings.yml"
        $process=Start-TestUi
        Answer-Lsfg $true
        Wait-Lsfg
        $result['consent']=$true
    }
    $null=Wait-UiEvent {param($s) $s.state -eq "idle"} "startup"
    $process.Refresh()
    [ChihayaControls]::Attach($process.MainWindowHandle)
    if ($Lsfg) {
        if ([ChihayaControls]::Count(280,190) -ne 3) {throw "FlyHigh lists foreign models"}
        [ChihayaControls]::Select(280,150,$lsSeries)
        if ([ChihayaControls]::Count(280,190) -notin 2,3) {throw "LSFG model list"}
        [ChihayaControls]::Select(280,190,0)
        if ([ChihayaControls]::Count(280,230) -ne 4 -or [ChihayaControls]::Visible(280,272)) {throw "LSFG controls"}
        if (![ChihayaControls]::Enabled(386,316)) {throw 'LSFG Fast disabled'}
        if (![ChihayaControls]::Checked(386,316)) {[ChihayaControls]::Click(386,316)}
        [ChihayaControls]::Select(280,230,1)
        [ChihayaControls]::Select(720,230,7)
        [ChihayaControls]::Page(7)
        [ChihayaControls]::Click(804,308)
        [ChihayaControls]::Select(280,304,1)
        [ChihayaControls]::Page(0)
        $null=Wait-UiEvent {param($s) $s.saved.FrameModel -eq 3 -and $s.saved.Mode -eq 1 -and $s.saved.Filter -eq 7 -and $s.saved.Fast} "LSFG save"
        $process.Refresh()
        if ($process.Modules.ModuleName -contains 'Lossless.dll') {throw "Loaded before start"}
        Stop-TestUi
        $process=Start-TestUi
        Wait-Lsfg
        if ([ChihayaControls]::Index(280,150) -ne $lsSeries -or [ChihayaControls]::Index(280,190) -ne 0 -or [ChihayaControls]::Index(280,230) -ne 1 -or
            ![ChihayaControls]::Checked(386,400) -or
            [ChihayaControls]::Index(720,230) -ne 7 -or $process.Modules.ModuleName -contains 'Lossless.dll') {throw "LSFG restore"}
        Stop-TestUi
        $prefs=Get-Content -Raw "$root/settings.yml"
        if ($prefs -notmatch 'LosslessLibrary:' -or $prefs -notmatch 'LosslessEnabled: true') {throw "Missing cache"}
        ($prefs -replace '(?m)^LosslessLibrary:.*$', 'LosslessLibrary: Z:/ChihayaUi-Missing') |
            Set-Content -LiteralPath "$root/settings.yml" -Encoding utf8NoBOM
        $process=Start-TestUi
        Wait-Lsfg
        if ((Get-Content -Raw "$root/settings.yml") -match 'ChihayaUi-Missing') {throw "Stale location"}
        $result['restartAndRecovery']=$true
        [ChihayaControls]::Select(340,88,1)
        # These cases verify dispatch and cleanup. Session callbacks do not prove rendered frames.
        $indices=if ([ChihayaControls]::Count(280,190) -eq 3) {3,5,4,0} else {3,4,0}
        foreach ($index in $indices) {
            $name=if ($index -eq 3) {'lsfg'} elseif ($index -eq 4) {'lsfg2'} elseif ($index -eq 5) {'lsfg4'} else {'off'}
            if ($index -eq 0) {
                [ChihayaControls]::Click(386,150)
                [ChihayaControls]::Select(720,230,7)
            }
            if ($index -gt 3) {[ChihayaControls]::Select(280,190,($index-3))}
            if ($index -eq 4) {
                [ChihayaControls]::Select(280,230,1)
                [ChihayaControls]::Select(720,230,0)
                [ChihayaControls]::Click(386,316)
            }
            [ChihayaControls]::Click(760,88)
            $request=(Wait-UiEvent {param($s) $s.request} "$name launch").request
            $form.Activate()
            $live=Wait-UiEvent {param($s) $s.state -eq 'running'} "$name session"
            $process.Refresh()
            $child=Get-Process -Id $live.worker_pid
            $expectedFast=$index -in 3,5
            if ($request.fast -ne $expectedFast -or $live.generation.fast -ne $expectedFast) {throw "$name Fast dispatch"}
            if (($index -ne 0 -and $request.model -ne $name) -or ($index -eq 3 -and !$request.adaptive) -or
                ($index -eq 4 -and $request.factor -ne 3) -or $request.fg -ne ($index -ne 0) -or
                $live.scaling -ne [int]($index -ne 4) -or $live.output_width -le 0 -or
                $live.renderer -ne 'lsfg' -or $live.width -le 0 -or $live.generation.model -ne $name -or
                $process.Modules.ModuleName -contains 'Lossless.dll' -or
                $child.Modules.ModuleName -notcontains 'Lossless.dll') {throw "$name dispatch"}
            if ($index -eq 3) {
                [ChihayaControls]::Click(640,88)
                $null=Wait-UiEvent {param($s) $s.state -eq 'paused' -and !$s.worker_pid} "LSFG pause"
                if (!$child.WaitForExit(2000)) {throw 'LSFG pause did not release the previous worker'}
                $child.Dispose()
                [ChihayaControls]::Click(640,88)
                $form.Activate()
                $resumed=Wait-UiEvent {param($s) $s.state -eq 'running'} "LSFG resume"
                $child=Get-Process -Id $resumed.worker_pid
                if ($resumed.generation.model -ne $name -or !$resumed.generation.fast -or $child.Modules.ModuleName -notcontains 'Lossless.dll') {
                    throw 'LSFG resume did not restore the selected model'
                }
                $result['pauseAndResume']=$true
            }
            [ChihayaControls]::Click(760,88)
            $null=Wait-UiEvent {param($s) !$s.active} "$name stop"
            if (!$child.WaitForExit(2000)) {throw "$name worker still active"}
            $child.Dispose()
            $caseName=@{3='LS1andLSFG31Dispatch';5='LS1andLSFG4Dispatch';4='LSFG2Dispatch';0='LS1Dispatch'}[$index]
            $result[$caseName]=$true
        }
        $result['lsfgFast']=$true
        [ChihayaControls]::Select(720,230,0)
        [ChihayaControls]::Click(386,150)
        if ($lsSeries -eq 3) {
            [ChihayaControls]::Select(280,150,2)
            foreach ($y in 190,230,272) {
                if ([ChihayaControls]::Visible(280,$y)) {throw "AMD shows stale controls at $y"}
            }
            $result['amdLayout']=$true
        }
        [ChihayaControls]::Select(280,150,0)
        [ChihayaControls]::Select(280,190,2)
        if ([ChihayaControls]::Count(280,230) -ne 5 -or ![ChihayaControls]::Enabled(280,272)) {throw "FlyHigh controls"}
        [ChihayaControls]::Page(7)
        [ChihayaControls]::Click(804,646)
        [ChihayaControls]::Page(0)
        if ([ChihayaControls]::Count(280,190) -ne 3 -or [ChihayaControls]::Count(720,230) -ne $baseFilters -or
            (Get-Content -Raw "$root/settings.yml") -match 'LosslessLibrary:|LosslessEnabled: true') {throw "Disable LSFG"}
        $result['disable']=$true
        [ChihayaControls]::Page(7)
        [ChihayaControls]::Click(804,646)
        [ChihayaControls]::Page(0)
        Wait-Lsfg
        if ([ChihayaControls]::Index(280,190) -ne 2) {throw "LSFG changed the selected FlyHigh model"}
        $result['reEnable']=$true
        if ($evidence.closeError) {throw $evidence.closeError}
        return [pscustomobject]@{cases=$result;notes=$evidence}
    }
    if ($HudOnly) {
        [ChihayaControls]::Page(7)
        [ChihayaControls]::Click(804,308)
        [ChihayaControls]::Page(0)
        [ChihayaControls]::Select(340,88,1)
        [ChihayaControls]::Select(720,434,@("dx11","dx11-enhanced","dx12").IndexOf($Renderer))
        [ChihayaControls]::Page(1)
        [ChihayaControls]::Select(280,190,0)
        [ChihayaControls]::Page(5)
        [ChihayaControls]::Region()
        [ChihayaControls]::Click(760,88)
        $launch=Wait-UiEvent {param($s) $s.request} "HUD request"
        $live=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.frames -gt 1} "HUD capture"
        $regions=$launch.request.regions
        $evidence.regions=$regions
        $evidence.liveRegions=$live.regions
        $result['hud-region-to-engine']=$live.renderer -eq $Renderer -and !$live.recovered -and
            $live.regions -eq 1 -and $regions.Count -eq 1 -and ($regions[0] -join ',') -eq '2500,2000,5000,5000'
        return [pscustomobject]@{cases=$result;notes=$evidence}
    }
    [ChihayaControls]::Page(0)
    [ChihayaControls]::Select(280,150,1)
    [ChihayaControls]::Select(280,190,0)
    [ChihayaControls]::Select(280,274,5)
    [ChihayaControls]::Text(280,402,"144")
    $fx=Wait-UiEvent {param($s) $s.saved.FrameEngine -eq 1 -and $s.saved.FxMode -eq 5 -and
        $s.saved.Target -eq 144} "Frayxel adaptive controls"
    $result['frayxel-adaptive-controls']=[ChihayaControls]::Count(280,274) -eq 6 -and
        [ChihayaControls]::Visible(280,402) -and [ChihayaControls]::Enabled(280,402) -and
        [ChihayaControls]::Enabled(390,316)
    [ChihayaControls]::Text(280,402,"120")
    [ChihayaControls]::Select(280,274,4)
    $fx=Wait-UiEvent {param($s) $s.saved.FxMode -eq 4 -and $s.saved.Target -eq 120} "Frayxel fixed 6x"
    $result['frayxel-six-controls']=![ChihayaControls]::Visible(280,402)
    [ChihayaControls]::Select(280,274,0)
    $fluxIndex=[ChihayaControls]::Count(280,150)-2
    [ChihayaControls]::Select(280,150,$fluxIndex)
    [ChihayaControls]::Select(280,190,2)
    $pro=Wait-UiEvent {param($s) $s.saved.FrameEngine -eq 3 -and $s.saved.FluxModel -eq 2} "Pro model controls"
    $result['pro-model-controls']=[ChihayaControls]::Count(280,190) -eq 3
    [ChihayaControls]::Select(280,190,0)
    [ChihayaControls]::Select(280,150,0)
    [ChihayaControls]::Select(720,520,2)
    $null=Wait-UiEvent {param($s) $s.saved.Ratio -eq 2} "unbound autosave"
    [ChihayaControls]::Select(720,520,3)
    [ChihayaControls]::Page(7)
    [ChihayaControls]::Click(804,308)
    if ($PlusOptimizations) {[ChihayaControls]::Click(804,554)}
    [ChihayaControls]::Select(280,304,2)
    [ChihayaControls]::Select(280,304,1)
    [ChihayaControls]::Page(0)
    if ([ChihayaControls]::Index(720,520) -ne 3) {throw "Language changed ratio"}
    Stop-TestUi
    $process=Start-TestUi
    $initial=Wait-UiEvent {param($s) $s.state -eq "idle"} "restart"
    $process.Refresh()
    [ChihayaControls]::Attach($process.MainWindowHandle)
    $evidence.defaultYaml=(Test-Path "$root/Profiles/default.yml") -and !$initial.saved.Executable -and
        $initial.saved.Ratio -eq 3 -and [ChihayaControls]::Index(720,520) -eq 3
    [ChihayaControls]::Page(7)
    $evidence.language=(Get-Content -Raw "$root/settings.yml") -match 'en-US' -and [ChihayaControls]::Index(280,304) -eq 1
    [ChihayaControls]::Page(0)
    $disabled=![ChihayaControls]::Enabled(760,88)
    [ChihayaControls]::Select(340,88,1)
    $selected=[ChihayaControls]::Enabled(760,88)
    [ChihayaControls]::Select(740,36,1)
    [ChihayaControls]::Select(720,434,@("dx11","dx11-enhanced","dx12").IndexOf($Renderer))
    [ChihayaControls]::Page(1)
    [ChihayaControls]::Select(280,190,0)
    [ChihayaControls]::Page(4)
    [ChihayaControls]::Select(280,190,3)
    [ChihayaControls]::Select(280,232,2)
    $route=![ChihayaControls]::Enabled(720,190) -and ![ChihayaControls]::Enabled(720,232)
    [ChihayaControls]::Select(280,232,0)
    $route=$route -and ([ChihayaControls]::Enabled(720,190) -eq ($Renderer -ne "dx11")) -and
        [ChihayaControls]::Enabled(720,232)
    [ChihayaControls]::Page(5)
    [ChihayaControls]::Region()
    [ChihayaControls]::Page(3)
    [ChihayaControls]::Select(720,472,1)
    [ChihayaControls]::Page(2)
    $free=[ChihayaControls]::Available(134) -and [ChihayaControls]::Available(135)
    if ($free) {
        [ChihayaControls]::Text(340,232,"F23")
        [ChihayaControls]::Text(340,274,"F24")
        [ChihayaControls]::Click(230,232)
        [ChihayaControls]::Click(230,274)
    }
    [ChihayaControls]::Page(6)
    [ChihayaControls]::Click(640,360)
    $saved=(Wait-UiEvent {param($s) $s.saved.Executable} "saved game YAML").saved
    [ChihayaControls]::Click(760,88)
    $launch=Wait-UiEvent {param($s) $s.request} "start"
    $r=$launch.request
    $evidence.launch=$launch
    $live=Wait-UiEvent {param($s) $s.state -eq "running" -and $s.frames -gt 1} "live"
    $evidence.live=$live
    if ($r.plus_optimizations -ne $PlusOptimizations.IsPresent -or $live.plus_optimizations -ne $PlusOptimizations.IsPresent) {
        throw 'UI and engine Plus mode mismatch'
    }
    $result['target-selection']=$disabled -and $selected -and $r.pid -eq $PID -and $r.hwnd -eq "$($form.Handle)"
    $result['preset-to-engine']=$r.model -eq "flyhighfg2" -and $r.fast -and $r.target -eq 120 -and
        $r.internal -eq 480 -and $r.queue -eq 3 -and $r.filter -eq 0 -and $r.strength -eq 0.85
    $result['gpu-selection']=$route -and $r.gpu -eq $saved.GpuId -and $r.gpu -match '^luid:[0-9a-f]{16}$' -and
        $live.gpu_id -eq $r.gpu -and
        !$live.gpu_fallback -and !$live.recovered -and $live.gpu -and $live.renderer -eq $Renderer
    $result['hud-region-to-engine']=$live.regions -eq 1 -and $r.regions.Count -eq 1 -and
        ($r.regions[0] -join ',') -eq '2500,2000,5000,5000'
    [ChihayaControls]::Click(640,88)
    $paused=Wait-UiEvent {param($s) $s.state -eq "paused" -and $s.manual} "pause"
    [ChihayaControls]::Click(640,88)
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
    [ChihayaControls]::Click(760,88)
    $null=Wait-UiEvent {param($s) $s.state -eq "idle" -and !$s.active} "stop"
    $result['start-stop']=$live.active -and $live.generated -gt 0 -and [ChihayaControls]::Enabled(760,88)
    [ChihayaControls]::Click(380,530)
    [ChihayaControls]::Click(240,360)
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
    if ($Lsfg) {throw}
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
