#!/usr/bin/env bash
# Build the Linux player package inside Ubuntu 24.04 (rootless Podman), so it
# runs on every distribution with that glibc or newer. Built on the PC itself
# it would need this PC's glibc, and on CachyOS also an AVX2 processor.
# Usage: build_linux_release_container.sh <amd64|arm64> <GS1 ROM> <TLA ROM> [make_release_linux.sh options]
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
arch=$1
rom=$(realpath -- "$2")
tla_rom=$(realpath -- "$3")
shift 3
case "$arch" in amd64|arm64) ;; *) echo "Unknown architecture: $arch" >&2; exit 2 ;; esac
work="$root/local/build-studio/release-work-$arch"
report_host=${GSR_REPORT_HOST:-}
if [[ -z $report_host && -f "$root/The Broken Seal/local/report_host.txt" ]]; then
    report_host=$(head -n 1 "$root/The Broken Seal/local/report_host.txt")
fi
mkdir -p "$work"
export GSR_REPORT_HOST=$report_host
# --cgroups=disabled keeps the container in Build Studio's own scope, so its
# limits and Stop reach the build. SYS_ADMIN (inside the user namespace only)
# lets the packaged-builder test hide the system compiler.
podman run --rm --arch "$arch" --cgroups=disabled --cap-add SYS_ADMIN \
    --volume "$root:/collection:rw" --volume "$work:/work:rw" \
    --volume "$rom:/tmp/gsr-broken-seal.gba:ro" --volume "$tla_rom:/tmp/gsr-lost-age.gba:ro" \
    --env GSR_REPORT_HOST \
    --workdir /collection docker.io/library/ubuntu:24.04 bash -c '
        set -e
        export DEBIAN_FRONTEND=noninteractive
        apt-get update -qq
        apt-get install -y -qq software-properties-common
        add-apt-repository -y ppa:ubuntu-toolchain-r/test
        apt-get install -y -qq gcc-15 g++-15 cmake ninja-build make binutils zip python3-numpy git \
            ca-certificates libsdl2-dev zlib1g-dev libgl-dev
        export CC=gcc-15 CXX=g++-15 GSR_LINUX_WORK=/work
        exec bash scripts/make_release_linux.sh --rom /tmp/gsr-broken-seal.gba --tla-rom /tmp/gsr-lost-age.gba "$@"
    ' _ "$@"
