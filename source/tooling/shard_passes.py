#!/usr/bin/env python3
"""shard_passes.py <workspace> <build_shards> <order file>

Two of KartPadNX's source passes over the translated shards, for Resort (its own builder runs the first for Mario
Kart and the second for Retro Rewind only):
  inline-leaf-calls        copies small callees into the shards that call them, so clang can inline them at hot calls
  flat-guest-displacement  writes "register + constant" guest accesses as base + displacement, which tells the
                           compiler that different fields of one object do not overlap
Neither removes or reorders a guest instruction. Functions this port wraps at link time (--wrap) stay real calls: a
copied body would bypass the wrapper. Running it twice changes nothing."""
import importlib.util
import re
import sys
from pathlib import Path

ws, shards, order = (Path(a) for a in sys.argv[1:4])
FUNC = r"func_[0-9A-F]{8}"
wrapped = set(re.findall(FUNC, (ws / "switch/cmake/GraphicsLink.cmake").read_text(encoding="utf-8")))
for f in (ws / "build/wiicompiled-fpscr/runtime/src").rglob("*.cpp"):
    wrapped |= set(re.findall(r"__(?:wrap|real)_(" + FUNC + ")", f.read_text(encoding="utf-8", errors="replace")))


def load(name):
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), ws / "builder" / (name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


inline = load("inline-leaf-calls")
inline.wrap_symbols = lambda repo: set(wrapped)
sys.argv = [sys.argv[0], str(shards), "--hot-order", str(order)]
inline.main()
sys.argv = [sys.argv[0], str(shards)]
load("flat-guest-displacement").main()
