"""ops.py <file.raw|file.dksh>...: Maxwell instruction counts of compiled shaders and a cost estimate (conversions, interpolation and
special functions run at a quarter of the rate, uam emits no dual issue)."""
import collections, struct, sys
T = [("e30", "EXIT", 1), ("5080", "MUFU", 4), ("5ca8", "F2F", 4), ("4ca8", "F2F", 4), ("38a8", "F2F", 4), ("5cb0", "F2I", 4), ("4cb0", "F2I", 4), ("5cb8", "I2F", 4), ("4cb8", "I2F", 4),
     ("5c58", "FADD", 1), ("4c58", "FADD", 1), ("3858", "FADD", 1), ("3958", "FADD", 1), ("5c68", "FMUL", 1), ("4c68", "FMUL", 1), ("3868", "FMUL", 1), ("3968", "FMUL", 1),
     ("59", "FFMA", 1), ("49", "FFMA", 1), ("51a", "FFMA", 1), ("518", "FFMA", 1), ("519", "FFMA", 1), ("32", "FFMA", 1), ("33", "FFMA", 1), ("5b0", "XMAD", 1), ("5b1", "XMAD", 1), ("4e", "XMAD", 1), ("36", "XMAD", 1), ("51", "XMAD", 1),
     ("5c48", "SHL", 1), ("3848", "SHL", 1), ("5c2", "SHR/MNMX", 1), ("382", "SHR/MNMX", 1), ("5c1", "IADD", 1), ("4c1", "IADD", 1), ("381", "IADD", 1), ("391", "IADD", 1),
     ("5c60", "FMNMX", 1), ("4c60", "FMNMX", 1), ("386", "FMNMX", 1), ("5c98", "MOV", 1), ("4c98", "MOV", 1), ("3898", "MOV", 1), ("ef9", "LDC", 1), ("eed", "LDG", 1), ("efd", "LD attr", 1), ("eff", "ST attr", 1),
     ("5c4", "LOP", 1), ("384", "LOP", 1), ("c0", "TEX", 4), ("c2", "TEX", 4), ("d", "TEXS", 4), ("50b0", "NOP", 0), ("5c9", "RRO", 1)]
def name(w):
    h = f"{w >> 48:04x}"
    top6 = w >> 58; top8 = w >> 56
    if top8 & 0xF0 == 0xE0 and top8 in (0xE0, 0xE1): return "IPA", 4
    if top8 in (0x08, 0x09, 0x0A, 0x0B): return "FADD32I", 1
    if top8 in (0x0C, 0x0D, 0x0E, 0x0F): return "FFMA32I", 1
    if top8 in (0x1C, 0x1D): return "IADD32I", 1
    if top8 in (0x1E, 0x1F): return "FMUL32I", 1
    if h.startswith("010"): return "MOV32I", 1
    for p, n, c in T:
        if h.startswith(p): return n, c
    return "?" + h, 1
def ops(path):
    """Groups of 32 bytes: one control word, three instructions. The program header before them ends on such a border."""
    d = open(path, "rb").read(); end = d.rfind(struct.pack("<Q", 0xE30000000007000F))
    c = collections.Counter(); cost = 0
    for g in range(end - end % 32, 0, -32):
        words = struct.unpack_from("<4Q", d.ljust(end + 64, b"\0"), g)
        if words[0] >> 63 or g < 0x80 or (words[1] == 0 and words[2] == 0): break
        for i, w in enumerate(words[1:]):
            if g + 8 + 8 * i > end: continue
            n, k = name(w)
            if n != "NOP": c[n] += 1; cost += k
    return c, cost
if __name__ == "__main__":
    for p in sys.argv[1:]:
        c, cost = ops(p); print(f"{p.replace(chr(92),'/').split('/')[-1]}: {sum(c.values())} instructions, cost {cost}:", " ".join(f"{k}={v}" for k, v in c.most_common()))
