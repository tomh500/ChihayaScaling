# Synthetic clip matching the GPU readback test in Render.cpp.
function New-MotionPattern([int]$x) {
    $bmp=[Drawing.Bitmap]::new(256,160)
    $g=[Drawing.Graphics]::FromImage($bmp)
    $brush=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255,152,32))
    try {
        $g.Clear([Drawing.Color]::FromArgb(24,32,48))
        $g.FillRectangle($brush,$x,48,64,64)
        return $bmp
    } finally {
        $g.Dispose()
        $brush.Dispose()
    }
}

function Read-Motion {
    $reader=[Diagnostics.Process]::new()
    $reader.StartInfo.FileName=$sampler
    $reader.StartInfo.Arguments="--sample-preview"
    $reader.StartInfo.UseShellExecute=$false
    $reader.StartInfo.CreateNoWindow=$true
    $reader.StartInfo.RedirectStandardInput=$reader.StartInfo.RedirectStandardOutput=$true
    try {
        $null=$reader.Start()
        $task=$reader.StandardOutput.ReadToEndAsync()
        $reader.StandardInput.WriteLine("$($p.Id) motion")
        $reader.StandardInput.Close()
        $timer=[Diagnostics.Stopwatch]::StartNew()
        for ($i=0;!$reader.HasExited;$i++) {
            if ($timer.Elapsed.TotalSeconds -gt 12) { $reader.Kill(); throw "Motion timeout" }
            $form.BackgroundImage=$patterns[$i%2]
            [Windows.Forms.Application]::DoEvents()
            Start-Sleep -Milliseconds 66
        }
        if ($reader.ExitCode) { throw "Motion sampler exited with $($reader.ExitCode)" }
        foreach ($line in ($task.Result -split "\r?\n")) {
            if (!$line) { continue }
            $x,$width=$line -split " "
            [pscustomobject]@{x=[double]$x;solid=[double]$width}
        }
    } finally { $reader.Dispose() }
}

function Invoke-MotionTests {
    foreach ($factor in $Motion) {
        $null=Invoke-EngineRequest @{command="start";hwnd=$target.hwnd;pid=$PID;filter=1;ratio=1
            full=$false;cursor=$false;fg=$true;model=$Model;fast=$true;internal=1;factor=$factor;osd=0}
        $first=Wait-EngineState "running" 256 | ConvertFrom-Json
        $points=@(Read-Motion)
        $last=Invoke-EngineRequest @{command="status"}
        if ((Invoke-EngineRequest @{command="stop"}).state -ne "idle") { throw "Motion stop failed" }
        [pscustomobject]@{factor=$factor;generation=$last.generation;scale=$last.output_scale
            frames=($last.frames-$first.frames);generated=($last.generated-$first.generated)
            width=$last.width;height=$last.height;points=$points}
    }
}
