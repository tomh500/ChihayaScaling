# Each comparison uses one immutable revision. Check again before accepting its results.
function Assert-FluxReference($Spec) {
    # 夜测入口已在线核验。保留该轮的完整提交，避免远端更新导致跨版本采样。
    if ($env:CH_BENCH_PIN -and $env:CH_BENCH_PIN -eq $Spec.upstream) {
        $main=git -C "$PSScriptRoot/.." rev-parse --verify "$($Spec.upstream)^{commit}"
    } else {
        $main=git ls-remote --exit-code https://github.com/kldhsh123/FluxScale.git refs/heads/main
    }
    if ($LASTEXITCODE -or !$main) {throw 'Cannot verify FluxScale main on GitHub'}
    $head=($main -split '\s+')[0]
    if ($head -ne $Spec.upstream) {
        throw "FluxScale main is now $head. Review the changes and update Parity.json and the reference engine together."
    }
    if ($Spec.referenceBuild -and $Spec.referenceBuild -ne $head) {
        git -C "$PSScriptRoot/.." diff --exit-code --quiet $Spec.referenceBuild $head -- engine vendor ui Cargo.toml Cargo.lock build.rs
        if ($LASTEXITCODE) {throw 'Reference source changed after the selected build'}
    }
    $tree=git -C "$PSScriptRoot/.." rev-parse --verify "$($Spec.upstream):vendor/flyhigh"
    if ($LASTEXITCODE -or $tree -ne $Spec.fluxScaleVendorTree) {throw 'FluxScale vendor snapshot mismatch'}
}
