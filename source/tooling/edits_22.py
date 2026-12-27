"""After v2.0: faults the measuring version showed on the console, both games."""
import re
from pathlib import Path

from edits_18 import _change


def _matrix_choice(tree):
    """Which matrix each texture coordinate uses is one register. GXSetCurrentMtx and GXSetTexCoordGen2 only note it on the
    Wii (dirty bit 0x4000000); the library writes it at its next GXBegin, GXCallDisplayList, GXBeginDisplayList, GXFlush,
    GXSetDrawSync or GXDrawDone. A list the game calls with its own 0x40 command writes nothing. Here it was written at
    once. Resort draws the parked cars of Speed Slice with the register set by hand, then GXSetCurrentMtx, then such a list:
    the library's old note replaced the car's own choice, and its paint mask lay wherever the matrix last left there put it."""
    tree = Path(tree)
    gx, hle = tree / "aurora-main/lib/dolphin/gx/GXManage.cpp", tree / "runtime/src/hle/gx"
    _change(gx, [
        ("void __GXSetMatrixIndex(GXAttr matIdxAttr) {\n  if (matIdxAttr < GX_VA_TEX4MTXIDX) {\n",
         "// Noted here, written by GXFlushMatrixIndex at the points where the Wii's library writes it (edits_22.py).\n"
         "static bool sMatIdxNoted[2];\n\n"
         "static void write_matrix_index(bool a) {\n  if (a) {\n"),
    ], "sMatIdxNoted")
    raw = gx.read_bytes().decode("utf8")
    if "void GXFlushMatrixIndex" not in raw:
        nl = "\r\n" if "\r\n" in raw else "\n"
        text = raw.replace("\r\n", "\n")
        start = text.index("static void write_matrix_index(bool a) {")
        end = text.index("\n}\n", start) + 3
        text = (text[:end] +
                "\nvoid __GXSetMatrixIndex(GXAttr matIdxAttr) { sMatIdxNoted[matIdxAttr < GX_VA_TEX4MTXIDX ? 0 : 1] = true; }\n\n"
                'extern "C" void GXFlushMatrixIndex() {\n'
                "  if (sMatIdxNoted[0]) sMatIdxNoted[0] = false, write_matrix_index(true);\n"
                "  if (sMatIdxNoted[1]) sMatIdxNoted[1] = false, write_matrix_index(false);\n"
                "}\n" + text[end:])
        gx.write_bytes(text.replace("\n", nl).encode("utf8"))

        text = gx.read_bytes().decode("utf8").replace("\r\n", "\n")
        text, n = re.subn(r"\n(void (?:GXDrawDone|GXFlush)\((?:void)?\) \{\n)", r"\n\1  GXFlushMatrixIndex();\n", text)
        if n != 2:
            raise RuntimeError(f"{gx}: found {n} of GXDrawDone and GXFlush")
        at = text.index("#include")
        text = text[:at] + 'extern "C" void GXFlushMatrixIndex();\n' + text[at:]
        gx.write_bytes(text.replace("\n", nl).encode("utf8"))

    def insert(name, pattern, new, mark, declare='extern "C" void GXFlushMatrixIndex();\n'):
        path = hle / name
        raw = path.read_bytes().decode("utf8")
        nl = "\r\n" if "\r\n" in raw else "\n"
        text = raw.replace("\r\n", "\n")
        if mark in text:
            return
        text, n = re.subn(pattern, new, text)
        if n != 1:
            raise RuntimeError(f"{path}: found {n} times, expected once: {pattern}")
        if declare not in text:
            at = text.index("#include")
            text = text[:at] + declare + text[at:]
        path.write_bytes(text.replace("\n", nl).encode("utf8"))

    # While the game records a list the register is written at once, as before.
    insert("gx_transform.cpp", r"(GX_HLE_DEFER\(GX__SetCurrentMtx_\w+, id\); GXSetCurrentMtx\(id\);)",
           r"\1 if (IsDisplayListActive()) GXFlushMatrixIndex();", "if (IsDisplayListActive()) GXFlushMatrixIndex();")
    insert("gx_vertex.cpp", r"(    GXSetTexCoordGen2\(\(GXTexCoordID\)dc, [^\n]*\n)",
           r"\1    if (IsDisplayListActive()) GXFlushMatrixIndex();  // recorded" + "\n", "// recorded\n")
    insert("gx_vertex.cpp", r"(    ApplyAuroraVtxStateForBegin\(static_cast<GXVtxFmt>\(vf\)\);\n    g_hleGxState\.currentVtxFmt=\(GXVtxFmt\)vf;)",
           r"    GXFlushMatrixIndex();  // GXBegin" + "\n" + r"\1", "// GXBegin\n")
    insert("gx_vertex.cpp", r"(            GXBegin\(GX_TRIANGLESTRIP, GX_VTXFMT3, vertexCount\);\n)",
           r"            GXFlushMatrixIndex();  // GXDrawSphere" + "\n" + r"\1", "// GXDrawSphere\n")
    # The strip of SetupGP that is left out was a GXBegin too.
    text = (hle / "gx_vertex.cpp").read_bytes().decode("utf8")
    if "bool EfMatchBegin(" in text:
        insert("gx_vertex.cpp", r"(    g_efStep = 0;\n    CountTrack\(g_efStrips\);\n)",
               r"\1    GxHle::Submit([] { GXFlushMatrixIndex(); });  // SetupGP" + "\n", "// SetupGP\n")
    insert("gx_dl.cpp", r"(void GX__CallDisplayList_\w+\(uint32_t listAddr, uint32_t nbytes\) \{[^\n]*GX_HLE_DEFER\([^\n]*\n)",
           r"\1    if (!g_gxRawListCall && g_dlDepth == 0) GXFlushMatrixIndex();  // GXCallDisplayList" + "\n", "// GXCallDisplayList\n",
           'extern "C" void GXFlushMatrixIndex();\nbool g_gxRawListCall = false;  // the game\'s own 0x40 command (gx_fifo.cpp)\n')
    insert("gx_fifo.cpp", r"                (GX__CallDisplayList_\w+)\(listAddr, listSize\);\n",
           r"                struct Raw {" + "\n" + r"                    Raw() { g_gxRawListCall = true; }" + "\n"
           r"                    ~Raw() { g_gxRawListCall = false; }" + "\n" + r"                } raw;" + "\n"
           r"                \1(listAddr, listSize);" + "\n", "g_gxRawListCall = true", "extern bool g_gxRawListCall;\n")
    insert("gx_stubs.cpp", r"(void GX__SetDrawSync_\w+\(uint32_t token\) \{\n    \(void\)token;\n)",
           r"\1    GX_HLE_RUN({ GXFlushMatrixIndex(); });" + "\n", "GXFlushMatrixIndex(); });")
    insert("gx_init.cpp", r"(        if \(Memory::Read32\(gd \+ 0x5FCu\)\) GX__SetDirtyState_\w+\(\);\n)",
           r"        GXFlushMatrixIndex();  // GXBeginDisplayList" + "\n" + r"\1", "// GXBeginDisplayList\n")


def _alpha_in_blue(tree):
    """A picture with alpha has 6 bits for each of red, green, blue and alpha, one without has 8 for each colour, in the same
    24 bits: what is alpha in the first are the lowest 6 bits of blue in the second. Resort's depth of field switches the
    format for one draw, which ORs the fog of each point, colour 00003F, into the picture: that is alpha, the colours stay
    as they are. It then copies the alpha out. Here it became blue in the picture, seen in dark places such as the tunnel of
    Island Flyover as a blue upper left quarter, and the alpha the blur works with stayed as it was. Only a picture drawn
    with alpha and switched without being cleared is meant, and only OR, the operation the game uses."""
    gx, fb = Path(tree) / "aurora-main/lib/gx", Path(tree) / "aurora-main/lib/dolphin/gx/GXFrameBuffer.cpp"
    _change(gx / "gx.hpp", [
        ("  u8 pad1 : 4 = 0;\n", "  u8 alphaInBlue : 1 = 0; // the target is RGBA6, written as RGB8 (edits_22.py)\n  u8 pad1 : 3 = 0;\n"),
        ("  GXPixelFmt pixelFmt = GX_PF_RGB8_Z24;\n",
         "  GXPixelFmt pixelFmt = GX_PF_RGB8_Z24;\n"
         "  bool rgba6AsRgb8 = false; // the picture was drawn as RGBA6 and is now written as RGB8\n"
         "  void setPixelFmt(GXPixelFmt fmt) noexcept {\n"
         "    if (fmt != GX_PF_RGB8_Z24) rgba6AsRgb8 = false;\n"
         "    else if (pixelFmt == GX_PF_RGBA6_Z24) rgba6AsRgb8 = true;\n"
         "    pixelFmt = fmt;\n"
         "  }\n"),
    ], "alphaInBlue")
    _change(gx / "command_processor.cpp", [
        ("    g_gxState.pixelFmt = decode_pixel_fmt(g_gxState.bpRegCache[0x43], value);\n",
         "    g_gxState.setPixelFmt(decode_pixel_fmt(g_gxState.bpRegCache[0x43], value));\n"),
        ("    g_gxState.pixelFmt = decode_pixel_fmt(value, g_gxState.bpRegCache[0x42]);\n",
         "    g_gxState.setPixelFmt(decode_pixel_fmt(value, g_gxState.bpRegCache[0x42]));\n"),
    ], "setPixelFmt")
    _change(gx / "gx.cpp", [
        ("  config.colorUpdate = g_gxState.colorUpdate;\n",
         "  config.colorUpdate = g_gxState.colorUpdate;\n"
         "  if (g_gxState.rgba6AsRgb8 && g_gxState.blendMode == GX_BM_LOGIC && g_gxState.blendOp == GX_LO_OR) {\n"
         "    config.shaderConfig.alphaInBlue = 1;\n"
         "    config.pixelFmt = GX_PF_RGBA6_Z24;\n"
         "    config.dstAlpha = UINT32_MAX;\n"
         "    config.alphaUpdate = config.colorUpdate;\n"
         "  }\n"),
    ], "alphaInBlue")
    _change(gx / "shader.cpp", [
        ('    fragmentFn += "\\n    prev = vec4f(mix(prev.rgb, ubuf.fog.color.rgb, clamp(fogZ, 0.0, 1.0)), prev.a);";\n  }\n',
         '    fragmentFn += "\\n    prev = vec4f(mix(prev.rgb, ubuf.fog.color.rgb, clamp(fogZ, 0.0, 1.0)), prev.a);";\n  }\n'
         "  if (config.alphaInBlue) {\n"
         "    fragmentFn +=\n"
         '        "\\n    // 8 bits of red, green and blue as 6 of red, green, blue and alpha"\n'
         '        "\\n    let rgb8 = vec3u(round(clamp(prev.rgb, vec3f(0.0), vec3f(1.0)) * 255.0));"\n'
         '        "\\n    let bits = (rgb8.r << 16u) | (rgb8.g << 8u) | rgb8.b;"\n'
         '        "\\n    prev = vec4f(vec4u(bits >> 18u, (bits >> 12u) & 63u, (bits >> 6u) & 63u, bits & 63u)) / 63.0;";\n'
         "  }\n"),
    ], "alphaInBlue")
    _change(fb, [
        ("  if (!clear) {\n    return {};\n  }\n",
         "  if (!clear) {\n    return {};\n  }\n  g_gxState.rgba6AsRgb8 = false; // cleared: nothing of the old format is left\n"),
    ], "rgba6AsRgb8")


def apply_tree(tree):
    _matrix_choice(tree)
    _alpha_in_blue(tree)


def apply(ws):
    apply_tree(Path(ws) / "build/wiicompiled-fpscr")
