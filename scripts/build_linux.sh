#!/usr/bin/env bash
# Native developer launcher and Broken Seal build. Lost Age uses tla_build.sh.
# "check" only checks the tools for both games; it builds and writes nothing.
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
repo="$root/The Broken Seal"
tools="$repo/build/linux-tools"
build="$repo/build/gs011_opt"
python=${PYTHON:-python3}
jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-1}

case "${1:-}" in
    launcher|check) [[ $# == 1 ]] ;;
    broken-seal|generate-broken-seal) [[ $# == 2 && -f $2 ]] ;;
    *) echo "Usage: $0 check | launcher | {broken-seal|generate-broken-seal} ROM.gba" >&2; exit 2 ;;
esac || { echo "Select a supported Broken Seal ROM." >&2; exit 2; }
action=$1
export CC=${CC:-gcc} CXX=${CXX:-g++}
# GCC writes its link files here. /tmp is often a RAM disk; when it is full the link fails.
export TMPDIR=${TMPDIR:-/var/tmp}
missing=()
for program in "$CC" "$CXX" cmake ninja git pkg-config flock "$python"; do
    command -v "$program" >/dev/null || missing+=("$program")
done
if command -v "$CXX" >/dev/null && [[ $("$CXX" -dumpversion | cut -d. -f1) -lt 15 ]]; then
    missing+=("GCC 15 or newer")
fi
for library in sdl2 gl zlib; do
    pkg-config --exists "$library" 2>/dev/null || missing+=("$library development files")
done
if [[ $action == check ]]; then
    for module in unicorn capstone; do
        "$python" -c "import $module" 2>/dev/null || missing+=("Python $module (The Lost Age)")
    done
fi
if ((${#missing[@]})); then
    printf 'Missing build tool: %s\n' "${missing[@]}" >&2
    exit 1
fi
if [[ $action == check ]]; then echo 'The tools for both games and the launcher are ready.'; exit; fi

mkdir -p "$tools"
exec 9>"$tools/build.lock"
flock -n 9 || { echo 'A Broken Seal or launcher build is already running.' >&2; exit 1; }
cmake -S "$repo" -B "$tools" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DGSR_BUILD_LOCAL_RUNNER=OFF -DGSR_BUILD_DESKTOP_TOOLS=ON \
    -DGSR_LINUX_DEV_LAUNCHER=ON -DGSR_ENABLE_LTO=OFF
if [[ $action == launcher ]]; then
    cmake --build "$tools" --target GoldenSunCollection --parallel "$jobs"
    install -m 755 "$tools/GoldenSunCollection" "$root/GoldenSunLauncher"
    exit
fi

rom=$(realpath -- "$2")
sha=$(sha1sum "$rom" | cut -d' ' -f1)
build_work="$repo/local/gs011_linux_work"
generated="$build_work/gen"
corpus="$repo/local/gs011_block"
cmake --build "$tools" --target gsr_builder gba_recompile --parallel "$jobs"
"$tools/gsr_builder" --rom "$rom" --data "$repo/config" --work "$build_work" \
    --recompiler "$tools/gbarecomp_build/gba_recompile" --engine "$tools" --toolchain /usr --generate-only --jobs "$jobs"

"$python" "$root/scripts/block_timing.py" "$generated" "$corpus"
if [[ $action == generate-broken-seal ]]; then exit 0; fi
cmake -S "$repo" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    "-UGSR_TRANSIENT_*_DIR" "-UGSR_SYNTH_*_DIR" \
    -DGSR_BUILD_LOCAL_RUNNER=ON -DGSR_SPLIT_GAME_CODE=ON -DGSR_GAME_CODE_OPT=-Og \
    -DGSR_GAME_CODE_ROOT="$corpus" -DGSR_GENERATED_DIR="$corpus/main" \
    -DGSR_OVERLAY_ROOT="$corpus" -DGSR_STAMPS_DIR="$corpus/stamps" \
    -DGSR_GAME_ROM_SHA1="$sha" -DGSR_LTO_JOBS="$jobs"
printf 'rom_sha1=%s\ncorpus=gs011_linux_work/gen\n' "$sha" > "$repo/local/game_code_revision.txt"
record=("$root/scripts/developer_build_stamp.py" --root "$root" --game BrokenSeal
    --build-dir "$build" --snapshot "$build/collection-build-inputs.txt")
"$python" "${record[@]}" --begin
cmake --build "$build" --target GoldenSunRecomp GoldenSunGame --parallel "$jobs"
"$python" "${record[@]}" --finish
