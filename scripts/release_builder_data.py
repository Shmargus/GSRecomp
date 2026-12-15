#!/usr/bin/env python3
"""Stage all verified cartridge revisions from their shared lists."""
import argparse
from pathlib import Path
import re
import shutil


def tbs_data(tbs, add) -> None:
    """The Broken Seal builder configs for every cartridge revision."""
    def language(source: Path, dest: str, extra: list[str]) -> None:
        for name in ["game_code_plan.txt", "main.toml", "overlay-registry.inc", *extra]:
            add(source / name, f"{dest}/{name}")
        for line in (source / "game_code_plan.txt").read_text(encoding="utf-8").splitlines():
            parts = line.split("#", 1)[0].split()
            if len(parts) >= 3 and parts[0] == "transient":
                add(source / parts[2], f"{dest}/{parts[2]}")
        for toml in sorted((source / "overlays").glob("*.toml")):
            add(toml, f"{dest}/overlays/{toml.name}")
    data = "games/The Broken Seal/builder/data"
    language(tbs / "config" / "usa", data, [])
    for code in later_revisions(tbs / "src" / "rom_revisions.inc"):
        language(tbs / "config" / code, f"{data}/{code}", ["overlay-sources.txt"])


def later_revisions(revision_list: Path) -> list[str]:
    """Every revision code after USA/Europe (languages, then patched ROMs)."""
    codes = re.findall(r'^GSR_ROM_REVISION\("([a-z]{2,4})"', revision_list.read_text(encoding="utf-8"), re.M)
    return codes[1:]


def tla_data(tla, add) -> None:
    data = "games/The Lost Age/builder/data"
    add(tla / "config" / "tla" / "main.toml", f"{data}/main.toml")
    for toml in sorted((tla / "config" / "tla" / "reloc").glob("*.toml")):
        add(toml, f"{data}/reloc/{toml.name}")
    for code in later_revisions(tla / "src" / "tla_rom_revisions.inc"):
        add(tla / "config" / code / "main.toml", f"{data}/{code}/main.toml")
        for toml in sorted((tla / "config" / code / "reloc").glob("*.toml")):
            add(toml, f"{data}/{code}/reloc/{toml.name}")


def stage(root, destination, game):
    def copy(source, name):
        target = destination / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)

    if game in ("both", "broken-seal"):
        tbs_data(root / "The Broken Seal", copy)
    if game in ("both", "lost-age"):
        tla_data(root / "The Lost Age", copy)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("game", choices=("both", "broken-seal", "lost-age"), default="both", nargs="?")
    args = parser.parse_args()
    stage(Path(__file__).resolve().parent.parent, args.destination, args.game)
