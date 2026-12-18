# Each comparison uses one immutable revision. Check again before accepting its results.
function Assert-FluxReference($Spec) {
    $main=git ls-remote --exit-code https://github.com/kldhsh123/FluxScale.git refs/heads/main
    if ($LASTEXITCODE -or !$main) {throw 'Cannot verify FluxScale main on GitHub'}
    $head=($main -split '\s+')[0]
    if ($head -ne $Spec.upstream) {
        throw "FluxScale main is now $head. Review the changes and update Parity.json and the reference engine together."
    }
    $tree=git -C "$PSScriptRoot/.." rev-parse --verify "$($Spec.upstream):vendor/flyhigh"
    if ($LASTEXITCODE -or $tree -ne $Spec.fluxScaleVendorTree) {throw 'FluxScale vendor snapshot mismatch'}
}
