"""make_edits_14_sports.py <baseline> : writes edits_14_sports.patch, Wii Sports 1.4, from what ws-wsports has over a staged
baseline (switch/, aurora-lib/, runtime/, GXAurora.h, copied right after `build_nx.py sports stage` without this patch).

It started as edits_13.patch (Resort's) with every address moved to this game's: from the two address maps, and for what
those lack from edits_14_sports.map, whose addresses were proven by comparing both programs word by word.
"""
import sys
from pathlib import Path
HERE = Path(__file__).parent
src = (HERE / "make_edits_13.py").read_text(encoding="utf8")
head, tail = src[:src.index("(extra).mkdir()")], '(HERE / "edits_14_sports.patch").write_bytes("".join(out).encode("utf8", "surrogateescape"))\nprint("files", len(out))\n'
head = head.replace('build/ws-wsr"', 'build/ws-wsports"').replace("shutil.rmtree(extra, ignore_errors=True)\n", "")
assert "ws-wsports" in head and "rmtree" not in head
exec(compile(head + tail, "make_edits_13.py (Wii Sports)", "exec"))
