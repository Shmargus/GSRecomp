#!/usr/bin/env python3
"""Build a current developer build or player package with the Linux Build Studio."""
import argparse
from importlib.util import find_spec
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts"
PLATFORMS = ("windows", "linux", "linux-arm64", "android")


def run(*command):
    subprocess.run([str(arg) for arg in command], check=True, cwd=ROOT)


def require(command):
    if not shutil.which(command):
        raise ValueError(f"{command} is required for this build.")


def recipes(args):
    prepare = [
        ["bash", SCRIPT / "build_linux.sh", "generate-broken-seal", args.rom],
        ["bash", ROOT / "The Lost Age/scripts/tla_build.sh", "--rom", args.tla_rom, "--generate-only"],
    ]
    windows = [sys.executable, "-u", SCRIPT / "build_windows_cross.py"]
    android = [sys.executable, "-u", SCRIPT / "android/build_apk.py"]
    roms = ["--rom", args.rom, "--tla-rom", args.tla_rom]
    checks = []
    packages = []
    if "windows" in args.platform:
        mode = ["--developer"] if args.developer else []
        if args.launcher_only:
            mode.append("--launcher-only")
        if args.skip_builder_tests:
            mode.append("--skip-builder-tests")
        if args.ashley_edition:
            mode.append("--ashley-edition")
        checks.append(windows + mode + ["--check-tools"])
        packages.append(windows + mode + roms + ["--version", args.version])
    for target in ("linux", "linux-arm64"):
        if target not in args.platform:
            continue
        if args.developer:
            packages.extend([
                ["bash", SCRIPT / "build_linux.sh", "broken-seal", args.rom],
                ["bash", ROOT / "The Lost Age/scripts/tla_build.sh", "--rom", args.tla_rom],
                ["bash", SCRIPT / "build_linux.sh", "launcher"],
            ])
        else:
            options = ["--version", args.version, "--release-progress"]
            if args.launcher_only:
                options.append("--launcher-only")
            if args.skip_builder_tests:
                options.append("--no-test")
            if args.ashley_edition:
                options.append("--ashley-edition")
            if target == "linux-arm64" and platform.machine() != "aarch64":
                require("podman")
                if not Path("/proc/sys/fs/binfmt_misc/qemu-aarch64").is_file():
                    raise ValueError("Enable the host's QEMU AArch64 binfmt handler for Linux ARM64.")
                packages.append([
                    "bash", SCRIPT / "build_arm64_release_container.sh", args.rom, args.tla_rom, *options
                ])
            else:
                arm64_host = platform.machine() == "aarch64"
                if arm64_host != (target == "linux-arm64"):
                    raise ValueError(f"Select the Linux target matching this {platform.machine()} host.")
                packages.append(["bash", SCRIPT / "make_release_linux.sh", *roms, *options])
    if "android" in args.platform:
        mode = [] if args.developer else ["--release", "--release-progress"]
        checks.append(android + mode + ["--check-tools"])
        if args.developer:
            packages.append(android + mode + ["--version", args.version])
    needs_corpora = not args.launcher_only and (
        not args.developer or any(target != "linux" for target in args.platform)
    )
    return checks, prepare if needs_corpora else [], packages


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom", type=Path, required=True)
    parser.add_argument("--tla-rom", type=Path, required=True)
    parser.add_argument("--platform", choices=PLATFORMS, action="append", required=True)
    parser.add_argument("--version", default="dev")
    parser.add_argument("--developer", action="store_true")
    parser.add_argument("--launcher-only", action="store_true")
    parser.add_argument("--ashley-edition", action="store_true")
    parser.add_argument("--skip-builder-tests", action="store_true")
    args = parser.parse_args()
    os.environ.setdefault("CC", "gcc")
    os.environ.setdefault("CXX", "g++")
    args.rom, args.tla_rom = args.rom.resolve(), args.tla_rom.resolve()
    if not args.rom.is_file() or not args.tla_rom.is_file():
        parser.error("Choose a supported .gba file for each game.")
    if not re.fullmatch(r"[A-Za-z0-9._-]+", args.version):
        parser.error("Use letters, digits, periods, hyphens and underscores in the version.")
    if args.launcher_only and (args.developer or "android" in args.platform):
        parser.error("Launcher updates are available for the Windows and Linux release targets.")
    if args.developer and "linux-arm64" in args.platform:
        parser.error("Use a Linux ARM64 host for a native Linux ARM64 developer build.")
    if args.ashley_edition and (args.developer or args.launcher_only or set(args.platform) == {"android"}):
        parser.error("Ashley Edition requires a full desktop release.")
    if not args.developer and set(args.platform) != {"linux-arm64"} and find_spec("numpy") is None:
        parser.error("Install NumPy for the release ROM scan.")
    checks, prepare, packages = recipes(args)
    for check in checks:
        run(*check)
    for command in prepare:
        run(*command)
    for command in packages:
        run(*command)
    if "android" in args.platform and not args.developer:
        output = ROOT / "Releases/android"
        output.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="stage-", dir=output) as temporary:
            apk = Path(temporary) / "GoldenSunRecompiled.apk"
            run(sys.executable, "-u", SCRIPT / "android/build_apk.py", "--release", "--release-progress",
                "--version", args.version, "--output", apk)
            run(sys.executable, SCRIPT / "release_rom_scan.py", "--rom", args.rom, "--rom", args.tla_rom, apk)
            destination = output / f"GoldenSunRecompiled-{args.version}-android.apk"
            os.replace(apk, destination)
            print(f"Android package ready at {destination}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Build stopped ({error})")
