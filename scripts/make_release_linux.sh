#!/usr/bin/env bash
# Combined Linux release: one root launcher/artwork and both game engines.
# Uses the existing local/gs011_block and TLA local/tla_linux_block corpora.
# --launcher-only updates the root launcher/artwork.
# --rom / --tla-rom (or GSR_ROM / TLA_ROM) select optional builder-test ROMs.
# --no-test skips both tests; --dev preserves developer-launcher updates.
# Linux builds and archive staging stay on the Linux filesystem so executable
# permissions survive. No ROM, BIOS, game DLL/SO or generated code ships.
set -euo pipefail

collection_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
repo="$collection_root/The Broken Seal"
engine="$collection_root/engine"
rom=${GSR_ROM:-}
tla_rom=${TLA_ROM:-}
version=${GSR_RELEASE_VERSION:-dev}
repository=${GSR_RELEASE_REPOSITORY:-Shmargus/GSRecomp}
test_build=1
dev=0
launcher_only=0
ashley_edition=0
release_progress=0
while [ $# -gt 0 ]; do
    case "$1" in
        --rom) rom=$2; shift 2 ;;
        --tla-rom) tla_rom=$2; shift 2 ;;
        --no-test) test_build=0; shift ;;
        --version) version=$2; shift 2 ;;
        --repository) repository=$2; shift 2 ;;
        --dev) dev=1; launcher_only=1; shift ;;
        --launcher-only) launcher_only=1; shift ;;
        --ashley-edition) ashley_edition=1; shift ;;
        --release-progress) release_progress=1; shift ;;
        *) echo "usage: $0 [--rom <path>] [--tla-rom <path>] [--no-test] [--version <GitHub release tag>] [--repository <owner/repo>] [--ashley-edition] [--launcher-only | --dev]" >&2; exit 2 ;;
    esac
done

release_stage() {
    if [ "$release_progress" = 1 ]; then
        printf '@release-stage %s: %s\n' "$progress_platform" "$1"
    fi
}
[[ "$version" =~ ^[A-Za-z0-9._-]+$ ]] || { echo "Version may only contain letters, digits, '.', '-' and '_'." >&2; exit 2; }
[[ "$repository" =~ ^[A-Za-z0-9-]+/[A-Za-z0-9_.-]+$ ]] || { echo 'Repository must be a GitHub owner/repository name.' >&2; exit 2; }
if [ "$ashley_edition" = 1 ] && [ "$launcher_only" = 1 ]; then
    echo "Ashley Edition needs a full release; turn off launcher only." >&2
    exit 2
fi

# The bug report service's address (The Broken Seal/tools/report_service) stays out of the
# public source, as in make_release.ps1: it is read from local/report_host.txt
# (one line, not in git) or $GSR_REPORT_HOST. Without it the launcher is built
# without Send report.
report_host=${GSR_REPORT_HOST:-}
if [ -z "$report_host" ] && [ -f "$repo/local/report_host.txt" ]; then
    report_host=$(head -n 1 "$repo/local/report_host.txt" | tr -d '\r[:space:]')
fi
[ -n "$report_host" ] ||
    echo "No local/report_host.txt: the launcher is built without Send report." >&2

# Build trees on the Linux file system: a Windows drive under WSL is slow.
work=${GSR_LINUX_WORK:-$HOME/gsr-linux-release}
build=$work/build-collection
tla_repo=$(cd "$repo/../The Lost Age" && pwd)
tla_build=$work/build-tla
tla_corpus=$tla_repo/local/tla_linux_block
corpus=$repo/local/gs011_block
# The ARM build (make_release_linux_arm64.sh runs this script on an emulated
# ARM Ubuntu) gets its own folder and "-arm64" names; the launcher's update
# check tells the two Linux zips apart by that word.
case "$(uname -m)" in
    x86_64) platform=linux; progress_platform='Linux x64' ;;
    aarch64) platform=linux-arm64; progress_platform='Linux ARM64' ;;
    *) echo "Unsupported machine: $(uname -m)" >&2; exit 1 ;;
esac
release_root=$collection_root/Releases/$platform
stage=$work/release
collection=$stage/"Golden Sun Recompiled"
out=$collection/games/"The Broken Seal"
tla_out=$collection/games/"The Lost Age"

# Every recursive cleanup must resolve inside the work or release directory.
work=$(realpath -m "$work")
release_root=$(realpath -m "$release_root")
[ "$work" != / ] && [ "$release_root" != / ] || { echo "Unsafe release path." >&2; exit 1; }
safe_remove() {
    local resolved
    resolved=$(realpath -m "$1")
    case "$resolved" in "$work"/*|"$release_root"/*) rm -rf -- "$resolved" ;;
        *) echo "Refusing to remove outside release directories: $resolved" >&2; exit 1 ;;
    esac
}
copy_collection() {
    local destination=$1
    mkdir -p "$destination/assets"
    install -m 755 -s "$build/GoldenSunCollection" "$destination/GoldenSunLauncher"
    for asset in launcher_logo.png cartridge_broken_seal.png cartridge_lost_age.png; do
        cp "$collection_root/assets/$asset" "$destination/assets/"
    done
}

# make: GCC runs the parallel LTO link (-flto=N) through it; without it the
# link falls back to one job at a time.
for tool in "${CC:-gcc-15}" "${CXX:-g++-15}" cmake ninja make objdump readelf ldd zip python3; do
    command -v "$tool" >/dev/null || { echo "Missing $tool." >&2; exit 1; }
done
cc=$(command -v "${CC:-gcc-15}")
cxx=$(command -v "${CXX:-g++-15}")
# Build and bundle the same compiler. Older GCC silently falls back to native
# calls instead of guaranteed jumps, reviving the map loader's stack overflow.
printf '%s\n' '#include "runtime_arm_types.h"' \
    '#if !defined(__GNUC__) || defined(__clang__) || __GNUC__ < 15' \
    '#error Linux releases require GCC 15 or newer for guaranteed tail transfers' \
    '#endif' 'void target(); void transfer() { GBARECOMP_TAIL_TRANSFER(target()); }' \
    | "$cxx" -std=c++20 -Og -Werror=attributes -I"$engine/src/armv4t" \
        -x c++ -c -o /dev/null -
[ -f "$corpus/main/dispatch_table.cpp" ] || {
    echo "Missing $corpus. Build The Broken Seal in Build Studio (or scripts/gs.ps1 -To recompile and" >&2
    echo "scripts/block_timing.py) on Windows first." >&2
    exit 1
}

if [ "$launcher_only" != 1 ]; then
[ -f "$tla_repo/local/tla_linux/main/dispatch_table.cpp" ] || {
    echo "Missing $tla_repo/local/tla_linux. Prepare The Lost Age Linux corpus first." >&2; exit 1;
}
# Rewrite the block-timing copy with the current block_timing.py and prelude,
# as tla_build.sh does, so it matches the engine being linked (a copy left
# from an older prelude references engine symbols that no longer exist).
# Unchanged files are skipped through the tool's cache.
for part in main reloc; do
    python3 "$collection_root/scripts/block_timing.py" \
        "$tla_repo/local/tla_linux/$part" "$tla_corpus/$part"
done
fi

# ---- 1. Engine, launcher, builder, translator ------------------------------
# The engine links against a library built from the block-timing corpus;
# only the engine ships. Players build their own library from their ROM.
# CMake clears cached project options when a compiler changes, then reruns
# with defaults. Reapply the same arguments once after that migration so the
# local runner, split library and release settings are not silently lost.
configure_release() {
    local cache=$1/CMakeCache.txt changed=0 spec key compiler previous
    shift
    if [ -f "$cache" ]; then
        for spec in "CMAKE_C_COMPILER=$cc" "CMAKE_CXX_COMPILER=$cxx"; do
            key=${spec%%=*}; compiler=${spec#*=}
            previous=$(sed -n "s/^$key:[^=]*=//p" "$cache" | head -1)
            if [ -n "$previous" ] &&
               [ "$(readlink -f "$previous")" != "$(readlink -f "$compiler")" ]; then
                changed=1
            fi
        done
    fi
    cmake "$@"
    if [ "$changed" = 1 ]; then cmake "$@"; fi
}
echo "Configuring $build"
configure_release "$build" -S "$repo" -B "$build" -G Ninja \
    "-DGBARECOMP_ROOT=$engine" \
    "-DCMAKE_C_COMPILER=$cc" "-DCMAKE_CXX_COMPILER=$cxx" \
    -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG" \
    "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG" \
    -DGSR_BUILD_LOCAL_RUNNER=ON \
    -DGSR_SPLIT_GAME_CODE=ON \
    -DGSR_GAME_CODE_OPT=-Og \
    "-DGSR_GAME_CODE_ROOT=$corpus" \
    "-DGSR_GENERATED_DIR=$corpus/main" \
    "-DGSR_OVERLAY_ROOT=$corpus" \
    "-DGSR_STAMPS_DIR=$corpus/stamps" \
    -DGSR_ENABLE_LTO=ON \
    -DGSR_DEBUG_SYMBOLS=OFF \
    "-DGSR_RELEASE_VERSION=$version" \
    "-DGSR_RELEASE_REPOSITORY=$repository" \
    "-DGSR_REPORT_HOST=$report_host" \
    "-DGSR_LINUX_DEV_LAUNCHER=$([ "$dev" = 1 ] && echo ON || echo OFF)" >/dev/null
if [ "$launcher_only" != 1 ]; then
dependency_source() {
    local name=$1 directory=$2 source vendored=$2
    source=$(sed -n -E "s/^FETCHCONTENT_SOURCE_DIR_${name}:(PATH|STRING)=//p" "$build/CMakeCache.txt" | head -1)
    if [ -n "$source" ] && [ -d "$source" ]; then printf '%s\n' "$source"; return; fi
    if [ "$name" = TOMLPLUSPLUS ]; then vendored=tomlpp; fi
    for source in "$build/_deps/$directory-src" "$engine/third_party/$vendored"; do
        if [ -d "$source" ]; then printf '%s\n' "$source"; return; fi
    done
    echo "The $name source directory is missing from the configured release dependencies." >&2; return 1
}
imgui_source=$(dependency_source IMGUI imgui)
toml_source=$(dependency_source TOMLPLUSPLUS tomlplusplus)
# A fresh release tree avoids stale absolute paths in the developer build.
# Use the existing Linux block corpus; never regenerate it through Windows.
configure_release "$tla_build" -S "$tla_repo" -B "$tla_build" -G Ninja \
    "-DGBARECOMP_ROOT=$engine" \
    "-DCMAKE_C_COMPILER=$cc" "-DCMAKE_CXX_COMPILER=$cxx" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    "-DCMAKE_CXX_FLAGS_RELWITHDEBINFO=-O2 -DNDEBUG" \
    "-DCMAKE_C_FLAGS_RELWITHDEBINFO=-O2 -DNDEBUG" \
    "-DTLA_GENERATED_DIR=$tla_corpus/main" \
    -DTLA_SPLIT_GAME_CODE=ON -DTLA_GAME_CODE_OPT=-Og \
    -DTLA_ENABLE_LTO=ON \
    "-DGSR_LINUX_DEV_LAUNCHER=$([ "$dev" = 1 ] && echo ON || echo OFF)" \
    "-DFETCHCONTENT_SOURCE_DIR_IMGUI=$imgui_source" \
    "-DFETCHCONTENT_SOURCE_DIR_TOMLPLUSPLUS=$toml_source" \
    "-DGSR_RELEASE_VERSION=$version" "-DGSR_REPORT_HOST=$report_host" \
    "-DGSR_RELEASE_REPOSITORY=$repository" >/dev/null
fi
if [ "$launcher_only" = 1 ]; then
    release_stage 'building the collection launcher'
    cmake --build "$build" --target GoldenSunCollection
    release_stage 'packing the launcher update'
    if [ "$dev" = 1 ]; then dest=$release_root/dev; name=GoldenSunLauncher-dev.zip
    else dest=$release_root; name=GoldenSunLauncher-$platform-$version.zip; fi
    # Zipped on the Linux file system so the launcher keeps its executable bit.
    zipdir=$work/launcher-zip
    safe_remove "$zipdir"; mkdir -p "$zipdir" "$dest"
    copy_collection "$zipdir"
    "$zipdir/GoldenSunLauncher" --check-update-package
    (cd "$zipdir" && zip -qr -9 "$name" GoldenSunLauncher assets)
    cp "$zipdir/$name" "$dest/"
    safe_remove "$zipdir"
    echo "Launcher: $dest/$name"
    exit 0
fi
echo "Building (the game code part takes a while the first time)"
# One generated game-code file peaks at 650 MB (measured: The Lost Age's recompiled_011.cpp,
# -Og). Ninja's default of one job per core plus two overran WSL's memory and
# stalled in swap, so run only as many jobs as the free memory holds.
available_mb=$(awk '/^MemAvailable:/ { print int($2 / 1024) }' /proc/meminfo)
jobs=$(( available_mb / 650 ))
[ "$jobs" -le "$(nproc)" ] || jobs=$(nproc)
[ "$jobs" -ge 1 ] || jobs=1
echo "Compiling with $jobs jobs (${available_mb} MB free)"
release_stage 'building The Broken Seal and launcher'
cmake --build "$build" --target GoldenSunRecomp GoldenSunCollection gsr_builder gba_recompile --parallel "$jobs"
release_stage 'building The Lost Age'
cmake --build "$tla_build" --target TLARecomp tla_builder gba_recompile --parallel "$jobs"
recompiler=$(find "$build" -name gba_recompile -type f -perm -u+x | head -1)
for f in "$build/GoldenSunRecomp" "$build/GoldenSunCollection" "$build/gsr_builder" "$recompiler"; do
    [ -x "$f" ] || { echo "Build output missing: $f" >&2; exit 1; }
done

# ---- 2. A clean release folder ---------------------------------------------
release_stage 'assembling game files and compiler'
safe_remove "$collection"
copy_collection "$collection"
builder=$out/builder
data=$builder/data
tc=$builder/toolchain
mkdir -p "$data/overlays" "$builder/engine/include" "$tc"
install -m 755 -s "$build/GoldenSunRecomp" "$out/"
if [ "$ashley_edition" = 1 ]; then
    cp "$collection_root/assets/ashley_edition/edition_badge.bmp" \
       "$collection_root/assets/ashley_edition/edition_badge.txt" "$out/"
fi
install -m 755 -s "$build/gsr_builder" "$recompiler" "$builder/"

usa=$repo/config/usa
cp "$usa/game_code_plan.txt" "$usa/main.toml" "$usa/overlay-registry.inc" "$data/"
sed 's/#.*//' "$usa/game_code_plan.txt" | while read -r kind _ toml _; do
    if [ "$kind" = transient ]; then cp "$usa/$toml" "$data/"; fi
done
cp "$usa"/overlays/*.toml "$data/overlays/"
# Every revision after USA/Europe in the revision list (the languages, then
# patched ROMs such as Reloaded) has its own measured configs.
later_revisions() { sed -n 's/^GSR_ROM_REVISION("\([a-z]*\)".*/\1/p' "$1" | tail -n +2; }
for language in $(later_revisions "$repo/src/rom_revisions.inc"); do
    localized=$repo/config/$language
    localized_data=$data/$language
    mkdir -p "$localized_data/overlays"
    cp "$localized/game_code_plan.txt" "$localized/main.toml" \
       "$localized/overlay-registry.inc" "$localized/overlay-sources.txt" "$localized_data/"
    sed 's/#.*//' "$localized/game_code_plan.txt" | while read -r kind _ toml _; do
        if [ "$kind" = transient ]; then cp "$localized/$toml" "$localized_data/"; fi
    done
    cp "$localized"/overlays/*.toml "$localized_data/overlays/"
done
python3 "$collection_root/scripts/stage_release_headers.py" "$engine" "$out"

# ---- 3. Trimmed GCC ----------------------------------------------------------
# This machine's GCC, relocated: GCC finds its programs, its own headers and
# libgcc relative to bin/g++, so the folder mirrors /usr. The C library side
# (glibc headers, crt files, libc.so) goes in sysroot/, which the builder
# passes as --sysroot. Exactly the files a compile of the generated code and
# a link of the library open are copied, as make_release.ps1 does on Windows.
echo "Assembling the compiler"
gxx_real=$(readlink -f "$cxx")
gcc_ver=$("$cxx" -dumpversion)
target=$("$cxx" -dumpmachine)
libexec=$(dirname "$("$cxx" -print-prog-name=cc1plus)")
gcclib=$(dirname "$("$cxx" -print-libgcc-file-name)")
case "$libexec" in /usr/libexec/gcc/*) ;; *) echo "Unexpected GCC layout: $libexec" >&2; exit 1 ;; esac
case "$gcclib" in /usr/lib/gcc/*) ;; *) echo "Unexpected GCC layout: $gcclib" >&2; exit 1 ;; esac

copied_list=$work/toolchain-files.txt
: > "$copied_list"
# tc_copy <host file>: copy to its place in the toolchain (content, not links).
tc_copy() {
    local src dst
    src=$(realpath -s "$1")
    case "$src" in
        /usr/lib/gcc/*|/usr/libexec/gcc/*) dst=$tc/${src#/usr/} ;;
        /usr/include/c++/*|/usr/include/$target/c++/*) dst=$tc/${src#/usr/} ;;
        /usr/include/*|/usr/lib/*|/usr/lib64/*) dst=$tc/sysroot$src ;;
        /lib/*|/lib64/*) dst=$tc/sysroot/usr$src ;;
        *) echo "Toolchain file outside /usr: $src" >&2; exit 1 ;;
    esac
    [ -e "$dst" ] && return 0
    mkdir -p "$(dirname "$dst")"
    cp -L "$src" "$dst"
    echo "$(readlink -f "$src")" >> "$copied_list"
}

mkdir -p "$tc/bin" "$tc/hostlib" "$tc/libexec/gcc/$target/$gcc_ver"
cp -L "$gxx_real" "$tc/bin/g++"
echo "$gxx_real" >> "$copied_list"
programs=("$tc/bin/g++")
for p in cc1plus collect2 lto-wrapper liblto_plugin.so; do
    tc_copy "$libexec/$p"
    programs+=("$tc/libexec/gcc/$target/$gcc_ver/$p")
done
# as and ld beside cc1plus: GCC looks there before PATH.
for p in as ld; do
    real=$(readlink -f "$(command -v "$p")")
    cp -L "$real" "$tc/libexec/gcc/$target/$gcc_ver/$p"
    echo "$real" >> "$copied_list"
    programs+=("$tc/libexec/gcc/$target/$gcc_ver/$p")
done
# Every non-glibc library those programs load, recursively (ldd is recursive).
for p in "${programs[@]}"; do
    ldd "$p" | awk '/=> \//{print $3}' | while read -r lib; do
        case "$(basename "$lib")" in
            libc.so*|libm.so*|libdl.so*|libpthread.so*|librt.so*|ld-linux*|libresolv.so*) ;;
            *) if [ ! -e "$tc/hostlib/$(basename "$lib")" ]; then
                   cp -L "$lib" "$tc/hostlib/"
                   echo "$(readlink -f "$lib")" >> "$copied_list"
               fi ;;
        esac
    done
done

# Headers: every system header any generated file can include. One file that
# includes every distinct #include line of the corpus, listed with -M.
probe=$work/probe
safe_remove "$probe"; mkdir -p "$probe"
python3 "$collection_root/scripts/release_include_lines.py" "$corpus" "$tla_corpus" > "$probe/all_includes.cpp"
cxxflags=(-O2 -g -DNDEBUG -std=c++20 -Og -g0 -DGBARECOMP_OUTLINE_BUS=1 -fPIC -fno-semantic-interposition)
"$cxx" "${cxxflags[@]}" -I"$builder/engine/include" -M "$probe/all_includes.cpp" \
    | tr -d '\\' | tr ' ' '\n' | grep '^/usr/' | sort -u | while read -r h; do tc_copy "$h"; done
# The builder's sample: a real generated file, through every header it opens.
for f in main/dispatch_table.cpp main/symbol_map.cpp main/recompiled_000.cpp stamps/stamp_registry.cpp; do
    [ -f "$corpus/$f" ] || continue
    "$cxx" "${cxxflags[@]}" -I"$corpus/main" -I"$builder/engine/include" -M "$corpus/$f" \
        | tr -d '\\' | tr ' ' '\n' | grep '^/usr/' | sort -u | while read -r h; do tc_copy "$h"; done
done

# The Lost Age's runtime header may open different system headers than The Broken Seal's.
for f in main/dispatch_table.cpp main/symbol_map.cpp main/recompiled_000.cpp; do
    [ -f "$tla_corpus/$f" ] || continue
    "$cxx" "${cxxflags[@]}" -I"$tla_corpus/main" -I"$engine/src/armv4t" -M "$tla_corpus/$f" \
        | tr -d '\\' | tr ' ' '\n' | grep '^/usr/' | sort -u | while read -r h; do tc_copy "$h"; done
done
for kind in recompiled.cpp dispatch_table.cpp expected.cpp; do
    src=$(find "$tla_corpus/reloc" -name "$kind" -type f -print -quit)
    [ -n "$src" ] || continue
    "$cxx" "${cxxflags[@]}" -I"$(dirname "$src")" -I"$engine/src/armv4t" -M "$src" \
        | tr -d '\\' | tr ' ' '\n' | grep '^/usr/' | sort -u | while read -r h; do tc_copy "$h"; done
done

# Link inputs: what ld opens for the builder's link (-t lists them).
printf 'extern "C" int gsr_probe() { return 1; }\n' > "$probe/probe.cpp"
"$cxx" "${cxxflags[@]}" -c "$probe/probe.cpp" -o "$probe/probe.o"
"$cxx" -shared -Wl,-Bsymbolic -Wl,-t -o "$probe/probe.so" "$probe/probe.o" 2>&1 \
    | sed -E 's/^\(?([^()]*)\)?.*$/\1/' | grep '^/' | grep -v "^$probe/" | sort -u \
    > "$probe/link_inputs.txt"
while read -r f; do if [ -f "$f" ]; then tc_copy "$f"; fi; done < "$probe/link_inputs.txt"
# The linker scripts among them name further files (libc.so -> libc.so.6,
# libc_nonshared.a, ld-linux); copy those too.
for script in $(grep -lE '^(GROUP|INPUT)' $(cat "$probe/link_inputs.txt") 2>/dev/null || true); do
    grep -oE '/[^ )]+' "$script" | while read -r f; do if [ -f "$f" ]; then tc_copy "$f"; fi; done
done
# The start and end files of a shared library, in case -t missed them.
tc_copy "$gcclib/crtbeginS.o"
tc_copy "$gcclib/crtendS.o"
# The linker scripts (libc.so, libm.so) name /lib/... and /lib64/..., which on
# a usrmerge system are links to /usr/lib. The release holds no links at all
# (a zip unpacked or copied through a USB stick or Windows drive loses them),
# so point the scripts at the real /usr/lib copies instead.
grep -rlI '^GROUP\|^INPUT' "$tc/sysroot" | while read -r script; do
    sed -i -E 's#(^|[ (])/lib(64)?/#\1/usr/lib\2/#g' "$script"
done

# The bundled compiler on its own: no /usr include or library dir may appear
# in its search lists.
search=$(LD_LIBRARY_PATH="$tc/hostlib" "$tc/bin/g++" --sysroot="$tc/sysroot" -E -v -x c++ /dev/null 2>&1 \
    | sed -n '/#include <...> search starts here:/,/End of search list./p')
if echo "$search" | grep -qE '^ /usr/'; then
    echo "The bundled compiler still searches the system headers:" >&2
    echo "$search" >&2
    exit 1
fi

# ---- 4. Notes for players and third-party notices ----------------------------
# dpkg may record a file under /lib or /usr/lib (usrmerge): ask for both.
packages=$(sort -u "$copied_list" | while read -r f; do
        dpkg -S "$f" 2>/dev/null || dpkg -S "${f#/usr}" 2>/dev/null || true
    done | cut -d: -f1 | tr ',' '\n' | sed 's/^ *//' | sort -u \
    | xargs -r dpkg-query -W -f='${Package} ${Version}\n' 2>/dev/null || true)
cat > "$out/THIRD_PARTY_NOTICES.txt" <<TXT
Third-party software in this folder
===================================

GoldenSunLauncher and the in-game menus use Dear ImGui (MIT license,
https://github.com/ocornut/imgui). The engine plays music mod FLAC files with
dr_flac (public domain or MIT No Attribution, https://github.com/mackron/dr_libs).
The game uses SDL2 (zlib license, https://www.libsdl.org/) from your system.

builder/toolchain holds unmodified binaries, headers and libraries from the
$(. /etc/os-release && echo "$PRETTY_NAME") packages listed below: GCC and
binutils under the GNU GPL version 3 (the GCC runtime libraries under the GCC
Runtime Library Exception); the GNU C Library under the GNU LGPL; GMP, MPFR
and MPC under the GNU LGPL; ISL under the MIT license; zlib under the zlib
license; zstd under the BSD license; Jansson under the MIT license. The
source code of each exact package version is available from the
distribution's archive (apt-get source <package>=<version>) and from us on
request.

Package versions:
$packages
TXT

# The Lost Age packages only its own config, translator, headers and engine.
tla_builder=$tla_out/builder
tla_recompiler=$(find "$tla_build" -name gba_recompile -type f -perm -u+x | head -1)
for f in "$tla_build/TLARecomp" "$tla_build/tla_builder" "$tla_recompiler"; do
    [ -x "$f" ] || { echo "The Lost Age output missing: $f" >&2; exit 1; }
done
mkdir -p "$tla_builder/data/reloc" "$tla_builder/engine/include"
install -m 755 -s "$tla_build/TLARecomp" "$tla_out/"
if [ "$ashley_edition" = 1 ]; then
    cp "$collection_root/assets/ashley_edition/edition_badge.bmp" \
       "$collection_root/assets/ashley_edition/edition_badge.txt" "$tla_out/"
fi
install -m 755 -s "$tla_build/tla_builder" "$tla_builder/gsr_builder"
install -m 755 -s "$tla_recompiler" "$tla_builder/"
cp "$tla_repo/config/tla/main.toml" "$tla_builder/data/"
cp "$tla_repo"/config/tla/reloc/*.toml "$tla_builder/data/reloc/"
for language in $(later_revisions "$tla_repo/src/tla_rom_revisions.inc"); do
    mkdir -p "$tla_builder/data/$language/reloc"
    cp "$tla_repo/config/$language/main.toml" "$tla_builder/data/$language/"
    cp "$tla_repo"/config/"$language"/reloc/*.toml "$tla_builder/data/$language/reloc/"
done
python3 "$collection_root/scripts/stage_release_headers.py" "$engine" "$tla_out"
cp -r "$tc" "$tla_builder/"
cp "$out/THIRD_PARTY_NOTICES.txt" "$collection/"
mkdir -p "$collection/licenses"
cp "$engine/LICENSE" "$collection/licenses/ENGINE_LICENSE.txt"
cp "$engine/THIRD_PARTY_ATTRIBUTION.md" "$collection/licenses/"
cp "$collection_root"/licenses/*-OFL.txt "$collection/licenses/"  # the Chinese and Japanese letters
printf '%s\n' 'The engine is copyright Matthew Stan and uses the PolyForm Noncommercial License 1.0.0. See ENGINE_LICENSE.txt and THIRD_PARTY_ATTRIBUTION.md.' > "$collection/licenses/README.txt"

# Player notes: one copy for both platforms (scripts/release/).
cp "$collection_root/scripts/release/README.txt" "$collection/"
mkdir -p "$collection/Music"
cp "$collection_root/scripts/release/MUSIC_README.txt" "$collection/Music/README.txt"

# Resolve a moved checkout's local ROM path without changing local settings.
resolve_test_rom() {
    python3 - "$1" "$2" <<'PY'
import json, pathlib, re, sys
repo = pathlib.Path(sys.argv[1])
specified = sys.argv[2]
if specified:
    candidate = pathlib.Path(specified)
    if not candidate.is_file():
        raise SystemExit(f"Test ROM does not exist: {candidate}")
    print(candidate.resolve())
else:
    try:
        value = json.loads((repo / 'config/local.json').read_text()).get('rom', '')
    except (OSError, ValueError):
        value = ''
    if re.match(r'^[A-Za-z]:[/\\]', value):
        value = '/mnt/' + value[0].lower() + value[2:].replace('\\', '/')
    candidate = pathlib.Path(value)
    if value and not candidate.is_absolute():
        candidate = repo / candidate
    if value and candidate.is_file():
        print(candidate.resolve())
    else:
        matches = list(repo.glob('*.gba'))
        if len(matches) == 1:
            print(matches[0].resolve())
PY
}

# ---- 5. Test: build the game code with only the release's own tools ---------
if [ "$test_build" = 1 ]; then
    release_stage 'testing both packaged builders'
    rom=$(resolve_test_rom "$repo" "$rom")
    tla_rom=$(resolve_test_rom "$tla_repo" "$tla_rom")
    scratch=$work/test
    safe_remove "$scratch"; mkdir -p "$scratch"
    # Hide the system compiler: its programs, headers and libgcc.
    hide=(/usr/include /usr/lib/gcc /usr/libexec/gcc)
    hide_files=()
    for p in "$cxx" "$cc" g++ gcc c++ cc as ld; do
        f=$(command -v "$p" || true); [ -n "$f" ] && hide_files+=("$(readlink -f "$f")")
    done
    test_game() {
        local source=$1 test_rom=$2 library=$3 name=$4 test_root=$scratch/game
        if [ -z "$test_rom" ]; then
            echo "No ROM available for $name: skipped its test build."; return
        fi
        safe_remove "$test_root"
        cp -a "$source" "$test_root"
        echo "Testing $name with only its packaged builder and compiler."
        if ! unshare -m bash -c '
            set -e
            for d in '"${hide[*]}"'; do mount -t tmpfs none "$d"; done
            for f in '"${hide_files[*]}"'; do mount --bind /dev/null "$f"; done
            "$1/builder/gsr_builder" --rom "$2"
        ' _ "$test_root" "$test_rom" | grep --line-buffered -E '^@(stage|error|done)' | sed -u 's/^@/  test: /'; then
            echo "The $name test failed. Log: $test_root/builder/work/build-log.txt" >&2; exit 1
        fi
        [ -f "$test_root/$library" ] || {
            echo "The $name test produced no $library. Log: $test_root/builder/work/build-log.txt" >&2; exit 1; }
        safe_remove "$test_root"
        echo "  $name builds its game from the ROM on its own."
    }
    test_game "$out" "$rom" libGoldenSunGame.so "The Broken Seal"
    test_game "$tla_out" "$tla_rom" libTLAGame.so "The Lost Age"
    safe_remove "$scratch"
fi

# ---- 6. The download ---------------------------------------------------------
release_stage 'creating the release archive'
stamp=$(date +%Y-%m-%d)
edition_suffix=
if [ "$ashley_edition" = 1 ]; then edition_suffix=-Ashley; fi
archive=$release_root/GoldenSunRecompiled-$platform$edition_suffix-$stamp.zip
mkdir -p "$release_root"
rm -f "$archive"
# Audit both games before the archive is assembled.
for forbidden in GoldenSunGame.dll TLAGame.dll libGoldenSunGame.so libTLAGame.so gssplash.jpg '*.gba' '*.sav' '*.state*' '*.ini' 'recompiled*.cpp' 'bios*.bin'; do
    hit=$(find "$collection" -type f -iname "$forbidden" -print -quit)
    [ -z "$hit" ] || { echo "Forbidden release file: $hit" >&2; exit 1; }
done
links=$(find "$collection" -type l)
if [ -n "$links" ]; then
    echo "The release must not contain links (they break when copied):" >&2
    echo "$links" >&2
    exit 1
fi
"$collection/GoldenSunLauncher" --check-update-package
(cd "$stage" && zip -qr -9 "$archive" "Golden Sun Recompiled")
safe_remove "$release_root/Golden Sun Recompiled"
cp -r "$collection" "$release_root/"
echo "Release folder: $release_root/Golden Sun Recompiled ($(du -sh "$collection" | cut -f1))"
echo "Download:       $archive ($(du -h "$archive" | cut -f1))"
