#!/usr/bin/env python3
"""Copies the companion runtime of Peanuts Native into upstream/, unchanged.

    python sync.py <peanuts-native checkout>

upstream/ is never edited by hand: what NXEmu needs on top of it lives beside it
(CMakeLists.txt, the project files, compat/, exports/), and patches/ holds the few
changes made to upstream's own files, applied after the copy (to be proposed upstream). upstream/ mirrors Peanuts
Native's dm/ folder, so the runtime's relative includes still resolve:

    upstream/include/core/mods      <- dm/peanuts/rt/mods (the lifted Eden Duo runtime, included as "core/mods/...")
    upstream/peanuts/rt             <- dm/peanuts/rt without mods/, test/ and its CMakeLists.txt
    upstream/peanuts/third_party    <- the parts of dm/peanuts/third_party the runtime uses
    upstream/gfx/vk_android/vka_readback.h  <- the texture readback request shim/shim_readback.cpp includes
"""
import pathlib
import shutil
import subprocess
import sys

THIRD_PARTY = ["ankerl", "astc", "bc_decoder", "nlohmann", "stb"]
RT_SKIP = {"mods", "test", "CMakeLists.txt"}
SINGLE_FILES = ["dm/gfx/vk_android/vka_readback.h", "LICENSE"]


def copy_tree(src: pathlib.Path, dst: pathlib.Path) -> None:
    shutil.copytree(src, dst, ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    source = pathlib.Path(sys.argv[1]).resolve()
    runtime = source / "dm" / "peanuts"
    if not (runtime / "rt" / "peanuts_rt.h").is_file():
        print(f"{source} is not a Peanuts Native checkout")
        return 1

    here = pathlib.Path(__file__).resolve().parent
    upstream = here / "upstream"
    if upstream.exists():
        shutil.rmtree(upstream)

    copy_tree(runtime / "rt" / "mods", upstream / "include" / "core" / "mods")
    rt = upstream / "peanuts" / "rt"
    rt.mkdir(parents=True)
    for item in (runtime / "rt").iterdir():
        if item.name in RT_SKIP:
            continue
        if item.is_dir():
            copy_tree(item, rt / item.name)
        else:
            shutil.copy2(item, rt / item.name)
    for name in THIRD_PARTY:
        copy_tree(runtime / "third_party" / name, upstream / "peanuts" / "third_party" / name)
    for name in SINGLE_FILES:
        target = upstream / pathlib.Path(name).relative_to("dm") if name.startswith("dm/") else upstream / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source / name, target)

    for patch in sorted((here / "patches").glob("*.patch")):
        result = subprocess.run(["git", "apply", "--whitespace=nowarn", str(patch)], cwd=upstream)
        if result.returncode != 0:
            print(f"{patch.name} no longer applies: update it against the new upstream")
            return 1

    commit = subprocess.run(["git", "-C", str(source), "rev-parse", "HEAD"],
                            capture_output=True, text=True).stdout.strip() or "unknown"
    (here / "upstream_version.txt").write_text(
        f"https://github.com/igawa6/peanuts-native\ncommit {commit}\n", encoding="utf-8")
    print(f"upstream/ now holds peanuts-native {commit}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
