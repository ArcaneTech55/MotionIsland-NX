"""KartPadNX 0.6.x renderer work (8b4721a..f2334e2, KawaiiBunga) merged with ours, and what Resort needed on top.

edits_13.patch is made by make_edits_13.py and applied last, on the finished staged tree of Resort.
"""
import shutil
from pathlib import Path
import winpatch
HERE = Path(__file__).parent


def apply(ws):
    log, ok = winpatch.apply((HERE / "edits_13.patch").read_bytes().decode("utf8", "surrogateescape"), ws)
    if not ok:
        raise SystemExit("edits_13.patch:\n" + "\n".join(l for l in log.splitlines() if "FAILED" in l or "not found" in l))
    glsl = Path(ws) / "switch/deko/shaders/copy_fsh.glsl"  # new file: the patch leaves one line end too many for its checksum
    glsl.write_bytes(glsl.read_bytes().rstrip(b"\r\n") + b"\n")
    dksh = Path(ws) / "aio-prebuilt/dksh"
    shutil.copy(HERE / "edits_13_files/copy_fsh.dksh", dksh)
    sums, line = dksh / "sources.sha256", (HERE / "edits_13_files/copy_fsh.sha256").read_text().strip()
    text = sums.read_text()
    if "copy_fsh" not in text:
        sums.write_text(text.rstrip("\n") + "\n" + line + "\n", newline="\n")
    print("edits 13:", log.count("patched "), "files")
