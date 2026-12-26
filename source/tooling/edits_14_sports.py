"""Wii Sports 1.4: the renderer, sound, save and exit work of Resort 1.3 and 1.4 at this game's addresses.

edits_14_sports.patch is made by make_edits_14_sports.py and applied last, on the finished staged tree of Wii Sports.
"""
import shutil
from pathlib import Path
import winpatch
HERE = Path(__file__).parent


def apply(ws):
    log, ok = winpatch.apply((HERE / "edits_14_sports.patch").read_bytes().decode("utf8", "surrogateescape"), ws)
    if not ok:
        raise SystemExit("edits_14_sports.patch:\n" + "\n".join(l for l in log.splitlines() if "FAILED" in l or "not found" in l))
    glsl = Path(ws) / "switch/deko/shaders/copy_fsh.glsl"  # new file: the patch leaves one line end too many for its checksum
    glsl.write_bytes(glsl.read_bytes().rstrip(b"\r\n") + b"\n")
    dksh = Path(ws) / "aio-prebuilt/dksh"
    shutil.copy(HERE / "edits_13_files/copy_fsh.dksh", dksh)  # the same shader as Resort's
    sums, line = dksh / "sources.sha256", (HERE / "edits_13_files/copy_fsh.sha256").read_text().strip()
    text = sums.read_text()
    if "copy_fsh" not in text:
        sums.write_text(text.rstrip("\n") + "\n" + line + "\n", newline="\n")
    print("edits 14 (Wii Sports):", log.count("patched "), "files")
