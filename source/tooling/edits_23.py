"""Version 2.2, both games: the version is written in one place (edits_20.VERSION) and shown by the program itself: in the
Homebrew Menu, which said 0.1.0 for every version, and on the Updates tab, which read a file an update could leave behind."""
import json
from pathlib import Path

from edits_18 import _change
from edits_20 import VERSION


def apply(ws):
    ws = Path(ws)
    full = VERSION if VERSION.count(".") == 2 else VERSION + ".0"
    page = json.loads((Path(__file__).resolve().parents[2] / "docs/install/version.json").read_text(encoding="utf8"))["version"]
    if page != full:
        raise SystemExit(f"docs/install/version.json says {page}, edits_20.py {full}")
    _change(ws / "switch/cmake/FullApp.cmake", [('AUTHOR "KartPad-NX" VERSION "0.1.0")', f'AUTHOR "mochi" VERSION "{full}")')], f'VERSION "{full}"')
    found = [p for p in ws.rglob("wsports_update.cpp") if "@BUILT@" in p.read_text(encoding="utf8")]
    for p in found:
        _change(p, [('"@BUILT@"', f'"{full}"')], f'"{full}"')
    if not found and not any(f'"{full}"' in p.read_text(encoding="utf8") for p in ws.rglob("wsports_update.cpp")):
        raise SystemExit("wsports_update.cpp not found")
