#!/usr/bin/env python3
"""Translate every supported ROM version found here with a package's own
builder, and check that its engine offers everything the result calls.

A release test-builds one ROM per game. The other versions are translated
from their own configurations and can call more of the engine: the Chinese
Lost Age could not be linked in 0.9.6 (issue 61). Translating takes seconds;
one small compile then lists the engine symbols each game's versions need.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
GAMES = {
    "The Broken Seal": ("rom_revisions.inc", "GoldenSunRecomp"),
    "The Lost Age": ("tla_rom_revisions.inc", "TLARecomp"),
}
ROM_FOLDERS = (ROOT / "ROMs", ROOT / "local/release-roms")
# The builder's block timing replaces these calls (block_timing.cpp).
REPLACED = {"arm_cond_passes", "runtime_tick"}
NAME = r"\b(?:g_\w+|(?:runtime_|bus_|arm_|gba_)\w+(?=\())"


def versions(game: str) -> dict[str, str]:
    """SHA-1 -> name of every supported version."""
    text = (ROOT / game / "src" / GAMES[game][0]).read_text(encoding="utf-8")
    return {sha1: name for name, sha1 in re.findall(
        r'^GSR_ROM_REVISION\("[a-z]+", "([^"]+)", "([0-9a-f]{40})"', text, re.M)}


def roms() -> dict[str, Path]:
    return {hashlib.sha1(path.read_bytes()).hexdigest(): path
            for folder in ROM_FOLDERS for path in sorted(folder.glob("*.gba"))}


def header_names(include: Path) -> set[str]:
    """Functions and variables the shipped headers declare."""
    text = "\n".join(path.read_text(encoding="utf-8") for path in include.glob("*.h"))
    text = re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S)
    return set(re.findall(NAME, text)) - REPLACED


def names_used(work: Path, known: set[str]) -> set[str]:
    used, word = set(), re.compile(NAME.encode())
    for source in (work / "gen").rglob("*.cpp"):
        used.update(word.findall(source.read_bytes()))
    return {name.decode() for name in used} & known


def symbols_needed(names: set[str], include: Path, args, work: Path) -> set[str]:
    """What the linker looks up when game code uses these names. The compiler
    decides: many are inline functions that call something else."""
    probe = work / "probe.cpp"
    lines = ['#include "runtime_arm.h"', "const void* const gsr_probe[] = {"]
    for name in sorted(names):
        lines += [f"#ifndef {name}", f"    (const void*)&{name},", "#endif"]
    probe.write_text("\n".join(lines + ["};"]) + "\n", encoding="utf-8")
    subprocess.run([args.cxx, "-std=c++20", "-O0", "-fpermissive", "-w", "-DGBARECOMP_OUTLINE_BUS=1",
                    f"-I{include}", "-c", probe, "-o", probe.with_suffix(".o")], check=True)
    return symbols(args.nm, "-u", probe.with_suffix(".o"))


def symbols(nm: str, *arguments) -> set[str]:
    text = subprocess.run([nm, "-P", *arguments], check=True, text=True,
                          capture_output=True).stdout
    return {line.split()[0].removeprefix("__imp_")
            for line in text.splitlines() if len(line.split()) > 1}


def engine_symbols(folder: Path, engine: str, nm: str) -> set[str]:
    library = folder / "builder/engine" / f"lib{engine}_api.a"
    if library.is_file():  # Windows: what the player's build links against
        return symbols(nm, library)
    return symbols(nm, "-D", "--defined-only", folder / engine)


def check(rom: Path, game: str, folder: Path, args) -> str:
    """Empty when this version's game code can be built with the package."""
    builder = folder / "builder"
    program = next(path for path in (builder / "gsr_builder.exe", builder / "gsr_builder")
                   if path.is_file())
    include = builder / "engine/include"
    with tempfile.TemporaryDirectory(prefix="gsr-versions-") as temporary:
        work = Path(temporary) / "work"
        # Wine maps the whole file system to Z:.
        start, prefix = ([args.wine], "Z:") if args.wine else ([], "")
        result = subprocess.run([*start, program, "--rom", f"{prefix}{rom}", "--work",
                                 f"{prefix}{work}", "--out", f"{prefix}{temporary}",
                                 "--generate-only"], text=True, capture_output=True)
        if result.returncode:
            problem = [line for line in result.stdout.splitlines() if line.startswith("@error")]
            return (problem or ["the builder stopped"])[0]
        needed = symbols_needed(names_used(work, header_names(include)), include, args, work)
    missing = {symbol for symbol in needed - engine_symbols(folder, GAMES[game][1], args.nm)
               if not symbol.startswith(("_", "."))}
    return f"the engine lacks {', '.join(sorted(missing))}" if missing else ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("package", type=Path, help="folder that holds games/")
    parser.add_argument("--cxx", default="g++", help="any C++20 compiler of this PC")
    parser.add_argument("--nm", default="nm", help="nm for that compiler and the package's engine")
    parser.add_argument("--wine", help="starts a Windows package's builder")
    args = parser.parse_args()
    found = roms()
    print("Checking every supported ROM version:", flush=True)
    failed = False
    # Each worker holds about 600 MB of game code on disk at a time.
    with ProcessPoolExecutor(max_workers=max(1, min(6, (os.cpu_count() or 1) // 2))) as pool:
        jobs = {(game, name): sha1 in found and pool.submit(
                    check, found[sha1], game,
                    args.package.resolve() / "games" / game, args)
                for game in GAMES for sha1, name in versions(game).items()}
        for (game, name), job in jobs.items():
            problem = job.result() if job else ""
            failed = failed or bool(problem)
            print(f"  {game}, {name}: " + (f"FAILED, {problem}" if problem else "ok" if job else
                  "NOT CHECKED, no ROM in ROMs or local/release-roms"), flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
