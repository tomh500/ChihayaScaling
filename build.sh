#!/usr/bin/env bash
set -euo pipefail

if [[ $# -gt 1 || ${1:-g++} != g++ || $(uname -s) != Linux ]]; then
    echo 'Usage on Linux: bash build.sh g++ (for Windows use build.bat msvc)' >&2
    exit 2
fi
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
if [[ -z ${NINA_SOURCE:-} && -f "$root/build/nina-source.txt" ]]; then
    export NINA_SOURCE="$(<"$root/build/nina-source.txt")"
fi
if [[ -x "$root/build/VulkanSDK/glslang" ]]; then
    export PATH="$root/build/VulkanSDK:$PATH"
fi
exec bash "$root/BuildForLinux.sh"
