"""console_wgsl.py <in dir> <out dir>: WGSL dumped by a PC build -> the text the console's generator writes.

Two things differ: the declaration of the vertex array offsets (switch/deko/gx_uniform_layout.hpp) and rint (edits_tev.py)."""
import re, sys
from pathlib import Path
src, out = map(Path, sys.argv[1:3]); out.mkdir(parents=True, exist_ok=True); n = 0
for f in src.glob("*.wgsl"):
    s = f.read_bytes().decode()
    s = s.replace("array_start: array<u32, 12>,", "array_start: array<vec4u, 3>,")
    s = re.sub(r"ubuf\.array_start\[(\d+)\]", lambda m: f"ubuf.array_start[{int(m[1]) // 4}].{'xyzw'[int(m[1]) % 4]}", s)
    s = s.replace("  return round(x * m);\n", "  return (x * m + ubuf.rint_bias.x) - ubuf.rint_bias.x;\n")
    (out / f.name).write_bytes(s.encode()); n += 1
print(n, "modules")
