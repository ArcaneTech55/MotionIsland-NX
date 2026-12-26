"""Tests mii_hair_closest on a PC: test_mii_hair.py <RFL_Res.dat> <compiled test_mii_hair>
Builds a ShapeMid.dat whose first 72 hairstyles come from a real parts file and whose 60 new ones are known styles
that were moved, thinned or mirrored; each must find the style it was made from."""
import gzip, os, random, struct, subprocess, sys, tempfile
res = open(sys.argv[1], "rb").read()
SHAPES, TABLE = 857, 0x6C

def items(sec):
    s = struct.unpack(">I", res[4 + sec * 4:8 + sec * 4])[0]
    c = struct.unpack(">H", res[s:s + 2])[0]
    t = struct.unpack(f">{c + 1}I", res[s + 4:s + 8 + 4 * c])
    b = s + 8 + 4 * c
    return [res[b + t[i]:b + t[i + 1]] for i in range(c)]

def mesh(d):
    """positions and triangles of one 'hair' item: magic, counts and lists, then draw commands"""
    at = 4
    n = struct.unpack(">H", d[at:at + 2])[0]
    if not n:
        return [], []
    pos = [struct.unpack(">3h", d[at + 2 + i * 6:at + 8 + i * 6]) for i in range(n)]
    at += 2 + n * 6
    k = struct.unpack(">H", d[at:at + 2])[0]
    at += 2 + k * 6
    tris, prims = [], d[at]
    at += 1
    for _ in range(prims):
        count, kind = d[at], d[at + 1]
        at += 2
        idx = [d[at + i * 2] for i in range(count)]
        at += count * 2
        if kind == 0x98:
            tris += [(idx[i], idx[i + 1], idx[i + 2]) for i in range(count - 2)]
        elif kind == 0xA0:
            tris += [(idx[0], idx[i + 1], idx[i + 2]) for i in range(count - 2)]
        else:
            tris += [tuple(idx[i:i + 3]) for i in range(0, count - 2, 3)]
    return pos, tris

def half(v):
    return struct.pack("<e", v / 256)

def shape(pos, tris):
    if not pos:
        return None
    p = b"".join(half(c) for v in pos for c in (*v, 256))
    n = struct.pack("<I", 511) * len(pos)
    t = b"".join(struct.pack("<3H", *x) for x in tris)
    raw = p + n + t
    return raw, [0, len(p), 0, 0, 0, len(p), len(n), 0, 0, 0, len(p) + len(n), len(t)]

random.seed(12)
hair = [mesh(d) for d in items(8)]
assert sum(bool(h[1]) for h in hair) > 60, "the parts file was not understood"
styles, truth = {i: h for i, h in enumerate(hair)}, {}
good = [i for i, h in enumerate(hair) if len(h[1]) > 20]
for s in range(72, 132):
    src, flip = random.choice(good), random.random() < 0.4
    pos, tris = hair[src]
    pos = [((-x if flip else x) + random.randint(-250, 250), y + random.randint(-250, 250), z + random.randint(-250, 250)) for x, y, z in pos]
    styles[s] = (pos, [t for t in tris if random.random() > 0.04])
    truth[s] = (src, flip)
table, blob, base = bytearray(SHAPES * 88), b"", TABLE + SHAPES * 88 + 2484 * 4
for s, (pos, tris) in styles.items():
    made = shape(pos, tris)
    if not made:
        continue
    raw, at = made
    packed = gzip.compress(raw, 1)
    struct.pack_into("<4I12I", table, (556 + s) * 88, base + len(blob), len(raw), len(packed), 0, *at)
    blob += packed
head = b"NFSR\1\0\0\0" + struct.pack("<I", base + len(blob))
data = head.ljust(TABLE, b"\0") + bytes(table) + bytes(2484 * 4) + blob
with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "shape.dat")
    open(path, "wb").write(data)
    out = subprocess.run([sys.argv[2], path], capture_output=True, text=True, check=True).stdout.split("\n")
right = mirrored = 0
twins = {i: {j for j in range(72) if hair[j] == hair[i]} for i in good}
for line in filter(None, out):
    s, found, flip = map(int, line.split())
    if s < 72:
        assert (found, flip) == (s, 0), f"style {s} changed"
        continue
    src, want = truth[s]
    ok = found in twins[src]
    right += ok
    mirrored += ok and bool(flip) == want
    if not ok:
        print(f"style {s}: made from {src}{' mirrored' if want else ''}, found {found}")
print(f"{right} of 60 found, {mirrored} with the right side")
sys.exit(right < 57)
