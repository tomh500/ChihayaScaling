# A static source gives both engines the same frame for every readback.
function New-TestPattern {
    $bmp=[Drawing.Bitmap]::new(400,180)
    $g=[Drawing.Graphics]::FromImage($bmp)
    $font=[Drawing.Font]::new("Consolas",10,[Drawing.FontStyle]::Regular,[Drawing.GraphicsUnit]::Pixel)
    try {
        $g.Clear([Drawing.Color]::FromArgb(64,128,192))
        $g.SetClip([Drawing.Rectangle]::new(80,0,80,180))
        for ($i=-180;$i -lt 80;$i+=8) {
            $g.DrawLine([Drawing.Pens]::White,80+$i,0,260+$i,180)
            $g.DrawLine([Drawing.Pens]::Black,81+$i,0,261+$i,180)
        }
        $g.ResetClip()
        for ($y=0;$y -lt 170;$y+=12) {
            $g.DrawString("FPS 123.45",$font,[Drawing.Brushes]::White,165,$y)
        }
        for ($y=0;$y -lt 180;$y+=2) {
            for ($x=240;$x -lt 320;$x+=2) {
                $brush=if (($x+$y)%4) {[Drawing.Brushes]::White} else {[Drawing.Brushes]::Black}
                $g.FillRectangle($brush,$x,$y,2,2)
            }
        }
        # Layered spatial frequencies give a deterministic, nonperiodic texture.
        $rng=[Random]::new(543)
        for ($y=0;$y -lt 180;$y++) {
            for ($x=320;$x -lt 400;$x++) {
                $z=100+43*[Math]::Sin($x*0.2+$y*0.06)+32*[Math]::Cos($y*0.13)+$rng.Next(40)
                $bmp.SetPixel($x,$y,[Drawing.Color]::FromArgb([int]$z,[int]($z*0.75),[int](230-$z)))
            }
        }
        return $bmp
    } finally {
        $font.Dispose()
        $g.Dispose()
    }
}

function Read-Preview([int]$engineId) {
    $reader=[Diagnostics.Process]::new()
    $reader.StartInfo.FileName=$sampler
    $reader.StartInfo.Arguments="--sample-preview"
    $reader.StartInfo.UseShellExecute=$false
    $reader.StartInfo.CreateNoWindow=$true
    $reader.StartInfo.RedirectStandardInput=$reader.StartInfo.RedirectStandardOutput=$true
    $stream=[IO.MemoryStream]::new()
    try {
        $null=$reader.Start()
        $task=$reader.StandardOutput.BaseStream.CopyToAsync($stream)
        $reader.StandardInput.WriteLine($engineId)
        $reader.StandardInput.Close()
        $watch=[Diagnostics.Stopwatch]::StartNew()
        while (!$reader.WaitForExit(16)) {
            if ($watch.Elapsed.TotalSeconds -gt 8) { $reader.Kill(); throw "Preview timeout" }
            [Windows.Forms.Application]::DoEvents()
        }
        if ($reader.ExitCode) { throw "Preview capture failed $($reader.ExitCode)" }
        $task.Wait()
        $bytes=$stream.ToArray()
        $w=[BitConverter]::ToInt32($bytes,0)
        $h=[BitConverter]::ToInt32($bytes,4)
        if ($bytes.Length -ne 8+3*$w*$h) { throw "Truncated preview" }
        return @{w=$w;h=$h;bytes=$bytes}
    } finally {
        $reader.Dispose()
        $stream.Dispose()
    }
}

function Invoke-ImageTests {
    $ratios=@(0,1,1.5,2,-1)
    foreach ($i in $ImageCases) {
        $filter=if ($i -lt 7) {$i} else {1}
        $ratio=if ($i -lt 7) {0} else {$ratios[$i-6]}
        $request=@{command="start";hwnd=$target.hwnd;pid=$PID;filter=$filter;ratio=$ratio
            sharp=($filter -eq 0);nearest=($filter -eq 2);strength=0.85;fg=$false;cursor=$false;full=$false;osd=0}
        if ($Gpu) {
            $request.gpu=$Gpu
            $request.capture_gpu=2
            $request.gpu_fallback=$false
        }
        $null=Invoke-EngineRequest $request
        $state=Wait-EngineState "running" 400 | ConvertFrom-Json
        if ($Gpu -and ($state.gpu_fallback -or $state.cross_gpu -or $state.capture_gpu -ne $state.gpu)) {
            throw "Unexpected GPU route"
        }
        if ($state.width -ne 400 -or $state.height -ne 180 -or $state.filter -ne $filter) {
            throw "Unexpected input $($state.width)x$($state.height), filter $($state.filter)"
        }
        # Reopen WGC for each sample of the stationary preview. Repeated
        # presents can trigger display-side color processing on some hosts.
        $previous=""
        for ($sample=0;$sample -lt 8;$sample++) {
            $null=Wait-EngineState "running" 400
            $frame=Read-Preview $p.Id
            $x=[int]($frame.w/2-160*$state.output_scale)
            $k=8+3*([int]([Math]::Floor($frame.h/2))*$frame.w+$x)
            $frame.flat=$frame.bytes[$k..($k+2)] -join ','
            $settled=$frame.flat -eq $previous
            if ($settled -and $frame.flat -eq "192,128,64") { break }
            $previous=$frame.flat
            Start-Sleep -Milliseconds 300
        }
        $frame.settled=$settled
        $frame.samples=[Math]::Min($sample+1,8)
        $frame.scale=$state.output_scale
        $frame.gpu=$state.gpu
        if ((Invoke-EngineRequest @{command="stop"}).state -ne "idle") { throw "Image stop failed" }
        $frame
    }
}

if (!("PreviewDiff" -as [type])) {
    Add-Type -TypeDefinition @'
using System;
public static class PreviewDiff {
    public static double[] Compare(byte[] a, byte[] b, int w, int h, double scale, int tile) {
        int[] errors = new int[256];
        int total = 0, sum = 0, lo = 255, hi = 0;
        double left = (w - 400*scale)/2, top = (h - 180*scale)/2;
        int x0 = tile < 0 ? 0 : (int)Math.Ceiling(left + (tile*80+5)*scale);
        int x1 = tile < 0 ? w : (int)Math.Floor(left + (tile*80+75)*scale);
        int y0 = tile < 0 ? 0 : (int)Math.Ceiling(top + 6*scale);
        int y1 = tile < 0 ? h : (int)Math.Floor(top + 164*scale);
        for (int y=y0; y<y1; y++) {
            for(int x=x0; x<x1; x++) {
                if (tile < 0 && y > top + 169*scale && y < top + 181*scale) continue;
                int offset = 8 + 3*(y*w+x);
                for (int i=offset; i<offset+3; i++) {
                    int error = Math.Abs(a[i]-b[i]);
                    errors[error]++;
                    sum += error;
                    lo = Math.Min(lo,a[i]);
                    hi = Math.Max(hi,a[i]);
                    total++;
                }
            }
        }
        if (total == 0 || hi-lo < 40) throw new Exception("Missing reference pattern");
        int p99 = 0, seen = errors[0];
        while (seen < 0.99*total) seen += errors[++p99];
        return new double[] { (double)sum/total, p99 };
    }
}
'@
}
