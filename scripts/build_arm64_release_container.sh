#!/usr/bin/env bash
# Build the existing portable Linux package under ARM64 Ubuntu on an x64 Linux host.
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
rom=$(realpath -- "$1")
tla_rom=$(realpath -- "$2")
shift 2
work="$root/local/build-studio/release-work-arm64"
report_host=${GSR_REPORT_HOST:-}
if [[ -z $report_host && -f "$root/The Broken Seal/local/report_host.txt" ]]; then
    report_host=$(head -n 1 "$root/The Broken Seal/local/report_host.txt")
fi
mkdir -p "$work"
export GSR_REPORT_HOST=$report_host
podman run --rm --arch arm64     --volume "$root:/collection:rw" --volume "$work:/work:rw"     --volume "$rom:/tmp/gsr-broken-seal.gba:ro" --volume "$tla_rom:/tmp/gsr-lost-age.gba:ro"     --env GSR_REPORT_HOST     --workdir /collection ubuntu:24.04 bash -c '
        set -e
        export DEBIAN_FRONTEND=noninteractive
        apt-get update -qq
        apt-get install -y -qq software-properties-common
        add-apt-repository -y ppa:ubuntu-toolchain-r/test
        apt-get install -y -qq gcc-15 g++-15 cmake ninja-build make binutils zip python3-numpy git             ca-certificates libsdl2-dev zlib1g-dev libgl-dev
        export CC=gcc-15 CXX=g++-15 GSR_LINUX_WORK=/work
        exec bash scripts/make_release_linux.sh --rom /tmp/gsr-broken-seal.gba --tla-rom /tmp/gsr-lost-age.gba "$@"
    ' _ "$@"
