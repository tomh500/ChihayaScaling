#!/usr/bin/env bash
set -euo pipefail
umask 022
stage=$(mktemp -d /tmp/chihaya-package.XXXXXXXX)
trap 'rm -rf -- "$stage"' EXIT
case "$1" in
  portable)
    install -m755 "$2" "$stage/ChihayaScaling"
    install -m644 "$3/linux/strings.tsv" "$3/NOTICE.txt" "$3/ChihayaScaling-LICENSE.txt" "$3/LICENSE" "$stage/"
    install -m644 "$4/LICENSE" "$stage/NinaUI-LICENSE"
    tar --owner=0 --group=0 -czf ChihayaScaling-linux-x86_64.tar.gz -C "$stage" \
        ChihayaScaling strings.tsv NOTICE.txt ChihayaScaling-LICENSE.txt LICENSE NinaUI-LICENSE
    ;;
  deb)
    cpack -G DEB -B "$stage"
    cp "$stage"/*.deb .
    ;;
  *) exit 2 ;;
esac
