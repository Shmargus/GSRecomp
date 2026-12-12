#!/usr/bin/env python3
"""Build the AYN Thor edition of the Android app on macOS (or Linux).

    python3 scripts/android/build_thor_apk.py --release-apk <official.apk> [--install]

The Thor edition is the official app with a modified engine and Java layer:
dual-screen companion (party, Djinn, items, Psynergy bar and save states on
the bottom screen), Save/Load State hotkeys (L2/R2 by default), a Save States
page in the in-game menu, and an on-screen toast for both.

Instead of building everything (build_apk.py: Windows, an hour of LLVM, and
generated game code from the PC's ROM), this script reuses every file of an
official release APK that the edition does not change: Clang/lld for the
phone, both player builders, the translator, SDL, the launcher (libmain.so)
and the builder payload. It rebuilds only:

  libgs_engine.so   The Broken Seal's engine plug-in
  libtla_engine.so  The Lost Age's engine plug-in
  classes.dex       the Java activities (and SDL's)

The engines are compiled against stub corpora: the engine never calls
generated game code by name, so the forward-declaration headers can be
empty. The Lost Age's engine compiles in its RAM-image registry
(tla_reloc_images.inc), which must name exactly the images the phone's
builder makes; --tla-registry supplies one (see tla_registry_from_apk.py).

The app installs beside the official one (package io.github.shmargus.gsrecomp.thor)
and uses the same visible folder, /sdcard/Golden Sun Recompiled, so ROMs,
saves and save states are shared.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
TBS = ROOT / "The Broken Seal"
TLA = ROOT / "The Lost Age"
WORK = ROOT / "local" / "android" / "thor"

HOME = Path.home()
SDK = Path(os.environ.get("ANDROID_HOME") or HOME / "Library" / "Android" / "sdk")
NDK = SDK / "ndk" / "29.0.14206865"
HOST = "darwin-x86_64" if sys.platform == "darwin" else "linux-x86_64"
NDK_LLVM = NDK / "toolchains" / "llvm" / "prebuilt" / HOST
ANDROID_TOOLCHAIN = NDK / "build" / "cmake" / "android.toolchain.cmake"
BUILD_TOOLS = SDK / "build-tools" / "36.1.0"
ANDROID_JAR = SDK / "platforms" / "android-36" / "android.jar"
JDK = Path(os.environ.get("JAVA_HOME") or "/opt/homebrew/opt/openjdk@21")
SDL2_SOURCE = Path(os.environ.get("GSR_SDL2_SOURCE") or HOME / "Library" / "Android" / "src" / "SDL2-2.32.10")
MIN_SDK = 28
TARGET_SDK = 35
ABI = "arm64-v8a"

PACKAGE = "io.github.shmargus.gsrecomp.thor"
LABEL = "Golden Sun Thor"
KEYSTORE = ROOT / "local" / "android" / "gsrecomp-thor.keystore"
KEY_ALIAS = "gsrecomp-thor"
KEY_PASSWORD = "gsrecomp-thor"   # a sideload key: Android only needs the same one each time
OUTPUT = ROOT / "Releases" / "android" / "GoldenSunRecompiled-thor.apk"


def fail(message: str) -> None:
    print(f"\nThor build stopped: {message}", file=sys.stderr)
    sys.exit(1)


def run(cmd: list, **kwargs) -> subprocess.CompletedProcess:
    print("  >", " ".join(str(c) for c in cmd[:4]), "...", flush=True)
    result = subprocess.run([str(c) for c in cmd], **kwargs)
    if result.returncode != 0:
        fail(f"{Path(str(cmd[0])).name} failed (exit {result.returncode})")
    return result


def tool_env() -> dict:
    env = dict(os.environ)
    env["JAVA_HOME"] = str(JDK)
    env["PATH"] = str(JDK / "bin") + os.pathsep + env.get("PATH", "")
    return env


def ninja() -> str:
    found = shutil.which("ninja")
    if not found:
        fail("ninja is not on PATH (brew install ninja)")
    return found


# ---- stub corpora ------------------------------------------------------------

STUB_HEADER = "// Stub corpus (build_thor_apk.py): the engine needs no declarations.\n#pragma once\n"
STUB_SOURCE = "// Stub corpus (build_thor_apk.py).\n"


def stub_folder(folder: Path, *extra: str) -> None:
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "recompiled.h").write_text(STUB_HEADER, encoding="ascii")
    for name in ("dispatch_table.cpp", *extra):
        (folder / name).write_text(STUB_SOURCE, encoding="ascii")


def tbs_stub_corpus() -> Path:
    """Every folder TBS's CMakeLists checks under GSR_GAME_CODE_ROOT."""
    root = WORK / "stub_tbs"
    cmake = (TBS / "CMakeLists.txt").read_text(encoding="utf-8")
    names = set(re.findall(r'"\$\{GSR_GAME_CODE_ROOT\}/([A-Za-z0-9_]+)"', cmake))
    names.discard("stamps")
    names.discard("main")
    for name in sorted(names):
        stub_folder(root / name)
    for n in range(4):
        stub_folder(root / f"synth_dc8b_{n}")
    for n in range(5):
        stub_folder(root / f"synth_dc8c_{n}")
    stub_folder(root / "main", "symbol_map.cpp")
    stub_folder(root / "stamps", "stamp_registry.cpp")
    registry = (TBS / "config" / "usa" / "overlay-registry.inc").read_text(encoding="utf-8")
    for overlay in re.findall(r"^GSR_OVERLAY\(([a-z0-9_]+),", registry, re.M):
        stub_folder(root / f"overlay_{overlay}")
    return root


def tla_stub_corpus(registry: Path | None) -> Path:
    root = WORK / "stub_tla"
    stub_folder(root / "main", "symbol_map.cpp")
    (root / "reloc").mkdir(parents=True, exist_ok=True)
    if registry is None:
        fail("The Lost Age needs --tla-registry (its engine names the phone builder's RAM images)")
    shutil.copyfile(registry, root / "reloc" / "tla_reloc_images.inc")
    return root


# ---- engines -----------------------------------------------------------------

def android_cmake(source: Path, build: Path, extra: list) -> None:
    if (build / "build.ninja").exists():
        run(["cmake", "-S", source, "-B", build, *extra], stdout=subprocess.DEVNULL)
        return
    print(f"Configuring {build} ...")
    run(["cmake", "-S", source, "-B", build, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={ninja()}",
         f"-DCMAKE_TOOLCHAIN_FILE={ANDROID_TOOLCHAIN}",
         f"-DANDROID_ABI={ABI}", f"-DANDROID_PLATFORM=android-{MIN_SDK}",
         "-DANDROID_STL=c++_shared", "-DCMAKE_BUILD_TYPE=Release",
         f"-DGSR_ANDROID_SDL2_DIR={SDL2_SOURCE}", *extra])


def build_tbs_engine() -> Path:
    corpus = tbs_stub_corpus()
    build = WORK / "build_tbs"
    android_cmake(TBS, build, [
        "-DGSR_BUILD_LOCAL_RUNNER=ON", "-DGSR_SPLIT_GAME_CODE=ON", "-DGSR_ENABLE_LTO=OFF",
        "-DGSR_DEBUG_SYMBOLS=OFF", "-DGSR_GAME_CODE_OPT=-Og",
        f"-DGSR_GAME_CODE_ROOT={corpus}", f"-DGSR_GENERATED_DIR={corpus / 'main'}",
        f"-DGSR_OVERLAY_ROOT={corpus}", f"-DGSR_STAMPS_DIR={corpus / 'stamps'}"])
    print("Compiling The Broken Seal's engine ...")
    run([ninja(), "-C", build, "GoldenSunRecomp"])
    return build / "libgs_engine.so"


def build_tla_engine(registry: Path | None) -> Path:
    corpus = tla_stub_corpus(registry)
    build = WORK / "build_tla"
    android_cmake(TLA, build, [
        "-DTLA_SPLIT_GAME_CODE=ON", "-DTLA_ENABLE_LTO=OFF", "-DTLA_GAME_CODE_OPT=-Og",
        f"-DTLA_GENERATED_DIR={corpus / 'main'}"])
    print("Compiling The Lost Age's engine ...")
    run([ninja(), "-C", build, "TLARecomp"])
    return build / "libtla_engine.so"


# ---- the APK -------------------------------------------------------------------

def app_icon(res: Path) -> None:
    """As build_apk.py: the launcher logo as an adaptive icon, plus a small
    'THOR' band so the two apps can be told apart in the app drawer."""
    from PIL import Image, ImageDraw
    logo = Image.open(ROOT / "assets" / "launcher_logo.png").convert("RGBA")
    width = 270
    logo = logo.resize((width, round(logo.height * width / logo.width)), Image.LANCZOS)
    foreground = Image.new("RGBA", (432, 432), (0, 0, 0, 0))
    foreground.alpha_composite(logo, ((432 - logo.width) // 2, (432 - logo.height) // 2 - 18))
    draw = ImageDraw.Draw(foreground)
    band = (126, 300, 306, 336)
    draw.rounded_rectangle(band, radius=10, fill=(214, 168, 64, 255))
    try:
        from PIL import ImageFont
        font = ImageFont.load_default(size=28)
    except Exception:
        font = None
    draw.text(((band[0] + band[2]) / 2, (band[1] + band[3]) / 2), "THOR", fill=(10, 22, 32, 255),
              anchor="mm", font=font)
    (res / "drawable-xxxhdpi").mkdir(parents=True)
    foreground.save(res / "drawable-xxxhdpi" / "ic_launcher_foreground.png")
    banner_logo = Image.open(ROOT / "assets" / "launcher_logo.png").convert("RGBA")
    scale = min(260 / banner_logo.width, 132 / banner_logo.height)
    banner_logo = banner_logo.resize(
        (max(1, round(banner_logo.width * scale)), max(1, round(banner_logo.height * scale))),
        Image.LANCZOS)
    banner = Image.new("RGBA", (320, 180), (10, 22, 32, 255))
    banner.alpha_composite(banner_logo, ((320 - banner_logo.width) // 2, (180 - banner_logo.height) // 2))
    (res / "drawable-xhdpi").mkdir(parents=True)
    banner.save(res / "drawable-xhdpi" / "tv_banner.png")
    (res / "values").mkdir()
    (res / "values" / "colors.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
        '    <color name="ic_launcher_background">#0A1620</color>\n</resources>\n',
        encoding="utf-8")
    (res / "mipmap-anydpi").mkdir()
    (res / "mipmap-anydpi" / "ic_launcher.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
        '    <background android:drawable="@color/ic_launcher_background" />\n'
        '    <foreground android:drawable="@drawable/ic_launcher_foreground" />\n'
        '</adaptive-icon>\n', encoding="utf-8")


def ensure_keystore() -> None:
    if KEYSTORE.exists():
        return
    KEYSTORE.parent.mkdir(parents=True, exist_ok=True)
    run([JDK / "bin" / "keytool", "-genkeypair", "-keystore", KEYSTORE, "-alias", KEY_ALIAS,
         "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
         "-storepass", KEY_PASSWORD, "-keypass", KEY_PASSWORD,
         "-dname", "CN=Golden Sun Recompiled Thor sideload"], env=tool_env())


def package(release: zipfile.ZipFile, engines: dict[str, Path], version_name: str) -> Path:
    stage = WORK / "apk"
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "java").mkdir(parents=True)
    env = tool_env()
    print("Packing the APK ...")

    sources = [*sorted((HERE / "java").rglob("*.java")),
               *sorted((SDL2_SOURCE / "android-project" / "app" / "src" / "main" / "java").rglob("*.java"))]
    run([JDK / "bin" / "javac", "-source", "8", "-target", "8", "-nowarn",
         "-Xlint:-options", "-encoding", "UTF-8", "-bootclasspath",
         os.pathsep.join([str(ANDROID_JAR), str(BUILD_TOOLS / "core-lambda-stubs.jar")]),
         "-d", stage / "java", *sources], env=env)
    classes = stage / "classes.jar"
    with zipfile.ZipFile(classes, "w") as jar:
        for cls in sorted((stage / "java").rglob("*.class")):
            jar.write(cls, cls.relative_to(stage / "java").as_posix())
    run([BUILD_TOOLS / "d8", "--release", "--min-api", str(MIN_SDK),
         "--lib", ANDROID_JAR, "--output", stage, classes], env=env)

    manifest = (HERE / "AndroidManifest.xml.in").read_text(encoding="utf-8")
    (stage / "AndroidManifest.xml").write_text(
        manifest.replace("@PACKAGE@", PACKAGE).replace("@LABEL@", LABEL)
        .replace("@DEBUGGABLE@", "true"), encoding="utf-8")
    res = stage / "res"
    app_icon(res)
    compiled = stage / "res.zip"
    run([BUILD_TOOLS / "aapt2", "compile", "--dir", res, "-o", compiled])
    base = stage / "base.apk"
    run([BUILD_TOOLS / "aapt2", "link", "-o", base, "-I", ANDROID_JAR,
         "--manifest", stage / "AndroidManifest.xml",
         "--min-sdk-version", str(MIN_SDK), "--target-sdk-version", str(TARGET_SDK),
         "--version-code", str(int(time.time() // 60)),
         "--version-name", version_name, compiled])

    libs = stage / "lib"
    libs.mkdir()
    for info in release.infolist():
        if info.filename.startswith(f"lib/{ABI}/") and not info.is_dir():
            name = Path(info.filename).name
            if name in engines:
                continue
            (libs / name).write_bytes(release.read(info))
    for name, source in engines.items():
        if not source.exists():
            fail(f"missing {source}")
        run([NDK_LLVM / "bin" / "llvm-strip", "--strip-unneeded", "-o", libs / name, source])
    payload = stage / "payload.zip"
    payload.write_bytes(release.read("assets/payload.zip"))

    unsigned = stage / "unsigned.apk"
    shutil.copy(base, unsigned)
    with zipfile.ZipFile(unsigned, "a", zipfile.ZIP_DEFLATED) as apk:
        apk.write(stage / "classes.dex", "classes.dex")
        apk.write(payload, "assets/payload.zip", zipfile.ZIP_STORED)
        for lib in sorted(libs.iterdir()):
            apk.write(lib, f"lib/{ABI}/{lib.name}")
    aligned = stage / "aligned.apk"
    run([BUILD_TOOLS / "zipalign", "-P", "16", "-f", "4", unsigned, aligned])
    ensure_keystore()
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    run([BUILD_TOOLS / "apksigner", "sign", "--ks", KEYSTORE, "--ks-key-alias", KEY_ALIAS,
         "--ks-pass", f"pass:{KEY_PASSWORD}", "--key-pass", f"pass:{KEY_PASSWORD}",
         "--out", OUTPUT, aligned], env=env)
    run([BUILD_TOOLS / "apksigner", "verify", OUTPUT], env=env)
    return OUTPUT


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--release-apk", type=Path, required=True,
                        help="the official release APK whose other files are reused")
    parser.add_argument("--tla-registry", type=Path,
                        help="The Lost Age's tla_reloc_images.inc (tla_registry_from_apk.py)")
    parser.add_argument("--skip-tla", action="store_true",
                        help="keep the release's libtla_engine.so (no Thor features in The Lost Age)")
    parser.add_argument("--engines-only", action="store_true", help="compile the engines, no APK")
    parser.add_argument("--package-only", action="store_true", help="repack with the last engines")
    args = parser.parse_args()
    for path in (NDK, BUILD_TOOLS, ANDROID_JAR, JDK, SDL2_SOURCE, args.release_apk):
        if not path.exists():
            fail(f"missing {path}")
    WORK.mkdir(parents=True, exist_ok=True)
    engines: dict[str, Path] = {}
    if args.package_only:
        engines["libgs_engine.so"] = WORK / "build_tbs" / "libgs_engine.so"
        if not args.skip_tla:
            engines["libtla_engine.so"] = WORK / "build_tla" / "libtla_engine.so"
    else:
        engines["libgs_engine.so"] = build_tbs_engine()
        if not args.skip_tla:
            engines["libtla_engine.so"] = build_tla_engine(args.tla_registry)
    if args.engines_only:
        return
    with zipfile.ZipFile(args.release_apk) as release:
        apk = package(release, engines, "0.9.3-thor " + time.strftime("%Y-%m-%d %H:%M"))
    print(f"\nDone: {apk} ({apk.stat().st_size / (1 << 20):.0f} MB)")


if __name__ == "__main__":
    main()
