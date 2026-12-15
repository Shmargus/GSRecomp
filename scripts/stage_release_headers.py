#!/usr/bin/env python3
"""Stage the engine headers used by player builds and overlay self-healing."""

import argparse
from pathlib import Path
import shutil


HEADERS = {
    "builder/engine/include": (
        "src/armv4t/runtime_arm.h",
        "src/armv4t/runtime_arm_types.h",
    ),
    "overlay_toolchain/include": (
        "src/runtime/overlay_runtime_arm.h",
        "src/runtime/overlay_abi.h",
        "src/armv4t/runtime_arm_types.h",
    ),
}


def stage_headers(engine, game):
    for folder, sources in HEADERS.items():
        destination = game / folder
        destination.mkdir(parents=True, exist_ok=True)
        for source in sources:
            shutil.copyfile(engine / source, destination / Path(source).name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("game", type=Path)
    args = parser.parse_args()
    stage_headers(args.engine, args.game)

if __name__ == "__main__":
    main()
