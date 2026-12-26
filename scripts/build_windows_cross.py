#!/usr/bin/env python3
"""Build Windows binaries on Linux with MinGW and stage a developer build or release."""
import argparse
from datetime import date
import hashlib
from fnmatch import fnmatch
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from release_builder_data import stage
from stage_release_headers import stage_headers

ROOT = Path(__file__).resolve().parents[1]
GAMES = ("The Broken Seal", "The Lost Age")
TRIPLE = "x86_64-w64-mingw32"
RUNTIMES = ("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")


def run(*args, **kwargs):
    return subprocess.run([str(arg) for arg in args], check=True, **kwargs)


def checked(path, description):
    if not path.is_file():
        raise ValueError(f"{description} is missing ({path})")
    return path


def tool(name):
    path = shutil.which(name)
    if path is None:
        raise ValueError(f"Install {name} and place it on PATH.")
    return path


def copy(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, destination)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha1").hexdigest()


def wine_environment():
    env = os.environ | {"WINEDEBUG": "-all", "DISPLAY": "", "WAYLAND_DISPLAY": ""}
    env.setdefault("WINEPREFIX", str(ROOT / "local/build-studio/windows-wine"))
    return env


def wine(wine_exe, path, *args):
    run(wine_exe, path, *args, cwd=path.parent, env=wine_environment())


def wine_path(path):
    # Wine's standard Z: mapping gives the test builder an absolute path.
    return "Z:" + str(path.resolve()).replace("/", "\\")


def configure(source, build, options):
    run("cmake", "-S", source, "-B", build, "-G", "Ninja", *options)


def release_scan(rom, tla_rom, directory):
    run(sys.executable, ROOT / "scripts/release_rom_scan.py", "--rom", rom,
        "--rom", tla_rom, "--skip", "mingw64", directory)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom", type=Path)
    parser.add_argument("--tla-rom", type=Path)
    parser.add_argument("--version", default="dev")
    parser.add_argument("--sdk", type=Path, default=Path(os.environ.get("GSR_WINDOWS_SDK", ROOT / "local/windows/mingw64")))
    parser.add_argument("--player-package", type=Path, default=Path(os.environ.get(
        "GSR_WINDOWS_PLAYER_PACKAGE", ROOT / "local/windows/player-package")))
    parser.add_argument("--developer", action="store_true")
    parser.add_argument("--launcher-only", action="store_true")
    parser.add_argument("--ashley-edition", action="store_true")
    parser.add_argument("--skip-builder-tests", action="store_true")
    parser.add_argument("--check-tools", action="store_true")
    args = parser.parse_args()
    if args.developer and args.launcher_only:
        parser.error("Choose either a developer build or a launcher update.")
    if args.ashley_edition and (args.developer or args.launcher_only):
        parser.error("Ashley Edition requires a full player release.")
    if not re.fullmatch(r"[A-Za-z0-9._-]+", args.version):
        parser.error("Use a version tag containing letters, digits, dot, underscore or hyphen.")

    cc, cxx, rc, dlltool, nm = (tool(f"{TRIPLE}-{name}") for name in
                               ("gcc", "g++", "windres", "dlltool", "gcc-nm"))
    tool("cmake")
    tool("ninja")
    if int(run(cxx, "-dumpversion", text=True, capture_output=True).stdout.split(".")[0]) < 15:
        raise ValueError("The MinGW cross compiler must be GCC 15 or newer.")
    sdk = args.sdk.resolve()
    sdl = checked(sdk / "lib/libSDL2.dll.a", "MinGW SDL2 import library")
    checked(sdk / "include/SDL2/SDL.h", "MinGW SDL2 headers")
    zlib = sdk / "lib/libzlib1.dll.a"
    if not zlib.is_file():
        zlib = checked(sdk / "lib/libz.dll.a", "MinGW zlib import library")
    checked(sdk / "include/zlib.h", "MinGW zlib headers")
    zlib_dll = run(dlltool, "-I", zlib, text=True, capture_output=True).stdout.strip()
    if zlib_dll.lower() != "zlib1.dll":
        raise ValueError("Supply the MinGW import library for zlib1.dll used by the desktop updater.")
    dlls = [checked(sdk / "bin" / name, "Windows runtime DLL") for name in ("SDL2.dll", "zlib1.dll")]
    for name in RUNTIMES:
        filename = run(cxx, f"-print-file-name={name}", text=True, capture_output=True).stdout.strip()
        runtime = Path(filename)
        if not runtime.is_absolute():
            sysroot = run(cxx, "-print-sysroot", text=True, capture_output=True).stdout.strip()
            prefix = Path(cc).resolve().parent.parent
            candidates = [Path(sysroot) / "bin" / name, prefix / TRIPLE / "bin" / name]
            runtime = next((path for path in candidates if path.is_file()), candidates[-1])
        dlls.append(checked(runtime, "MinGW cross runtime DLL"))

    package = args.player_package.resolve()
    compiler = package / "games/mingw64"
    if not args.launcher_only:
        checked(compiler / "bin/g++.exe", "Windows player compiler from an unpacked GS Recomp release")
        checked(package / "THIRD_PARTY_NOTICES.txt", "Windows player compiler notices")
    wine_exe = tool("wine") if not args.developer else None
    if args.check_tools:
        print("Windows cross-build tools are ready.")
        return

    rom = checked(args.rom.resolve(), "Broken Seal ROM") if args.rom else None
    tla_rom = checked(args.tla_rom.resolve(), "Lost Age ROM") if args.tla_rom else None
    if not rom or not tla_rom:
        parser.error("Choose a supported ROM for each game.")
    gs, tla = (ROOT / game for game in GAMES)
    gs_code, tla_code = gs / "local/gs011_block", tla / "local/tla_linux_block"
    mode = "dev" if args.developer else ("launcher" if args.launcher_only else "release")
    work = ROOT / "local/build-studio" / f"windows-{mode}-work"
    gs_build, tla_build = work / "broken-seal", work / "lost-age"
    report_file = gs / "local/report_host.txt"
    report_host = os.environ.get("GSR_REPORT_HOST", "")
    if not report_host and report_file.is_file():
        report_host = report_file.read_text(encoding="utf-8").strip()
    options = [
        "-DCMAKE_SYSTEM_NAME=Windows", f"-DCMAKE_C_COMPILER={cc}", f"-DCMAKE_CXX_COMPILER={cxx}",
        f"-DCMAKE_RC_COMPILER={rc}", "-DCMAKE_BUILD_TYPE=Release",
        f"-DSDL2_INCLUDE_DIR={sdk / 'include/SDL2'}", f"-DSDL2_LIBRARY={sdl}",
        f"-DZLIB_INCLUDE_DIR={sdk / 'include'}", f"-DZLIB_LIBRARY={zlib}",
        f"-DGSR_RELEASE_VERSION={args.version}", f"-DGSR_REPORT_HOST={report_host}",
    ]
    jobs = os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL", "1")
    if args.launcher_only:
        gs_options = ["-DGSR_BUILD_LOCAL_RUNNER=OFF", "-DGSR_BUILD_DESKTOP_TOOLS=ON"]
        gs_targets = ["GoldenSunCollection"]
    else:
        gs_identity = checked(gs_code / "rom_identity/rom_identity.cpp", "Broken Seal generated ROM identity")
        tla_identity = checked(tla / "local/tla_linux/main/.complete", "Lost Age generated ROM identity")
        if f'"{digest(rom)}"' not in gs_identity.read_text(encoding="utf-8"):
            raise ValueError("Regenerate The Broken Seal for the selected ROM in Build Studio.")
        if digest(tla_rom) != tla_identity.read_text(encoding="ascii").strip():
            raise ValueError("Regenerate The Lost Age for the selected ROM in Build Studio.")
        gs_options = [
            "-DGSR_BUILD_LOCAL_RUNNER=ON", "-DGSR_SPLIT_GAME_CODE=ON", "-DGSR_GAME_CODE_OPT=-Og",
            f"-DGSR_GAME_CODE_ROOT={gs_code}", f"-DGSR_GENERATED_DIR={gs_code / 'main'}",
            f"-DGSR_GAME_ROM_SHA1={digest(rom)}", f"-DGSR_DLLTOOL={dlltool}", f"-DGSR_GCC_NM={nm}",
            f"-DGSR_LTO_JOBS={jobs}",
        ]
        gs_targets = ["GoldenSunCollection", "GoldenSunPlayer", "GoldenSunGame", "gsr_builder", "gba_recompile"]
    print("@release-stage Windows x64: building the launcher and The Broken Seal", flush=True)
    configure(gs, gs_build, options + gs_options + [
        f"-DGSR_RELEASE_LAUNCHER={'OFF' if args.developer else 'ON'}"])
    run("cmake", "--build", gs_build, "--parallel", jobs, "--target", *gs_targets)
    if not args.launcher_only:
        print("@release-stage Windows x64: building The Lost Age", flush=True)
        configure(tla, tla_build, options + [
            "-DTLA_SPLIT_GAME_CODE=ON", "-DTLA_GAME_CODE_OPT=-Og", f"-DTLA_GAME_ROM_SHA1={digest(tla_rom)}",
            f"-DTLA_DLLTOOL={dlltool}", f"-DTLA_GCC_NM={nm}", f"-DTLA_LTO_JOBS={jobs}",
            f"-DTLA_GENERATED_DIR={tla_code / 'main'}", "-DTLA_ENABLE_LTO=ON",
        ])
        run("cmake", "--build", tla_build, "--parallel", jobs, "--target",
            "TLAPlayer", "TLAGame", "tla_builder", "gba_recompile")

    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="stage-", dir=work) as temporary:
        root = Path(temporary)
        bundle = root / "Golden Sun Recompiled"
        copy(gs_build / "GoldenSunCollection.exe", bundle / "GoldenSunLauncher.exe")
        for asset in ("launcher_logo.png", "cartridge_broken_seal.png", "cartridge_lost_age.png"):
            copy(ROOT / "assets" / asset, bundle / "assets" / asset)
        for dll in dlls:
            copy(dll, bundle / dll.name)
        if not args.launcher_only:
            stage(ROOT, bundle, "both")
            for game, build, runner, engine, library, builder in (
                (GAMES[0], gs_build, "GoldenSunRecomp", "GoldenSunEngine", "GoldenSunGame", "gsr_builder"),
                (GAMES[1], tla_build, "TLARecomp", "TLAEngine", "TLAGame", "tla_builder"),
            ):
                destination = bundle / "games" / game
                for name in (f"{runner}.exe", f"{engine}.dll"):
                    copy(build / name, destination / name)
                if args.developer:
                    copy(build / f"{library}.dll", destination / f"{library}.dll")
                for dll in dlls:
                    copy(dll, destination / dll.name)
                if args.ashley_edition:
                    for asset in ("edition_badge.bmp", "edition_badge.txt"):
                        copy(ROOT / "assets/ashley_edition" / asset, destination / asset)
                copy(build / f"{builder}.exe", destination / "builder/gsr_builder.exe")
                copy(build / "gbarecomp_build/gba_recompile.exe", destination / "builder/gba_recompile.exe")
                stage_headers(ROOT / "engine", destination)
                copy(build / f"lib{runner}_api.a", destination / "builder/engine" / f"lib{runner}_api.a")
            shutil.copytree(compiler, bundle / "games/mingw64")
            copy(package / "THIRD_PARTY_NOTICES.txt", bundle / "THIRD_PARTY_NOTICES.txt")
            copy(ROOT / "engine/LICENSE", bundle / "licenses/ENGINE_LICENSE.txt")
            copy(ROOT / "engine/THIRD_PARTY_ATTRIBUTION.md", bundle / "licenses/THIRD_PARTY_ATTRIBUTION.md")
            for license_file in (ROOT / "licenses").glob("*-OFL.txt"):
                copy(license_file, bundle / "licenses" / license_file.name)
            copy(ROOT / "scripts/release/README.txt", bundle / "README.txt")
            copy(ROOT / "scripts/release/MUSIC_README.txt", bundle / "Music/README.txt")
        if args.developer:
            destination = ROOT / "local/build-studio/windows-dev"
            shutil.copytree(bundle, destination, dirs_exist_ok=True)
            print(f"Windows developer build ready at {destination}")
            return

        forbidden = ("*.gba", "*.sav", "*.state*", "*.ini", "recompiled*.cpp", "bios*.bin",
                     "goldensungame.dll", "tlagame.dll")
        for path in bundle.rglob("*"):
            if path.is_file() and any(fnmatch(path.name.lower(), pattern) for pattern in forbidden):
                raise ValueError(f"Forbidden file in the Windows player package ({path.name})")
        print("@release-stage Windows x64: checking the player package", flush=True)
        wine(wine_exe, bundle / "GoldenSunLauncher.exe", "--check-update-package")
        release_scan(rom, tla_rom, bundle)
        if not args.launcher_only and not args.skip_builder_tests:
            run(sys.executable, ROOT / "scripts/check_rom_versions.py", bundle, "--cxx", cxx,
                "--nm", nm, "--wine", wine_exe, env=wine_environment())
            for index, (test_rom, library) in enumerate(((rom, "GoldenSunGame.dll"), (tla_rom, "TLAGame.dll"))):
                test = root / f"test-{index}"
                test.mkdir()
                builder = bundle / "games" / GAMES[index] / "builder/gsr_builder.exe"
                wine(wine_exe, builder, "--rom", wine_path(test_rom), "--out", wine_path(test),
                     "--work", wine_path(test / "work"))
                checked(test / library, "Test build game library")
        output = ROOT / "Releases/windows"
        output.mkdir(parents=True, exist_ok=True)
        if args.launcher_only:
            archive = shutil.make_archive(str(root / "package"), "zip", bundle)
            name = f"GoldenSunLauncher-windows-{args.version}.zip"
        else:
            archive = shutil.make_archive(str(root / "package"), "zip", root, bundle.name)
            edition = "-Ashley" if args.ashley_edition else ""
            name = f"GoldenSunRecompiled-windows{edition}-{args.version}-{date.today().isoformat()}.zip"
        os.replace(archive, output / name)
        print(f"Windows package ready at {output / name}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Windows build stopped ({error})")
