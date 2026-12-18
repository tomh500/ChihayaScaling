# 256 x 160 grayscale clips at native scale. The protected patch at bottom
# right alternates dark/light and identifies intermediate frames independently
# of the image region being compared.
if (!("SceneSamples" -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
public static class SceneSamples {
    const int size=256*160;
    // The top strip is static and protected. Normalize only the synthetic
    // motion scenes, using the measured response of this same preview frame.
    public static void Calibrate(byte[] bytes) {
        if(bytes.Length%size!=0) throw new Exception("Incomplete preview");
        var map=new byte[256];
        for(int i=0;i<bytes.Length;i+=size) {
            int prev=-1;
            for(int step=0;step<16;step++) {
                int v=bytes[i+3*256+step*16+8];
                if(v<=prev) throw new Exception("Invalid grayscale calibration strip");
                for(int k=prev+1;k<=v;k++)
                    map[k]=(byte)(step==0?0:17*(step-1)+Math.Round(17.0*(k-prev)/(v-prev)));
                prev=v;
            }
            for(int k=prev+1;k<256;k++)map[k]=255;
            for(int p=i;p<i+size;p++)bytes[p]=map[bytes[p]];
        }
    }
    public static int[] Classify(byte[] bytes, int kind) {
        if(bytes.Length%size!=0) throw new Exception("Incomplete preview");
        var frames=new List<int>();
        int previous=-1;
        for(int i=0;i<bytes.Length;i+=size) {
            int v=bytes[i+146*256+240];
            if(v<65) previous=0;
            if(v>195) previous=2;
            bool middle=v>=108 && v<=148;
            if(kind==0 ? v<65 : kind==2 ? v>195 : middle && previous==kind-1) frames.Add(i);
        }
        return frames.ToArray();
    }
    public static byte[] Median(byte[] bytes,int[] frames) {
        if(frames.Length==0)return Array.Empty<byte>();
        var image=new byte[size];
        var samples=new byte[Math.Min(31,frames.Length)];
        for(int p=0;p<size;p++) {
            for(int i=0;i<samples.Length;i++) samples[i]=bytes[frames[i*frames.Length/samples.Length]+p];
            Array.Sort(samples);
            image[p]=samples[samples.Length/2];
        }
        return image;
    }
    public static double[] Compare(byte[] a,byte[] b,int x,int y,int w,int h) {
        int sum=0,lo=255,hi=0;
        int[] bins=new int[256];
        for(int j=y;j<y+h;j++) for(int i=x;i<x+w;i++) {
            int p=j*256+i;
            int d=Math.Abs(a[p]-b[p]);
            sum+=d;
            bins[d]++;
            lo=Math.Min(lo,a[p]); hi=Math.Max(hi,a[p]);
        }
        int q=0,n=bins[0];
        while(n<w*h*0.95)n+=bins[++q];
        return new double[]{(double)sum/(w*h),q,hi-lo};
    }
    public static double[] Brightness(byte[] bytes) {
        var values=new double[bytes.Length/size];
        for(int i=0;i<values.Length;i++) {
            int sum=0;
            for(int y=16;y<144;y+=4)for(int x=16;x<240;x+=4)sum+=bytes[i*size+y*256+x];
            values[i]=sum/(32.0*56);
        }
        return values;
    }
}
'@
}
function New-Scene([int]$phase,[string]$kind="moving") {
    $bmp=[Drawing.Bitmap]::new(256,160)
    $g=[Drawing.Graphics]::FromImage($bmp)
    $brush=[Drawing.SolidBrush]::new([Drawing.Color]::Black)
    function Fill-Gray($x,$y,$w,$h,$value,$alpha=255) {
        $brush.Color=[Drawing.Color]::FromArgb($alpha,$value,$value,$value)
        $g.FillRectangle($brush,[int]$x,[int]$y,[int]$w,[int]$h)
    }
    try {
        if ($kind -eq "cut") {
            $g.Clear(@([Drawing.Color]::Black,[Drawing.Color]::White)[$phase])
        } elseif ($kind -eq "fade") {
            Fill-Gray 0 0 256 160 (45+15*$phase)
        } else {
            $d=10*$phase
            Fill-Gray 0 0 256 160 48
            $rng=[Random]::new(321)
            for ($x=-16;$x -lt 256;$x+=4) {
                Fill-Gray ($x+$d) 0 4 160 ($rng.Next(40,175))
            }
            Fill-Gray (22+$d) 12 41 44 231
            Fill-Gray 49 9 8 52 16
            for ($x=6;$x -lt 90;$x+=14) { Fill-Gray ($x+$d) 70 6 44 220 }
            for ($x=106;$x -lt 173;$x+=17) { Fill-Gray ($x+$d) 67 1 49 242 }
            Fill-Gray 185 64 64 50 220 125
            Fill-Gray 190 83 54 3 17 190
            for ($x=170;$x -lt 246;$x+=7) { Fill-Gray $x 12 2 36 252 }
            Fill-Gray 165 30 82 2 252
            Fill-Gray (40+$d) 126 44 30 235
            Fill-Gray 225 132 31 28 (32+192*$phase)
            for ($i=0;$i -lt 16;$i++) { Fill-Gray (16*$i) 0 16 8 (17*$i) }
        }
        return $bmp
    } finally { $brush.Dispose(); $g.Dispose() }
}
function Read-Scene([string]$Kind) {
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
        $sampling=if ($mode -in 'adaptive','pacer') {'cadence'} else {'clip'}
        $reader.StandardInput.WriteLine("$($p.Id) $sampling")
        $reader.StandardInput.Close()
        $timer=[Diagnostics.Stopwatch]::StartNew()
        for ($i=0;!$reader.HasExited;$i++) {
            if ($timer.Elapsed.TotalSeconds -gt 10) { $reader.Kill();throw "Scene timeout" }
            $index=switch ($Kind) {
                "fade" { [Math]::Abs(10-($i%20)) }
                "hold" { 0 }
                "cut" { [int][Math]::Floor($i/4)%2 }
                default { $i%2 }
            }
            $form.BackgroundImage=$patterns[$index]
            $form.Invalidate()
            [Windows.Forms.Application]::DoEvents()
            # Keep drawing time out of the input period on both engines.
            $remaining=($i+1)*60-$timer.Elapsed.TotalMilliseconds
            if ($remaining -gt 0) {Start-Sleep -Milliseconds ([int]$remaining)}
        }
        if ($reader.ExitCode) {throw "Scene sampler returned $($reader.ExitCode)"}
        $task.Wait()
        return ,$stream.ToArray()
    } finally { $reader.Dispose();$stream.Dispose() }
}
function Invoke-SceneTests {
    foreach ($mode in $Scenes) {
        $request=@{command="start";hwnd=$target.hwnd;pid=$PID;filter=1;ratio=1;full=$false;cursor=$false
            fg=$true;model=$Model;fast=$true;internal=1;factor=2;osd=0;static_hud=$true;contrail="on"
            regions=@(@(500,7800,3850,10000),@(8800,8250,10000,10000),@(0,0,10000,500))}
        $clips=@("moving")
        switch ($mode) {
            "soft" { $request.blend="soft";$request.smart=$true;$clips+=@("hold","fade","cut") }
            "decisive" { $request.blend="decisive" }
            "straight" { $request.blend="soft";$request.smart=$true;$request.contrail="off" }
            "adaptive" { $request.adaptive=$true;$request.target=40 }
            "pacer" { $request.pacer=$true;$request.target=40 }
        }
        $null=Invoke-EngineRequest $request
        $null=Wait-EngineState "running" 256
        foreach ($kind in $clips) {
            $previous=$form.BackgroundImage
            $patterns=if ($kind -eq 'fade') { @(0..10 | ForEach-Object { New-Scene $_ fade }) }
                      else { @(New-Scene 0 $kind;New-Scene 1 $kind) }
            try {
                # Settle after switching between scenes, including any transition cut.
                for ($i=0;$i -lt 19;$i++) {
                    $index=switch ($kind) {
                        "hold" { 0 }
                        "fade" { [Math]::Abs(10-($i%20)) }
                        "cut" { [int][Math]::Floor($i/4)%2 }
                        default { $i%2 }
                    }
                    $form.BackgroundImage=$patterns[$index]
                    $form.Invalidate()
                    [Windows.Forms.Application]::DoEvents()
                    Start-Sleep -Milliseconds 60
                }
                $first=Invoke-EngineRequest @{command="status"}
                $bytes=Read-Scene $kind
                $last=Invoke-EngineRequest @{command="status"}
                if ($last.state -ne "running") { throw "Scene stopped during $kind" }
                $sample=@{mode=$mode;kind=$kind;frames=$last.frames-$first.frames;generated=$last.generated-$first.generated
                    cuts=$last.cuts-$first.cuts;state=$last;observations=$bytes.Length/40960}
                if ($kind -eq 'hold') {
                    $raw=[SceneSamples]::Brightness($bytes) | Measure-Object -Minimum -Maximum
                    $sample.rawRange=$raw.Maximum-$raw.Minimum
                }
                if ($kind -in 'moving','hold') {
                    [SceneSamples]::Calibrate($bytes)
                }
                if ($kind -eq 'moving') {
                    $sample.counts=@()
                    foreach ($phase in 0..3) {
                        $indices=[SceneSamples]::Classify($bytes,$phase)
                        $sample.counts+=$indices.Length
                        $sample["phase$phase"]=[SceneSamples]::Median($bytes,$indices)
                    }
                } else {
                    $sample.light=[SceneSamples]::Brightness($bytes)
                }
                [pscustomobject]$sample
            } finally {
                $form.BackgroundImage=$previous
                foreach ($bmp in $patterns) { $bmp.Dispose() }
                Remove-Variable patterns
            }
        }
        if ((Invoke-EngineRequest @{command="stop"}).state -ne "idle") { throw "Scene stop failed" }
    }
}

function Measure-Scene($s,$model) {
    $g=$s.state.generation
    $valid=$s.frames -ge 15 -and $s.observations -ge 20 -and $s.generated -gt 0 -and
        $s.state.capture_api -eq 'WGC' -and $g.model -eq $model -and $g.k -eq 1 -and
        $g.width -eq 256 -and $g.height -eq 160 -and $s.state.output_scale -eq 1
    $info=@{valid=$valid;frames=$s.frames;generated=$s.generated;cuts=$s.cuts;observations=$s.observations
        generation=$g;phases=$s.counts;pair=$s.state.gpu_pair_ms;mid=$s.state.gpu_mid_ms
        pacer=$s.state.pacer;target=$s.state.target_fps;regions=$s.state.regions}
    if ($s.kind -eq "moving") {
        $info.valid=$valid -and $s.counts.Count -eq 4 -and ($s.counts|Measure-Object -Minimum).Minimum -ge 3
    } else {
        $light=$s.light | Measure-Object -Minimum -Maximum -Average
        $info.low=$light.Minimum
        $info.high=$light.Maximum
        $info.mean=$light.Average
        $info.range=$light.Maximum-$light.Minimum
        if ($s.kind -eq 'hold') { $info.rawRange=$s.rawRange }
        $info.transitions=@($s.light | Where-Object {$_ -gt 32 -and $_ -lt 223}).Count
        $info.steps=@($s.light | ForEach-Object {[math]::Round($_/4)} | Sort-Object -Unique).Count
    }
    return $info
}
function Compare-Scenes($model,$original,$candidate) {
    $prefix="generation/$model"
    $regions=[ordered]@{
        'disocclusion'=@(12,12,65,45)
        'panning'=@(85,9,70,48)
        'repeat-texture'=@(9,71,80,40)
        'thin-edges'=@(103,69,78,45)
        'translucent-hud'=@(189,67,60,44)
        'manual-mask'=@(15,129,79,24)
        'static-hud'=@(165,12,79,36)
    }
    foreach ($a in $original) {
        $b=$candidate | Where-Object {$_.mode -eq $a.mode -and $_.kind -eq $a.kind}
        if (!$b) {continue}
        $r=Measure-Scene $a $model
        $c=Measure-Scene $b $model
        $case=switch ($a.kind) {
            "fade" {"fade"}
            "hold" {"static-hold"}
            "cut" {"hard-cut"}
            default {switch ($a.mode) {
                "soft" {"soft-blend"}
                "decisive" {"decisive-blend"}
                "straight" {"contrail"}
                default {$a.mode}
            }}
        }
        $id="$prefix/$case"
        $notes[$id]=@{reference=$r;candidate=$c}
        if (!$r.valid) {continue}
        if ($a.kind -ne "moving") {
            $qualify={
                param($m)
                switch ($a.kind) {
                    'hold' { $m.range -le 5 -and $m.cuts -eq 0 -and $m.mean -gt 90 -and $m.mean -lt 160 }
                    'fade' { $m.range -gt 120 -and $m.cuts -le 1 -and $m.steps -ge 18 }
                    'cut' { $m.range -gt 200 -and $m.cuts -ge 7 -and $m.transitions -eq 0 }
                }
            }
            if (& $qualify $r) {
                Set-Verdict $id ($c.valid -and (& $qualify $c) -and [math]::Abs($r.mean-$c.mean) -le 20)
            }
            continue
        }
        if (!$c.valid) {Set-Verdict $id $false;continue}
        # Test both directions of the clip. Each region must have texture,
        # moving endpoints, and a real intermediate frame distinct from both.
        $errors=@{}
        $match=$true
        foreach ($name in $regions.Keys) {
            $x,$y,$w,$h=$regions[$name]
            $inputDelta=[SceneSamples]::Compare($a.phase0,$a.phase2,$x,$y,$w,$h)
            $stats=@{input=$inputDelta;mean=0;p95=0;endpoint=0;separation=255;candidateSeparation=255}
            foreach ($p in 'phase0','phase2') {
                $endpoint=[SceneSamples]::Compare($a.$p,$b.$p,$x,$y,$w,$h)
                $stats.endpoint=[math]::Max([double]$stats.endpoint,$endpoint[0])
                foreach ($mid in 'phase1','phase3') {
                    $dist=[SceneSamples]::Compare($a.$p,$a.$mid,$x,$y,$w,$h)
                    $stats.separation=[math]::Min([double]$stats.separation,$dist[0])
                    $dist=[SceneSamples]::Compare($b.$p,$b.$mid,$x,$y,$w,$h)
                    $stats.candidateSeparation=[math]::Min([double]$stats.candidateSeparation,$dist[0])
                }
            }
            foreach ($mid in 'phase1','phase3') {
                $delta=[SceneSamples]::Compare($a.$mid,$b.$mid,$x,$y,$w,$h)
                $stats.mean=[math]::Max([double]$stats.mean,$delta[0])
                $stats.p95=[math]::Max([double]$stats.p95,$delta[1])
            }
            $errors[$name]=$stats
            $usable=$inputDelta[0] -ge 10 -and $inputDelta[2] -gt 70 -and $stats.separation -gt 4
            $ok=$stats.endpoint -le 4 -and $stats.mean -le 8 -and $stats.p95 -le 40 -and
                $stats.candidateSeparation -gt 4 -and $stats.mean -lt $stats.separation*0.5
            if ($name -eq 'manual-mask') {
                $ok=$ok -and $stats.mean -le 2 -and $stats.p95 -le 5 -and $c.regions -eq 3 -and $r.regions -eq 3
            }
            if ($a.mode -eq 'soft') {
                $notes["$prefix/$name"]=$stats
                if ($usable) {Set-Verdict "$prefix/$name" $ok}
            }
            if (!$usable -or !$ok) {$match=$false}
        }
        $notes[$id].errors=$errors
        $ratio=$c.generated/$c.frames
        $refRatio=$r.generated/$r.frames
        $throughput=[math]::Abs($ratio-$refRatio) -lt 0.35
        switch ($a.mode) {
            'soft' {
                if ($r.generation.blend -eq 'soft') { Set-Verdict $id ($c.generation.blend -eq 'soft' -and $match -and $throughput) }
                $notes["$prefix/smart"]=@{reference=$r;candidate=$c;smart=$b.state.smart;internal=$b.state.internal}
                if ($r.pair -gt 0 -and $r.mid -gt 0 -and $r.generation.height -eq 160) {
                    Set-Verdict "$prefix/smart" ($b.state.smart -and $b.state.internal -eq 360 -and
                        $c.pair -gt 0 -and $c.mid -gt 0 -and $throughput -and !$b.state.shed)
                }
            }
            'decisive' {
                if ($r.generation.blend -eq 'decisive') { Set-Verdict $id ($c.generation.blend -eq 'decisive' -and $match -and $throughput) }
            }
            'adaptive' {
                if ($r.target -eq 40 -and $refRatio -gt 1.1 -and $refRatio -lt 2.8) {
                    Set-Verdict $id ($c.target -eq 40 -and $throughput -and $ratio -gt 1.1 -and $ratio -lt 2.8 -and $c.cuts -eq 0)
                }
            }
            'pacer' {
                if ($r.pacer.factor -gt 1 -and $r.pacer.source_ms -gt 0 -and $refRatio -gt 0.8) {
                    Set-Verdict $id ($c.pacer.factor -eq $r.pacer.factor -and $throughput -and
                        [math]::Abs($r.pacer.source_ms-$c.pacer.source_ms) -lt 10)
                }
            }
            'straight' {
                $on=$original | Where-Object {$_.mode -eq 'soft' -and $_.kind -eq 'moving'}
                $test=$candidate | Where-Object {$_.mode -eq 'soft' -and $_.kind -eq 'moving'}
                if (!$on -or !$test -or !(Measure-Scene $on $model).valid -or !(Measure-Scene $test $model).valid) {continue}
                $enabled=$on.state.generation.contrail
                $refChange=[SceneSamples]::Compare($on.phase1,$a.phase1,10,10,230,110)[0]
                $change=[SceneSamples]::Compare($test.phase1,$b.phase1,10,10,230,110)[0]
                $notes[$id].change=@($refChange,$change)
                if (!$r.generation.contrail -and (($enabled -and $refChange -gt 1) -or (!$enabled -and $refChange -lt 2))) {
                    Set-Verdict $id (!$c.generation.contrail -and $test.state.generation.contrail -eq $enabled -and
                        [math]::Abs($refChange-$change) -lt 3 -and ($change -gt 1 -or !$enabled))
                }
            }
        }
    }
}
