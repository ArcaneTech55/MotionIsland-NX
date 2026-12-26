#!/usr/bin/env python3
"""Version 1.2 edits to the staged toolkit that both games need. Run by extra_edits.py after edits_11.py; each
edit is skipped when its marker is already there, so this file can also be run again on a staged tree:
    python edits_12.py <staged tree, e.g. build/ws-wsr>
"""
import hashlib
import re
import sys
from pathlib import Path

WS = Path(sys.argv[1])
AURORA = "build/wiicompiled-fpscr/aurora-main/lib/"
RUNTIME = "build/wiicompiled-fpscr/runtime/src/"


def edit(rel, marker, *pairs):
    path = WS / rel
    text = path.read_bytes().decode("utf8")
    if marker in text:
        return
    crlf = "\r\n" in text
    text = text.replace("\r\n", "\n")
    for old, new in pairs:
        found = len(re.findall(old, text)) if isinstance(old, re.Pattern) else text.count(old)
        if found != 1:
            sys.exit(f"{rel}: expected once, found {found}: {str(old)[:80]!r}")
        text = old.sub(new, text) if isinstance(old, re.Pattern) else text.replace(old, new)
    path.write_bytes((text.replace("\n", "\r\n") if crlf else text).encode("utf8"))


# ---- Memory leak ------------------------------------------------------------------------------------
# deko3d 0.5.0's CmdBuf::clear() puts only the newest control chunk (1 KiB) on its free list and forgets the
# others. A frame uses several, so both games lost about 15 MiB a minute: 685,000 blocks after one evening in
# Resort (kartpad-runtime.log, "most: 685788x1024"). The list is spliced here before the clear. The offsets are
# those of the library named below; another one stops the build instead of being guessed at.
DEKO3D = "bd99b3771ba5cad2900cf82137479a641f92d5c643a1537fd73c46499811cbe5"
lib = WS.parent / "tools/devkitpro/libnx/lib/libdeko3d.a"
if lib.is_file() and hashlib.sha256(lib.read_bytes()).hexdigest() != DEKO3D:
    sys.exit("libdeko3d.a is not the version recycle_control_chunks (edits_12.py) was written for")
edit("switch/deko/memory.cpp", "recycle_control_chunks",
     ("void frame_begin(uint64_t frame) {\n",
      "// deko3d 0.5.0: CmdBuf::clear() keeps the newest control chunk and loses the rest of the list. All of them go\n"
      "// to the free list here; submits have read them already (dkQueueSubmitCommands walks the list on the CPU).\n"
      "struct ControlChunk {\n    ControlChunk* next;\n    size_t size;\n};\n"
      "struct CmdBufHead {\n"
      "    void* device;\n    void* userData;\n    void* addMem;\n    uint32_t reservedWords;\n"
      "    bool hasFlushFunc, capturing;\n    ControlChunk *used, *free;\n};\n"
      "static_assert(offsetof(CmdBufHead, used) == 0x20 && offsetof(CmdBufHead, free) == 0x28);\n"
      "static void recycle_control_chunks(DkCmdBuf cmd) {\n"
      "    auto* head = reinterpret_cast<CmdBufHead*>(cmd);\n"
      "    if (!head->used || head->hasFlushFunc) return;\n"
      "    ControlChunk* tail = head->used;\n"
      "    while (tail->next) tail = tail->next;\n"
      "    tail->next = head->free;\n"
      "    head->free = head->used;\n"
      "    head->used = nullptr;\n"
      "}\n\n"
      "void frame_begin(uint64_t frame) {\n"),
     ("    dkCmdBufClear(R.cmd);\n", "    recycle_control_chunks(R.cmd);\n    dkCmdBufClear(R.cmd);\n"))
print("command buffer memory is used again")

# ---- Vertex storage -----------------------------------------------------------------------------------
# Slicing one object again and again in Speed Slice made pieces vanish. All pieces share four vertex arrays, and each
# one names them from the start, up to its own highest index: a new length every time, so the whole array was uploaded
# again for every piece and pass (measured: 32 uploads, 7.4 MB for 0.6 MB of data). At 8 MiB draws were left out.
# An array now goes up once; a piece that needs more of it adds only the new end.
path = WS / (AURORA + "gx/command_processor.cpp")
body = path.read_bytes().decode("utf8")
if "struct ArrayExtent" not in body:
    crlf = "\r\n" in body
    body = body.replace("\r\n", "\n")
    first = body.index("// A vertex array goes to the frame's storage once, however often")
    last = body.index("static const CachedIndexTemplate& cached_index_template(")
    body = body[:first] + """// A vertex array goes to the frame's storage once. The length of an array is the highest index of the draw, so draws
// that share one ask for it in many lengths: the longest upload serves the shorter ones, and a longer request adds only
// its new end to space kept behind it. The CPU may rewrite an array between two draws, so what is already there is
// compared with a copy kept here. If the storage is full anyway the draw is skipped instead of aborting.
struct ArrayExtent {
  uint8_t* dst = nullptr;
  u32 offset = 0;
  u32 capacity = 0;
  std::vector<uint8_t> copy;  // what the storage holds; reading that back would be slow
};
struct UploadedArray {
  uint64_t frame = ~0ull;
  u32 used = 0, next = 0;
  std::array<ArrayExtent, 4> extents;  // more than one only if the CPU rewrites the array during the frame
};

static gfx::Range push_array_once(const void* data, u32 size) {
  static absl::flat_hash_set<const void*> seen;  // uploaded once this frame, no copy kept
  static absl::flat_hash_map<const void*, std::unique_ptr<UploadedArray>> arrays;
  static uint64_t frame = ~0ull;
  if (frame != gfx::storage_frame()) {
    frame = gfx::storage_frame();
    seen.clear();
    if (arrays.size() > 256) arrays.clear();
  }
  const auto* bytes = static_cast<const uint8_t*>(data);
  // Most arrays are used by one draw a frame: those are only copied.
  if (seen.insert(data).second && gfx::storage_fits(size)) {
    return gfx::push_storage(bytes, size);
  }
  auto& slot = arrays[data];
  if (!slot) slot = std::make_unique<UploadedArray>();
  auto& array = *slot;
  if (array.frame != frame) {
    array.frame = frame;
    array.used = array.next = 0;
  }
  ArrayExtent* target = nullptr;
  for (u32 i = 0; i < array.used; ++i) {
    auto& extent = array.extents[i];
    const u32 have = static_cast<u32>(extent.copy.size());
    if (std::memcmp(extent.copy.data(), bytes, std::min(have, size)) != 0) continue;
    if (size > have) {
      if (size > extent.capacity) {
        target = &extent;  // same contents, no room left: it moves
        break;
      }
      std::memcpy(extent.dst + have, bytes + have, size - have);
      extent.copy.insert(extent.copy.end(), bytes + have, bytes + size);
    }
    return {extent.offset, size};
  }
  const u32 capacity = gfx::storage_fits(size_t{size} * 2) ? size * 2 : size;
  if (!gfx::storage_fits(capacity)) {
    static uint32_t warned = 0;
    if (warned++ % 500 == 0) {
      std::fprintf(stderr, "[gx] vertex storage full this frame: draw skipped (%u bytes, %u so far)\\n", size, warned);
    }
    return {};
  }
  if (target == nullptr) {
    if (array.used < array.extents.size()) {
      target = &array.extents[array.used++];
    } else {
      target = &array.extents[array.next];
      array.next = (array.next + 1) % array.extents.size();
    }
  }
  auto [buffer, range] = gfx::map_storage(capacity);
  target->dst = buffer.data();
  target->offset = range.offset;
  target->capacity = capacity;
  std::memcpy(target->dst, bytes, size);
  target->copy.assign(bytes, bytes + size);
  return {range.offset, size};
}

""" + body[last:]
    at = body.index("#include <")
    body = body[:at] + "#include <absl/container/flat_hash_set.h>\n#include <cstring>\n#include <memory>\n#include <vector>\n" + body[at:]
    path.write_bytes((body.replace("\n", "\r\n") if crlf else body).encode("utf8"))
print("vertex storage: a shared array is uploaded once, longer requests add their end")

# ---- EFB copies (Mii pictures, banners, effects) ------------------------------------------------------
# A copy lives on the GPU only; a CPU write to its address ends it. Whether the CPU had written there was judged
# from 64 sampled words, read on the GX HLE thread when it got to the call. By then the game may have written the
# next picture (the old copy then looked untouched and stayed over the new one), or the other way round. Now it is
# judged on the guest thread at the moment of the call, from every byte, and only the result is queued. The first
# and last word under a copy are also marked, as the console's own copy would overwrite them: without that, a game
# that clears a buffer which was already zero could not be told from one that only flushes its finished picture.
edit(RUNTIME + "hle/gx/gx_copy.cpp", "MarkCopyRam",
     ("#include <vector>\n\nnamespace {\n", "#include <vector>\n\n#include <xxhash.h>\n\nnamespace {\n"),
     (re.compile(r"uint64_t SampleCopyRam\(uint32_t canonical, uint32_t size\) \{\n.*?\n\}\n", re.S), lambda _: """uint64_t SampleCopyRam(uint32_t canonical, uint32_t size) {
    // A copy can straddle two host mappings (bowling's Mii textures cross 0x92000000), and one host pointer
    // for the whole range faulted past the first: each piece is looked up on its own.
    const uint32_t guest = canonical | 0x80000000u;
    uint64_t hash = size;
    if (size <= kSampledCopyBytes) {
        constexpr uint32_t kPiece = 0x1000;
        for (uint32_t offset = 0; offset < size;) {
            const uint32_t bytes = std::min(kPiece - ((guest + offset) & (kPiece - 1)), size - offset);
            const uint8_t* p = nullptr;
            try {
                p = Memory::GetPointer(guest + offset, bytes);
            } catch (...) {
            }
            if (p == nullptr) return 0;
            hash = XXH3_64bits_withSeed(p, bytes, hash);
            offset += bytes;
        }
        return hash;
    }
    const uint32_t step = (size / 256) & ~3u;
    for (uint32_t offset = 0; offset + 4 <= size; offset += step) {
        uint32_t word = 0;
        if (!Memory::TryRead32(guest + offset, word)) return 0;
        hash = (hash ^ word) * 1099511628211ull;
    }
    uint32_t last = 0;
    return Memory::TryRead32(guest + size - 4, last) ? (hash ^ last) * 1099511628211ull : 0;
}

// The console's copy overwrites this memory. Two words stand in for that, so a later clear shows even where the
// buffer was zero before. As pixels they are transparent or next to black in every copy format.
void MarkCopyRam(uint32_t canonical, uint32_t size) {
    constexpr uint32_t kMark = 0x00010001u;
    if (size < 1024) return;  // probe-sized copies are read back by the game
    (void)Memory::TryWrite32(canonical | 0x80000000u, kMark);
    (void)Memory::TryWrite32((canonical | 0x80000000u) + size - 4, kMark);
}
"""),
     ("    if (size <= kSampledCopyBytes) {\n        g_efbCopySamples[canonical] = SampleCopyRam(canonical, size);\n"
      "    } else {\n        g_efbCopySamples.erase(canonical);\n    }\n",
      "    MarkCopyRam(canonical, size);\n"
      "    // The mark must not look like a CPU write to a copy that shares these bytes.\n"
      "    const uint64_t from = canonical > g_largestEfbCopyDestination ? canonical - g_largestEfbCopyDestination : 0;\n"
      "    for (auto other = g_efbCopyDestinations.lower_bound(static_cast<uint32_t>(from));\n"
      "         other != g_efbCopyDestinations.end() && other->first < uint64_t{canonical} + size; ++other) {\n"
      "        if (uint64_t{other->first} + other->second > canonical)\n"
      "            g_efbCopySamples[other->first] = SampleCopyRam(other->first, other->second);\n"
      "    }\n"),
     ("                if (sampled->second == SampleCopyRam(it->first, it->second)) {\n",
      "                // A large copy is only sampled: a write to part of it may miss every sample.\n"
      "                const bool judged = it->second <= kSampledCopyBytes || (dirtyStart <= copyStart && dirtyEnd >= copyEnd);\n"
      "                const uint64_t now = judged ? SampleCopyRam(it->first, it->second) : 0;\n"
      "                if (now != 0 && sampled->second == now) {\n"),
     ("        GXDestroyCopyTex(GuestToHostPtr(copyAddr));\n    }\n}\n",
      "        if (GxHle::Deferring()) {\n"
      "            GxHle::Submit([copyAddr] { GXDestroyCopyTex(GuestToHostPtr(copyAddr)); });\n"
      "        } else {\n"
      "            GXDestroyCopyTex(GuestToHostPtr(copyAddr));\n"
      "        }\n    }\n}\n\n"
      "// The copy size as the guest set it last; g_texCopyState belongs to the GX HLE thread and lags behind.\n"
      "static struct { uint32_t width, height, format; } s_guestCopyDst;\n"
      "static void NoteGuestCopyDst(uint32_t w, uint32_t h, uint32_t f) {\n"
      "    if (!GxHle::OnHleThread()) s_guestCopyDst = {w & 0xFFFFu, h & 0xFFFFu, f};\n}\n"
      "static void NoteGuestCopy(uint32_t addr) {\n"
      "    if (!GxHle::OnHleThread())\n"
      "        RememberEfbCopyDestination(addr, GXGetTexBufferSize(static_cast<u16>(s_guestCopyDst.width),\n"
      "            static_cast<u16>(s_guestCopyDst.height), s_guestCopyDst.format, GX_FALSE, 0));\n}\n"),
     (re.compile(r"(extern \"C\" void GX__SetTexCopyDst_[0-9a-f]+\(uint32_t w, uint32_t h, uint32_t f, uint32_t m\) \{ )(?=GX_HLE_DEFER)"),
      r"\1NoteGuestCopyDst(w, h, f); "),
     (re.compile(r"(extern \"C\" void GX__CopyTex_[0-9a-f]+\(uint32_t da, uint32_t c\) \{ )(?=GX_HLE_DEFER)"),
      r"\1NoteGuestCopy(da); "),
     ("    RememberEfbCopyDestination(\n"
      "        da, GXGetTexBufferSize(g_texCopyState.dstWidth, g_texCopyState.dstHeight,\n"
      "                               g_texCopyState.dstFormat, GX_FALSE, 0));\n", ""))
edit(RUNTIME + "hle/gx/gx_objects.cpp", "judged here, at the call",
     ("    InvalidateEfbCopyDestinationsForRange(addr, size);\n\n", ""),
     ("    if (GxHle::Deferring()) {\n"
      "        // Texture/TLUT objects belong to the GX HLE thread: invalidate in order with the GX calls.\n",
      "    // Whether a GPU-only copy in this range is still the picture: judged here, at the call, while the memory is\n"
      "    // what the game just made it. Only its end is queued (gx_copy.cpp).\n"
      "    if (!GxHle::OnHleThread()) InvalidateEfbCopyDestinationsForRange(addr, size);\n"
      "    if (GxHle::Deferring()) {\n"
      "        // Texture/TLUT objects belong to the GX HLE thread: invalidate in order with the GX calls.\n"))
print("EFB copies: judged on the guest thread, from every byte")

# ---- Renderer fixes from the projects this one builds on ------------------------------------------------
# encounter/aurora 26371ceb: a negative LOD bias. float to u8 is undefined for it; AArch64 gives 0, so on the
# Switch every sharpening bias was lost and those textures were read from too small a mip level.
path = WS / (AURORA + "dolphin/gx/GXTexture.cpp")
body = path.read_bytes().decode("utf8")
old, new = "static_cast<u8>(32.0f * clampedBias)", "static_cast<u8>(static_cast<int>(32.0f * clampedBias))"
if new not in body:
    if body.count(old) != 2:
        sys.exit("GXTexture.cpp: LOD bias not found twice")
    path.write_bytes(body.replace(old, new).encode("utf8"))
# patchzyy/aurora-wiicompiled 61fdd358: a float vertex value keeps its bits, also outside the integer range.
edit(AURORA + "dolphin/gx/GXVert.cpp", "return Scalar{.kind = ScalarKind::Float, .f = value};",
     ("  return Scalar{.kind = ScalarKind::Float, .f = value, .s = static_cast<int32_t>(value), .u = static_cast<uint32_t>(value)};\n",
      "  return Scalar{.kind = ScalarKind::Float, .f = value};\n"))
# patchzyy/aurora-wiicompiled 9b2242ee: a texture map number past the eighth read past the register shadow.
edit(AURORA + "dolphin/gx/GXManage.cpp", "tmap < GX_MAX_TEXMAP",
     ("    if (tmap != 0xFF && !(__gx->tcsManEnab", "    if (tmap < GX_MAX_TEXMAP && !(__gx->tcsManEnab"))
# patchzyy/aurora-wiicompiled 8ac23b52: scissor edges at scaled resolutions fall where the rasterizer puts them.
# Rounded outwards, a cleared or cut rectangle reached one pixel into its neighbour (seams beside small pictures).
edit(AURORA + "gx/gx.cpp", "Pixel-centre rule",
     ("  const auto mappedLeft = std::clamp(static_cast<int32_t>(std::floor(left)), 0, static_cast<int32_t>(targetWidth));\n"
      "  const auto mappedTop = std::clamp(static_cast<int32_t>(std::floor(top)), 0, static_cast<int32_t>(targetHeight));\n",
      "  // Pixel-centre rule, as the rasterizer fills a viewport-mapped quad over the same rectangle.\n"
      "  const auto mappedLeft =\n"
      "      std::clamp(static_cast<int32_t>(std::ceil(left - 0.5f)), 0, static_cast<int32_t>(targetWidth));\n"
      "  const auto mappedTop =\n"
      "      std::clamp(static_cast<int32_t>(std::ceil(top - 0.5f)), 0, static_cast<int32_t>(targetHeight));\n"),
     ("std::clamp(static_cast<int32_t>(std::ceil(right)), mappedLeft,",
      "std::clamp(static_cast<int32_t>(std::ceil(right - 0.5f)), mappedLeft,"),
     ("std::clamp(static_cast<int32_t>(std::ceil(bottom)), mappedTop,",
      "std::clamp(static_cast<int32_t>(std::ceil(bottom - 0.5f)), mappedTop,"))
# encounter/aurora 2bf0825c and e938637c, and Dolphin's VertexShaderGen (Color_STRGBC0/1): a texture coordinate made
# from a colour uses the lit colour of the channel, not the vertex's raw one. Only shaders that do this change.
edit(AURORA + "gx/shader.cpp", "vec4f(out.cc0.rg",
     ("vec4f({}.rgb, 1.0);\", i, vtx_attr(config, GX_VA_CLR0));", "vec4f(out.cc0.rg, 1.0, 1.0);\", i);"),
     ("vec4f({}.rgb, 1.0);\", i, vtx_attr(config, GX_VA_CLR1));", "vec4f(out.cc1.rg, 1.0, 1.0);\", i);"))
edit(AURORA + "gx/shader_info.cpp", "Texgens can consume a color channel",
     ("  const auto loadsTevRegs = info.loadsTevRegRgb | info.loadsTevRegAlpha;\n"
      "  info.uniformSize += loadsTevRegs.count() * sizeof(Vec4<float>);\n",
      "  // Texgens can consume a color channel even when TEV never reads it directly.\n"
      "  for (size_t i = 0; i < info.sampledTexCoords.size(); ++i) {\n"
      "    if (!info.sampledTexCoords.test(i)) {\n      continue;\n    }\n"
      "    const auto& tcg = config.tcgs[i];\n"
      "    if (tcg.src == GX_TG_COLOR0) {\n      info.sampledColorChannels.set(0);\n"
      "    } else if (tcg.src == GX_TG_COLOR1) {\n      info.sampledColorChannels.set(1);\n    }\n  }\n\n"
      "  const auto loadsTevRegs = info.loadsTevRegRgb | info.loadsTevRegAlpha;\n"
      "  info.uniformSize += loadsTevRegs.count() * sizeof(Vec4<float>);\n"))
print("renderer fixes from aurora, aurora-wiicompiled and Dolphin")

# ---- Mii colours and hairstyles -----------------------------------------------------------------------
# A Switch Mii's colours come from 100, the Wii has 8 for hair. Any other one became black (issue #2). The nearest
# ones, from Genwald/MiiPort (ISC licence, include/convert_mii.h at 15a3032d), read out of nn::mii itself.
edit(RUNTIME + "kartpad_mii/data/switch_mii.cpp", "Nearest(",
     ("int HairColor(int common) {\n    if (common >= 1 && common <= 7) return common;\n"
      "    return 0;  // 8 is black; colours the Wii does not have become black as well\n}\n",
      "// nn::mii's own tables from the 100 common colours to the older ones, as in Genwald/MiiPort (ISC licence).\n"
      "int Nearest(const std::uint8_t (&table)[100], int common) { return common >= 0 && common < 100 ? table[common] : 0; }\n\n"
      "int HairColor(int common) {\n"
      "    static constexpr std::uint8_t kTable[100] = {0,1,2,3,4,5,6,7,0,4,3,5,4,4,6,2,0,6,4,3,2,2,7,3,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,\n        2,4,4,4,4,4,4,4,0,0,4,4,4,4,4,4,0,0,0,4,4,4,4,4,4,5,5,5,4,4,4,4,4,4,4,5,7,5,7,7,\n        7,7,7,6,7,7,7,7,7,3,7,7,7,7,7,0,4,4,4,4};\n"
      "    return Nearest(kTable, common);\n}\n"),
     ("int EyeColor(int common) { return common >= 8 && common <= 13 ? common - 8 : 0; }\n",
      "int EyeColor(int common) {\n    static constexpr std::uint8_t kTable[100] = {0,2,2,2,1,3,2,3,0,1,2,3,4,5,2,2,4,2,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,0,0,\n        4,4,4,4,4,4,4,1,0,4,4,4,4,4,4,4,0,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,5,3,3,3,3,3,\n        3,3,3,2,2,3,3,3,3,2,2,2,2,2,1,1,1,1,1,1};\n"
      "    return Nearest(kTable, common);\n}\n"),
     ("int GlassesColor(int common) { return common >= 14 && common <= 18 ? common - 13 : 0; }\n",
      "int GlassesColor(int common) {\n    static constexpr std::uint8_t kTable[100] = {0,1,1,1,5,1,1,4,0,5,1,1,3,5,1,2,3,4,5,4,2,2,4,4,2,2,2,2,2,2,2,2,2,2,2,2,2,2,3,3,\n        3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,0,0,0,5,5,5,5,5,5,0,5,5,5,5,5,5,5,5,5,5,5,5,5,5,\n        5,5,5,1,4,4,4,4,4,4,4,4,4,4,5,5,5,5,5,5};\n"
      "    return Nearest(kTable, common);\n}\n"),
     ("    return common >= 19 && common <= 23 ? kVer3ToWii[common - 19] : 0;\n",
      "    static constexpr std::uint8_t kTable[100] = {4,4,4,4,4,4,4,3,4,4,4,4,4,4,4,1,4,4,4,0,1,2,3,4,4,2,3,3,4,4,4,4,1,4,4,2,3,3,4,4,\n        4,4,4,4,4,3,3,3,4,4,4,3,3,3,3,3,4,4,4,4,4,3,3,3,3,4,4,4,4,3,3,3,3,3,3,4,4,3,3,3,\n        3,3,3,4,3,3,3,3,3,4,0,3,3,3,3,4,3,3,3,3};\n"
      "    return kVer3ToWii[Nearest(kTable, common)];\n"),
     ("    e.glassesType = Part(m.glassesStyle, 9, 1);\n",
      "    static constexpr std::uint8_t kGlasses[20] = {0,1,2,3,4,5,6,7,8,1,2,1,3,7,7,6,7,8,7,7};\n"
      "    e.glassesType = m.glassesStyle >= 0 && m.glassesStyle < 20 ? kGlasses[m.glassesStyle] : 0;\n"),
     ("    e.hairType = Part(m.hairStyle, 72, defaults.hairType);\n",
      "    // Reached with 72 or more only if the shapes could not be compared (wsports_miis.cpp): MiiJS's own estimates.\n"
      "    static constexpr std::uint8_t kHair[60] = {25,64,63,64,44,61,19,1,24,69,4,53,9,71,67,50,65,47,0,1,2,4,13,12,7,9,63,16,14,71,\n"
      "        71,18,19,12,12,33,58,9,27,28,1,35,46,33,70,6,67,35,11,64,37,0,25,64,46,1,14,14,9,15};\n"
      "    e.hairType = m.hairStyle >= 72 && m.hairStyle < 132 ? kHair[m.hairStyle - 72] : Part(m.hairStyle, 72, defaults.hairType);\n"))
(WS / "switch/src/mii_hair.c").write_bytes((Path(__file__).parent / "mii/mii_hair.c").read_bytes())
edit("switch/src/runtime_host_switch.cpp", "WsportsClosestHair",
     ("// System archive 0100000000000802 holds the Mii parts of every Switch. It is only read.\n",
      "}  // namespace\n"
      "// wsports_miis.cpp: called only when a Mii has a hairstyle the Wii does not.\n"
      "extern \"C\" void WsportsClosestHair(int* style, int* flip, int count) {\n"
      "  FsStorage storage;\n"
      "  if (R_FAILED(fsOpenDataStorageByDataId(&storage, 0x0100000000000802ULL, NcmStorageId_BuiltInSystem))) return;\n"
      "  if (R_FAILED(romfsMountFromStorage(storage, 0, \"mii\"))) {\n    fsStorageClose(&storage);\n    return;\n  }\n"
      "  const std::vector<unsigned char> shape = ReadWhole(\"mii:/ShapeMid.dat\");\n"
      "  romfsUnmount(\"mii\");\n"
      "  mii_hair_closest(shape.data(), shape.size(), style, flip, count);\n}\n"
      "namespace {\n"
      "// System archive 0100000000000802 holds the Mii parts of every Switch. It is only read.\n"))
print("Mii colours and hairstyles: the closest the Wii has")

# ---- Logs off -----------------------------------------------------------------------------------------
# perf.cfg `logging 0` stops the statistics (perf.txt, opened and synced every second) and kartpad-runtime.log.
# stdout and stderr still have to leave the text console, so the sink stays and discards what it is given.
edit(RUNTIME + "perf_diag.cpp", "LoggingOn",
     ('extern "C" int kartpad_perf_thread_cpu(char* buf, int size) __attribute__((weak));\n',
      'extern "C" int kartpad_perf_thread_cpu(char* buf, int size) __attribute__((weak));\n'
      'extern "C" int kartpad_perf_int(const char* key, int fallback) __attribute__((weak));\n'),
     ("void WriteLine(const std::string& line) {\n",
      "// perf.cfg `logging 0` (edits_12.py)\n"
      "bool LoggingOn() {\n"
      "    static const bool on = !kartpad_perf_int || kartpad_perf_int(\"logging\", 1) != 0;\n"
      "    return on;\n}\n\n"
      "void WriteLine(const std::string& line) {\n    if (!LoggingOn()) return;\n"))
edit("switch/src/log_switch.cpp", "g_muted",
     ('#include "clang_tls_switch.h"\n', '#include "clang_tls_switch.h"\n#include "perf_switch.h"\n'),
     ("u64 now_ns() {", "bool g_muted = false;  // perf.cfg `logging 0` (edits_12.py)\n\nu64 now_ns() {"),
     ("  if (len == 0) return;\n  bool wake", "  if (len == 0 || g_muted) return;\n  bool wake"),
     ("  if (g.ready) return true;\n", "  if (g.ready) return true;\n  g_muted = kartpad_perf_int(\"logging\", 1) == 0;\n"))
print("perf.cfg: logging 0")
