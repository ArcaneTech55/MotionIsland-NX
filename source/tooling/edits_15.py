"""Version 1.5 of both games, on a staged v1.4 tree: ordered texture and palette updates (graphics15.py), native scene
work and a shorter graphics call path (performance15.py), the sound clock (audio15.patch), the sound on a thread of its own
(soundhost15.py) and fewer steps per draw in
the deko3d backend (draw15.patch). Motion lives in the projects' own platform/switch files.

build_nx.py applies it at the end of staging. On a tree that is already staged and translated:

    edits_15.py <sports|resort>     takes the files back to 1.4 (from the copy it made the first time), copies the
                                    project's platform files and applies 1.5; then `build_nx.py <game> configure`
"""
import filecmp
import shutil
import sys
from pathlib import Path

import graphics15
import performance15
import soundhost15
import winpatch

HERE = Path(__file__).resolve().parent
TOP = HERE.parents[1]
WC = "build/wiicompiled-fpscr"
# Where 1.5 changes something, and nothing else does after staging.
ROOTS = ("runtime/src", "runtime/include", "aurora-main/lib")
SWITCH = ("switch/cmake", "switch/src", "switch/deko")
TEXT = {".cpp", ".hpp", ".h", ".c", ".cc", ".inc", ".inl", ".cmake"}
GAMES = {"resort": ("wsr", "WiiSportsResort-NX"), "sports": ("wsports", "WiiSports-NX")}


def apply(ws):
    ws = Path(ws)
    for name in ("audio15.patch", "draw15.patch"):
        log, ok = winpatch.apply((HERE / name).read_text(encoding="utf8"), ws)
        if not ok:
            raise SystemExit(f"{name}:\n{log}")
    graphics15.apply(ws)
    performance15.apply(ws)
    soundhost15.apply(ws)
    print("edits 15: sound, draws, graphics, performance, sound thread")


def files(ws):
    for root in [f"{WC}/{r}" for r in ROOTS] + list(SWITCH):
        for f in (ws / root).rglob("*"):
            if f.is_file() and f.suffix in TEXT:
                yield f


def restage(game):
    """Files whose text does not change keep their dates, so only what 1.5 touched is compiled again."""
    project, folder = GAMES[game]
    ws, base = TOP / f"build/ws-{project}", TOP / f"work/v15/original/{project}"
    before = {f: f.read_bytes() for f in files(ws)}
    dates = {f: f.stat() for f in before}
    if not base.exists():
        for f in before:
            to = base / f.relative_to(ws)
            to.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(f, to)
    known = {ws / f.relative_to(base) for f in base.rglob("*") if f.is_file()}
    for f in set(before) - known:
        f.unlink()  # added by an earlier run of 1.5
    for f in known:
        old = base / f.relative_to(ws)
        if not f.exists() or not filecmp.cmp(old, f, shallow=False):
            shutil.copyfile(old, f)
    for f in sorted((HERE.parent / folder / "platform/switch").iterdir()):
        for sub in ("src", "include"):
            to = ws / WC / "runtime" / sub / f.name
            if to.exists() and to.read_bytes() != f.read_bytes():
                shutil.copyfile(f, to)
                print("project file:", f.name)
    apply(ws)
    import os
    changed = 0
    for f in files(ws):
        if before.get(f) == f.read_bytes():
            os.utime(f, ns=(dates[f].st_atime_ns, dates[f].st_mtime_ns))
        else:
            os.utime(f)
            changed += 1
            print("changed:", f.relative_to(ws).as_posix())
    print(changed, "files changed since the last build")


if __name__ == "__main__":
    restage(sys.argv[1])
