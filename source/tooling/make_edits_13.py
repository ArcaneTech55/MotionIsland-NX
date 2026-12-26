"""make_edits_13.py <baseline> : writes edits_13.patch and edits_13_files/ from what ws-wsr has over a staged baseline.

The baseline is a copy of the staged tree from before the work (switch/, aurora-lib/, runtime/, GXAurora.h). Files the
staging copies from the project itself (wsports_*, kpad_motion.h, motion_heading.h) stay out.
"""
import difflib, hashlib, shutil, sys
from pathlib import Path
HERE = Path(__file__).parent
WS = HERE.parents[1] / "build/ws-wsr"
BASE = Path(sys.argv[1])
FP = "build/wiicompiled-fpscr"
ROOTS = {"switch": "switch", "aurora-lib": f"{FP}/aurora-main/lib", "runtime/src": f"{FP}/runtime/src", "runtime/include": f"{FP}/runtime/include",
         "runtime/cmake": f"{FP}/runtime/cmake"}
OWN = ("wsports_", "resort_", "kpad_motion", "motion_heading", "GraphicsLink.cmake")
TEXT = {".cpp", ".h", ".hpp", ".c", ".cmake", ".glsl", ".txt", ".py", ".inc"}
out, extra = [], HERE / "edits_13_files"
shutil.rmtree(extra, ignore_errors=True)
def lines(p): return p.read_bytes().decode("utf8", "surrogateescape").replace("\r\n", "\n").split("\n") if p.exists() else []
def diff(old, new, name):
    a, b = lines(old), lines(new)
    if a == b: return
    head = f"a/{name}" if old.exists() else "/dev/null"
    text = [l if l.startswith(("---", "+++", "@@")) else l for l in difflib.unified_diff(a, b, head, f"b/{name}", n=3, lineterm="")]
    out.append("\n".join(text) + "\n"); print("patch", name, len(text))
for base, live in ROOTS.items():
    names = {p.relative_to(r).as_posix() for r in (BASE / base, WS / live) if r.exists() for p in r.rglob("*") if p.is_file()}
    for n in sorted(names):
        old, new = BASE / base / n, WS / live / n
        if Path(n).name.startswith(OWN) or not new.exists() or Path(n).suffix not in TEXT: continue
        if "third_party" in n or (old.exists() and old.stat().st_size == new.stat().st_size and old.read_bytes() == new.read_bytes()): continue
        diff(old, new, f"{live}/{n}")
inc = f"{FP}/aurora-main/include/dolphin/gx/GXAurora.h"
diff(BASE / "GXAurora.h", WS / inc, inc)
# The seed packer: refuses stage records without compiled code. Its baseline is the toolkit itself.
diff(HERE.parents[1] / "build/toolkit/builder/deko-training.py", WS / "builder/deko-training.py", "builder/deko-training.py")
(extra).mkdir()
shutil.copy(WS / "aio-prebuilt/dksh/copy_fsh.dksh", extra)
sums = (WS / "aio-prebuilt/dksh/sources.sha256").read_text().splitlines()
(extra / "copy_fsh.sha256").write_text(next(l for l in sums if "copy_fsh" in l) + "\n", newline="\n")
(HERE / "edits_13.patch").write_bytes("".join(out).encode("utf8", "surrogateescape"))
print("files", len(out))
