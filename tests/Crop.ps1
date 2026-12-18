# Supplemental 0.2.4 checks. These never add points to the fixed 200 cases.
param([Parameter(Mandatory)][string]$ReferenceEngine,
      [string]$Candidate=(& "$PSScriptRoot/Product.ps1"))
$ErrorActionPreference="Stop"
$spec=Get-Content "$PSScriptRoot/Parity.json" -Raw | ConvertFrom-Json
if ((Get-FileHash $ReferenceEngine).Hash -ne $spec.referenceSha256) { throw "Reference hash mismatch" }
. "$PSScriptRoot/Reference.ps1"
Assert-FluxReference $spec
Add-Type -AssemblyName System.Windows.Forms
$form=[Windows.Forms.Form]::new()
$form.Text="ChihayaScaling crop test"
$form.ClientSize=[Drawing.Size]::new(480,270)
$form.BackColor=[Drawing.Color]::MidnightBlue
$form.StartPosition="CenterScreen"
$form.TopMost=$true
function Read-CropResponse {
    $line=$engine.StandardOutput.ReadLineAsync()
    $timer=[Diagnostics.Stopwatch]::StartNew()
    while (!$line.Wait(10)) {
        [Windows.Forms.Application]::DoEvents()
        if ($timer.Elapsed.TotalSeconds -gt 12) { throw "No response" }
    }
    if (!$line.Result) { throw "Unexpected engine exit" }
    $line.Result | ConvertFrom-Json
}
function Invoke-CropCommand($request) {
    $engine.StandardInput.WriteLine(($request | ConvertTo-Json -Compress))
    $reply=Read-CropResponse
    if (!$reply.ok) { throw $reply.error.message }
    $reply.result
}
function Test-CropEngine($path,$reference) {
    $engine=[Diagnostics.Process]::new()
    $engine.StartInfo.FileName=(Resolve-Path $path).Path
    if (!$reference) { $engine.StartInfo.Arguments="--engine" }
    $engine.StartInfo.UseShellExecute=$false
    $engine.StartInfo.CreateNoWindow=$true
    $engine.StartInfo.RedirectStandardInput=$engine.StartInfo.RedirectStandardOutput=$true
    $engine.StartInfo.StandardOutputEncoding=[Text.Encoding]::UTF8
    $null=$engine.Start()
    try {
        if ((Read-CropResponse).event -ne "ready") { throw "Handshake failed" }
        foreach ($desktop in $false,$true) {
            $form.Activate()
            [Windows.Forms.Application]::DoEvents()
            $target=@{hwnd="$($form.Handle)";pid=$PID;dxgi=$desktop}
            $shot=Invoke-CropCommand ($target+@{command="snapshot"})
            $file=Get-Item -LiteralPath $shot.path
            if ($file.DirectoryName -ne [IO.Path]::TrimEndingDirectorySeparator([IO.Path]::GetTempPath()) -or
                $file.Name -notmatch "^fluxscale-crop-$($engine.Id)-\d+\.bmp$") { throw "Unexpected snapshot path" }
            try {
                $bmp=[Drawing.Bitmap]::new($file.FullName)
                if ($bmp.Width -ne $shot.width -or $bmp.Height -ne $shot.height -or
                    $bmp.GetPixel(200,150).ToArgb() -ne $form.BackColor.ToArgb()) { throw "Invalid snapshot" }
            } finally {
                if ($bmp) { $bmp.Dispose() }
                $file.Delete()
            }
            $size="$($shot.width)x$($shot.height)"
            if ($reference) { $sizes[$desktop]=$size }
            if ($sizes[$desktop] -ne $size) { throw "Snapshot size mismatch $size" }
            $renderers=if ($reference) {"FluxScale"} else {"dx12","dx11-enhanced","dx11"}
            foreach ($renderer in $renderers) {
                $form.Activate()
                $opts=$target+@{command="start";fg=$false;full=$false;crop=@(1000,2000,9000,8000);gpu_fallback=$false}
                if (!$reference) { $opts.renderer=$renderer }
                $null=Invoke-CropCommand $opts
                $timer=[Diagnostics.Stopwatch]::StartNew()
                do {
                    $form.BackColor=if ($form.BackColor -eq [Drawing.Color]::Orange) {[Drawing.Color]::MidnightBlue} else {[Drawing.Color]::Orange}
                    [Windows.Forms.Application]::DoEvents()
                    Start-Sleep -Milliseconds 40
                    $s=Invoke-CropCommand @{command="status"}
                    if ($s.state -eq "error" -or $timer.Elapsed.TotalSeconds -gt 15) { throw "Capture failed $renderer $($s.message)" }
                } until ($s.state -eq "running" -and $s.frames -gt 1)
                $result="$($s.width)x$($s.height)"
                if ($reference) { $outputs[$desktop]=$result }
                if ($result -ne $outputs[$desktop] -or $s.width -ge $shot.width -or $s.height -ge $shot.height -or
                    (!$reference -and $s.renderer -ne $renderer)) { throw "Wrong crop $renderer $size -> $result" }
                [pscustomobject]@{Engine=$renderer;DXGI=$desktop;Snapshot=$size;Output=$result}
                $null=Invoke-CropCommand @{command="stop"}
                $form.BackColor=[Drawing.Color]::MidnightBlue
                [Windows.Forms.Application]::DoEvents()
            }
        }
    } finally {
        $engine.StandardInput.Close()
        if (!$engine.WaitForExit(4000)) { $engine.Kill() }
        $engine.Dispose()
    }
}
$sizes=@{}
$outputs=@{}
try {
    $form.Show()
    [Windows.Forms.Application]::DoEvents()
    Test-CropEngine $ReferenceEngine $true
    Test-CropEngine $Candidate $false
    Assert-FluxReference $spec
} finally { $form.Dispose() }
