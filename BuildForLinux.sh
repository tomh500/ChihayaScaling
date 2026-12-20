#!/usr/bin/env bash
set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
nina="${NINA_SOURCE:-$root/../NinaUI}"
build="$root/build/linux"
if ! command -v g++ >/dev/null; then
    echo "Install g++ before building the Linux packages." >&2
    exit 1
fi
if [[ ! -f "$nina/CMakeLists.txt" ]]; then
    echo "Set NINA_SOURCE to the NinaUI source directory." >&2
    exit 1
fi
cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_COMPILER="$(command -v g++)" -DNINA_SOURCE="$(realpath "$nina")"
cmake --build "$build" --target portable deb --parallel "${JOBS:-$(nproc)}"
