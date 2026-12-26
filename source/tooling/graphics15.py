"""Ordered texture, palette and vertex updates for both Sports runtimes.

Apply after the 1.4 edits. The PC build uses apply_pc(tree), the Switch build
uses apply(workspace). No shader ABI changes or cache regeneration required.
"""
from pathlib import Path


def _edit(path, *pairs):
    raw = path.read_bytes()
    newline = "\r\n" if b"\r\n" in raw else "\n"
    s = raw.decode("utf8").replace("\r\n", "\n")
    for old, new in pairs:
        if s.count(new) == 1:
            continue
        if s.count(old) != 1:
            raise ValueError(f"graphics15: {path}: {s.count(old)} matches for {old[:80]!r}")
        s = s.replace(old, new)
    patched = s.replace("\n", newline).encode("utf8")
    if patched != raw:
        path.write_bytes(patched)


def apply_pc(tree):
    lib = Path(tree) / "aurora-main/lib"
    hle = Path(tree) / "runtime/src/hle/gx"

    # The front end handed the worker a pointer into mutable guest RAM. TLUTs
    # have load semantics: a later CPU write must not recolor an earlier draw.
    # Inline the palette in the private Aurora stream. Keep the public display
    # list format and its existing load-at-playback behavior unchanged.
    _edit(lib / "dolphin/gx/GXTexture.cpp",
          ("#include <utility>", "#include <utility>\n#include <vector>"),
          # An id per content, not per address: a buffer which alternates between
          # palettes, and an animation which returns to earlier colors, find the
          # textures already made instead of converting them again.
          # Version 0 is never used by the address based ids and marks these.
          ("int __cntlzw(unsigned int val) {",
           """std::pair<u32, u32> captured_tlut_identity(const void* bytes, GXTlutFmt format, u16 entries) {
  static absl::flat_hash_map<u64, u32> ids;
  const u64 key = static_cast<u64>(aurora::xxh3_hash_s(bytes, static_cast<size_t>(entries) * sizeof(u16),
                                                       (u64{static_cast<u32>(format)} << 32) | entries));
  if (ids.size() >= MaxTlutIdentities) ids.clear();
  auto [it, inserted] = ids.try_emplace(key, 0u);
  if (inserted) it->second = next_tlut_obj_id();
  return {it->second, 0};
}

int __cntlzw(unsigned int val) {"""),
          ("""  GX_WRITE_AURORA(GX_LOAD_AURORA_TLUT);
  GX_WRITE_U8(static_cast<u8>(idx));
  GX_WRITE_U64(reinterpret_cast<u64>(obj.data));
  GX_WRITE_U32(static_cast<u32>(obj.format));
  GX_WRITE_U16(obj.numEntries);
  GX_WRITE_U32(obj.tlutObjId);
  GX_WRITE_U32(obj.tlutDataVersion);""",
           """  // Bit 7 is free (20 slots). Id and payload describe exactly the same
  // bytes, including an in-place update since GXInitTlutObj.
  const bool capture = obj.data && obj.numEntries && !aurora::gx::fifo::in_display_list();
  static thread_local std::vector<u8> snapshot;
  auto id = std::pair{obj.tlutObjId, obj.tlutDataVersion};
  if (capture) {
    const auto* p = static_cast<const u8*>(obj.data);
    snapshot.assign(p, p + u32{obj.numEntries} * 2);
    id = captured_tlut_identity(snapshot.data(), obj.format, obj.numEntries);
  }
  GX_WRITE_AURORA(GX_LOAD_AURORA_TLUT);
  GX_WRITE_U8(static_cast<u8>(idx | (capture ? 0x80 : 0)));
  GX_WRITE_U64(reinterpret_cast<u64>(obj.data));
  GX_WRITE_U32(static_cast<u32>(obj.format));
  GX_WRITE_U16(obj.numEntries);
  GX_WRITE_U32(id.first);
  GX_WRITE_U32(id.second);
  if (capture)
    aurora::gx::fifo::write_data(snapshot.data(), static_cast<u32>(snapshot.size()));"""))

    _edit(lib / "gx/command_processor.cpp",
          ("      slot.numEntries = static_cast<u16>(bp_get(value, 10, 10) + 1);",
           """      // The raw register has no host data pointer. Only a complete
      // metadata load may resize the active palette and its owned storage.
      if (!slot.data) slot.numEntries = static_cast<u16>(bp_get(value, 10, 10) + 1);"""),
          ("""    const auto idx = data[pos];
    pos += 1;
    CHECK(idx < MaxTluts, "invalid tlut slot {}", idx);
    auto& slot = g_gxState.loadedTluts[idx];
    slot.data = reinterpret_cast<const void*>(read_u64(data + pos, bigEndian));
    pos += 8;""",
           """    const bool captured = (data[pos] & 0x80) != 0;
    const u32 idx = data[pos++] & 0x7f;
    CHECK(idx < MaxTluts, "invalid tlut slot {}", idx);
    auto& slot = g_gxState.loadedTluts[idx];
    if (captured) {
      const u32 id = read_u32(data + pos + 14, bigEndian);
      const u32 bytes = u32{read_u16(data + pos + 12, bigEndian)} * 2;
      CHECK(bytes <= size - pos - 22, "GX_LOAD_AURORA_TLUT payload overrun");
      if (slot.data != nullptr && slot.tlutObjId == id && slot.tlutDataVersion == 0) {
        // The same colors again (the id is their digest): draws may still merge.
        slot.set_no_cache(false);
        pos += 22 + bytes;
        return true;
      }
    }
    slot.data = reinterpret_cast<const void*>(read_u64(data + pos, bigEndian));
    pos += 8;"""),
          ("""    slot.tlutDataVersion = read_u32(data + pos, bigEndian);
    pos += 4;""",
           """    slot.tlutDataVersion = read_u32(data + pos, bigEndian);
    pos += 4;
    if (captured) {
      // Slot storage belongs to the command processor. The FIFO batch itself
      // can be recycled well before the first draw referring to this palette.
      static std::array<std::vector<u8>, MaxTluts> palettes;
      const u32 bytes = u32{slot.numEntries} * 2;
      palettes[idx].assign(data + pos, data + pos + bytes);
      slot.data = palettes[idx].data();
      pos += bytes;
    }"""),
          # Otherwise the draw after a vertex/color update can be appended to an
          # older draw and inherit its previous array offsets. Draws without
          # indexed arrays have nothing to go stale and may still merge.
          ("""        g_gxState.arrays[i].cachedRange = {};
      }
      ++s_uploadCounters.invalVtx;""",
           """        g_gxState.stateDirty |= g_gxState.arrays[i].cachedRange.size > 0;
        g_gxState.arrays[i].cachedRange = {};
      }
      ++s_uploadCounters.invalVtx;"""))

    _edit(lib / "gx/gx.cpp",
          # A palette slot can be loaded repeatedly without a texture rebind.
          ("static std::array<bool, MaxTextures> s_lastTextureResolveIdentityValid{};",
           """static std::array<bool, MaxTextures> s_lastTextureResolveIdentityValid{};
// The palette (id, version) the binding was made with; 0 for direct color.
static std::array<u64, MaxTextures> s_lastPaletteIdentity{};"""),
          ("const bool sameResolvedTexture = canCacheUpload && s_lastTextureResolveIdentityValid[i] &&",
           """// A CI image names a slot, not the palette currently in that slot.
    u64 paletteIdentity = 0;
    if (is_palette_format(obj.format()) && static_cast<size_t>(obj.tlut) < g_gxState.loadedTluts.size()) {
      const auto& tlut = g_gxState.loadedTluts[static_cast<size_t>(obj.tlut)];
      paletteIdentity = (u64{tlut.tlutObjId} << 32) | tlut.tlutDataVersion;
    }
    const bool samePalette = s_lastPaletteIdentity[i] == paletteIdentity;
    s_lastPaletteIdentity[i] = paletteIdentity;
    const bool sameResolvedTexture = canCacheUpload && samePalette && s_lastTextureResolveIdentityValid[i] &&"""),
          ("  const void* tlutData = nullptr;",
           "  const void* tlutData = nullptr;\n  u32 tlutObjId = 0;  // slot memory is reused by other palettes"),
          ("key.texture, key.tlutData, key.tlutFormat, key.tlutEntries, key.tlutDataVersion",
           "key.texture, key.tlutData, key.tlutObjId, key.tlutFormat, key.tlutEntries, key.tlutDataVersion"),
          # A captured palette is its id. The slot it was loaded into is not part of it.
          ("      .tlutData = tlut.data,",
           "      .tlutData = tlut.tlutDataVersion != 0 ? tlut.data : nullptr,\n      .tlutObjId = tlut.tlutObjId,"),
          # Captured palettes live in host memory without write tracking: one
          # combined check digested every CI texture whole six times a frame.
          ("""  const bool skippable = textureDataSize == entry.textureSize && tlutDataSize == entry.tlutSize &&
                         guest_write_generation_matches(entry.textureGeneration, textureGeneration) &&
                         guest_write_generation_matches(entry.tlutGeneration, tlutGeneration);
  if (!skippable) {
    const bool textureOk =
        source_matches_digest(key.texture.data, textureDataSize, entry.textureDigest, entry.textureSize);
    const bool tlutOk = source_matches_digest(key.tlutData, tlutDataSize, entry.tlutDigest, entry.tlutSize);
    if (!textureOk || !tlutOk) {
      return false;
    }
    entry.textureGeneration = textureGeneration;
    entry.tlutGeneration = tlutGeneration;
  }""",
           """  const bool textureUnwritten = textureDataSize == entry.textureSize &&
                                guest_write_generation_matches(entry.textureGeneration, textureGeneration);
  const bool tlutUnwritten = tlutDataSize == entry.tlutSize &&
                             (key.tlutDataVersion == 0 ||
                              guest_write_generation_matches(entry.tlutGeneration, tlutGeneration));
  if (!textureUnwritten &&
      !source_matches_digest(key.texture.data, textureDataSize, entry.textureDigest, entry.textureSize)) {
    return false;
  }
  if (!tlutUnwritten && !source_matches_digest(key.tlutData, tlutDataSize, entry.tlutDigest, entry.tlutSize)) {
    return false;
  }
  entry.textureGeneration = textureGeneration;
  entry.tlutGeneration = tlutGeneration;"""),
          ("      if (tlut.data != nullptr) {\n        const u64 generation = guest_write_generation(tlut.data, tlutSize);",
           "      if (tlut.data != nullptr && tlut.tlutDataVersion != 0) {\n        const u64 generation = guest_write_generation(tlut.data, tlutSize);"),
          # An animated palette over an EFB copy has a new id, and with it a new
          # conversion target, every frame. Drop the ones no longer drawn.
          ("  absl::flat_hash_map<DynamicPaletteKey, DynamicPaletteEntry> dynamicPaletteTextures;",
           "  absl::flat_hash_map<DynamicPaletteKey, DynamicPaletteEntry> dynamicPaletteTextures;\n  u32 dynamicFrame = 0;"),
          ("  auto& entry = tlutCache.dynamicPaletteTextures[make_dynamic_palette_key(obj, source)];",
           """  const u32 frame = gfx::current_frame();
  static u32 sweptFrame = 0;
  tlutCache.dynamicFrame = frame;
  if (frame - sweptFrame >= 4) {
    sweptFrame = frame;
    for (auto& [_, cache] : s_tlutObjectCaches) {
      if (frame - cache.dynamicFrame > 2) cache.dynamicPaletteTextures.clear();
    }
  }
  auto& entry = tlutCache.dynamicPaletteTextures[make_dynamic_palette_key(obj, source)];"""),
          ("""  if (obj.texObjId != 0) {
    if (const auto it = s_textureObjectCaches.find(obj.texObjId); it != s_textureObjectCaches.end()) {""",
           """  if (!obj.no_cache() && !tlut.no_cache() && obj.texObjId != 0) {
    if (const auto it = s_textureObjectCaches.find(obj.texObjId); it != s_textureObjectCaches.end()) {"""),
          # An EFB handle must not be promoted to a RAM binding when the
          # allocator retires its source. Invalidate earlier material memos too.
          ("""      if (copyRef == nullptr) {
        s_lastNoCopyResolveRevision[i] = s_copyTextureStateRevision;""",
           """      if (copyRef == nullptr && s_lastNoCopyResolveRevision[i] != 0) {
        s_lastNoCopyResolveRevision[i] = s_copyTextureStateRevision;"""),
          ("if (!is_palette_format(obj.format()) && textureBind.ref == copyRef->handle) {",
           "if (copyRef != nullptr && textureBind.ref == copyRef->handle) {"),
          ("""  if (changed) {
    mark_copy_texture_cache_changed();
  }""",
           """  if (changed) {
    mark_copy_texture_cache_changed();
    // No merge through a destroy, even when the GXTexObj is still bound.
    // Invalidate the RAM tiers too: the destination may have been recycled.
    invalidate_static_texture_cache();
    g_gxState.stateDirty = true;
  }"""))

    # Stamp guest memory before reading pixels. Stamping it after conversion
    # can associate the old image with a write which happened during upload.
    # In particular, streaming sources may reuse the same allocation.
    _edit(lib / "gx/gx.cpp",
          ("""  gfx::TextureHandle handle;
  if (const auto replacement = gfx::texture_replacement::find_replacement(obj); replacement.has_value()) {
    handle = *replacement;
  } else {
#if DEBUG""",
           """  StaticTextureSourceEntry sourceStamp;
  if (canUseSourceCache)
    sourceStamp = make_static_texture_source_entry(sourceKey, {}, newDigest);
  gfx::TextureHandle handle;
  if (const auto replacement = gfx::texture_replacement::find_replacement(obj); replacement.has_value()) {
    handle = *replacement;
  } else {
#if DEBUG"""),
          ("      s_staticTextureSourceCache[sourceKey] = make_static_texture_source_entry(sourceKey, handle, newDigest);",
           """      sourceStamp.handle = handle;
      s_staticTextureSourceCache[sourceKey] = std::move(sourceStamp);"""),
          ("""  gfx::TextureHandle handle;
  if (const auto replacement = gfx::texture_replacement::find_replacement(obj); replacement.has_value()) {
    handle = *replacement;
  } else {
    const u32 dataSize = GXGetTexBufferSize""",
           """  StaticPaletteTextureSourceEntry paletteStamp;
  if (canUseSourceCache)
    paletteStamp = make_static_palette_texture_source_entry(sourceKey, {});
  gfx::TextureHandle handle;
  if (const auto replacement = gfx::texture_replacement::find_replacement(obj); replacement.has_value()) {
    handle = *replacement;
  } else {
    const u32 dataSize = GXGetTexBufferSize"""),
          ("      s_staticPaletteTextureSourceCache[sourceKey] = make_static_palette_texture_source_entry(sourceKey, handle);",
           """      paletteStamp.handle = handle;
      s_staticPaletteTextureSourceCache[sourceKey] = std::move(paletteStamp);"""))

    # The dynamic CI conversion cache keys a pooled image by its address.
    # Restarting its revision at one on a format switch aliases an old entry.
    _edit(lib / "dolphin/gx/GXFrameBuffer.cpp",
          ("  ++handle.revision;",
           """  // Keep revisions distinct across pool reuse and allocation recycling.
  static u32 copySerial = 0;
  if (++copySerial == 0) ++copySerial;
  handle.revision = copySerial;"""))

    # The raw FIFO and fallback interpreter previously treated 0x48 as a NOP.
    _edit(hle / "gx_fifo.cpp",
          ("        if (cmd == GX_NOP_CMD || opcode == GX_CMD_INVL_VC_CMD) {",
           """        if (cmd == GX_NOP_CMD || opcode == GX_CMD_INVL_VC_CMD) {
            if (opcode == GX_CMD_INVL_VC_CMD) GXInvalidateVtxCache();"""))
    _edit(hle / "gx_dl.cpp",
          ("""    bool OnInvalidateVertexCache(uint8_t) { return true; }
    bool OnUnknownCommand(uint8_t) { return true; }""",
           """    bool OnInvalidateVertexCache(uint8_t) { GXInvalidateVtxCache(); return true; }
    bool OnUnknownCommand(uint8_t) { return true; }"""))

    # GXLoadTexObj's HLE memo only sees host loads, whereas a raw BP command
    # or display list can replace the sampler without a corresponding call.
    # Invalidate lazily, and only for lists which really write one: nearly every
    # model draw is a list, and clearing for each would switch the memo off.
    _edit(hle / "gx_stream_common.h",
          ('#include "isa/big_endian.h"', '#include "isa/big_endian.h"\n#include <atomic>'),
          ("namespace GxStream {",
           """namespace GxStream {
extern std::atomic<bool> rawTextureWrites;
inline bool IsTextureBp(uint32_t word) {
    const uint32_t reg = word >> 24;
    return reg >= 0x80 && reg <= 0xbb && (reg & 31u) < 28u;
}
inline void NoteRawBp(uint32_t word) {
    if (IsTextureBp(word)) rawTextureWrites.store(true, std::memory_order_relaxed);
}"""))
    _edit(hle / "gx_texture.cpp",
          ("namespace aurora::gx { extern std::atomic<int> aurora_diag_dump_draws; }",
           """namespace aurora::gx { extern std::atomic<int> aurora_diag_dump_draws; }
namespace GxStream { std::atomic<bool> rawTextureWrites{false}; }"""),
          ("        const BoundTexInfo& oldBound = g_boundTexMaps[tid];",
           """        if (GxStream::rawTextureWrites.load(std::memory_order_relaxed) &&
            GxStream::rawTextureWrites.exchange(false, std::memory_order_relaxed))
            g_boundTexMaps.fill({});
        const BoundTexInfo& oldBound = g_boundTexMaps[tid];"""))
    for packet in ("data", "packet"):
        line = f"            const uint32_t bpWord = ReadBE32({packet} + 1);"
        _edit(hle / "gx_fifo.cpp", (line, line + "\n            GxStream::NoteRawBp(bpWord);"))
    _edit(hle / "gx_dl.cpp",
          # register-only lists: walked to the end, the answer is cached with the class
          ("""    bool OnBpReg(const uint8_t*, uint32_t) { return true; }
    // An array base/stride write""",
           """    bool OnBpReg(const uint8_t*, uint32_t word) { textureBp |= IsTextureBp(word); return true; }
    bool textureBp = false;
    // An array base/stride write"""),
          ("    bool mayContainDraw = false;\n    bool valid = false;",
           "    bool mayContainDraw = false;\n    bool valid = false;\n    bool textureBp = false;"),
          ("    uint64_t writeGeneration;\n    bool hasWriteGeneration;\n};",
           "    uint64_t writeGeneration;\n    bool hasWriteGeneration;\n    bool textureBp;  // only of a register-only list\n};"),
          ("        return {!WalkDisplayList(data, nbytes, visitor, 0), kDlWriteGenerationUntracked, false};",
           "        const bool draws = !WalkDisplayList(data, nbytes, visitor, 0);\n"
           "        return {draws, kDlWriteGenerationUntracked, false, visitor.textureBp};"),
          ("        return {!WalkDisplayList(data, nbytes, visitor, 0), generation, true};",
           "        const bool draws = !WalkDisplayList(data, nbytes, visitor, 0);\n"
           "        return {draws, generation, true, visitor.textureBp};"),
          ("        return {slot.mayContainDraw, generation, true};",
           "        return {slot.mayContainDraw, generation, true, slot.textureBp};"),
          ("        slot = {canonical, nbytes, generation, mayContainDraw, true};",
           "        slot = {canonical, nbytes, generation, mayContainDraw, true, visitor.textureBp};"),
          ("    return {mayContainDraw, generation, true};",
           "    return {mayContainDraw, generation, true, visitor.textureBp};"),
          ("        if (!mayContainDraw) {\n            if (g_dlDepth == 1) g_dlClass = 0;",
           "        if (!mayContainDraw) {\n            if (classification.textureBp) rawTextureWrites.store(true, std::memory_order_relaxed);\n"
           "            if (g_dlDepth == 1) g_dlClass = 0;"),
          # lists with draws: found by the index scan, nested lists included, kept with its result
          ("struct DlIndexScanVisitor {",
           "static thread_local bool t_scanTextureBp = false;\n\nstruct DlIndexScanVisitor {"),
          ("""    bool OnBpReg(const uint8_t*, uint32_t) { return true; }
    bool OnXfReg(const uint8_t*, uint32_t) { return true; }
    bool OnInvalidateVertexCache(uint8_t) { return true; }
    bool OnUnknownCommand(uint8_t) { return false; }""",
           """    bool OnBpReg(const uint8_t*, uint32_t word) { t_scanTextureBp |= IsTextureBp(word); return true; }
    bool OnXfReg(const uint8_t*, uint32_t) { return true; }
    bool OnInvalidateVertexCache(uint8_t) { return true; }
    bool OnUnknownCommand(uint8_t) { return false; }"""),
          ("    bool flattenVerbatim = false;\n};",
           "    bool flattenVerbatim = false;\n    bool textureBp = false;\n};"),
          ("            scanOk = entry.scanOk;",
           "            if (entry.textureBp) rawTextureWrites.store(true, std::memory_order_relaxed);\n"
           "            scanOk = entry.scanOk;"),
          ("            scanOk = ScanDisplayListMaxIndices(list,",
           "            t_scanTextureBp = false;\n            scanOk = ScanDisplayListMaxIndices(list,"),
          ("            if (lazy.taken != nullptr) {",
           "            const bool textureBp = t_scanTextureBp;\n"
           "            if (textureBp) rawTextureWrites.store(true, std::memory_order_relaxed);\n"
           "            if (lazy.taken != nullptr) {"),
          ("                entry.flattenVerbatim = flattenVerbatim;",
           "                entry.flattenVerbatim = flattenVerbatim;\n                entry.textureBp = textureBp;"),
          # the interpreter, for whatever the scan gave up on
          ("        GXApplyBPReg(static_cast<uint8_t>(bpWord >> 24), bpWord & 0x00FFFFFFu);",
           "        NoteRawBp(bpWord);\n        GXApplyBPReg(static_cast<uint8_t>(bpWord >> 24), bpWord & 0x00FFFFFFu);"))


def apply(root):
    root = Path(root)
    apply_pc(root / "build/wiicompiled-fpscr")
    deko = root / "switch/deko"

    # Deduplication compares the count of GPU work *recorded* since the
    # previous barrier. Counting deferred uploads at enqueue time made both
    # barriers appear adjacent and dropped the copy-to-sampling dependency.
    _edit(deko / "backend_commands.cpp",
          ("return w.draws + w.passes + w.texUploads +",
           "return w.draws + w.passes + w.clears + w.texUploads +"),
          ("""  ++swdk::g_work.texUploads;
  swdk::g_work.texUploadBytes += uint64_t(row) * rows * size->depthOrArrayLayers;""",
           """  // Count only once a native copy is recorded (also flush_deferred_uploads).
  swdk::g_work.texUploadBytes += uint64_t(row) * rows * size->depthOrArrayLayers;"""),
          ("""  dkCmdBufCopyBufferToImage(swdk::R.cmd, &b, &v, &r, 0);
  temp->used();""",
           """  ++swdk::g_work.texUploads;
  dkCmdBufCopyBufferToImage(swdk::R.cmd, &b, &v, &r, 0);
  temp->used();"""),
          ("""    if (!t || !t->valid)
      continue;
    auto v = level_view(t, u.mip);""",
           """    if (!t || !t->valid) {
      // No GPU command will reference the staging generation.
      u.staging->pending = false;
      continue;
    }
    ++swdk::g_work.texUploads;
    auto v = level_view(t, u.mip);"""))

    _edit(deko / "memory.cpp",
          ("#include <mutex>\n#include <utility>", "#include <chrono>\n#include <mutex>\n#include <thread>\n#include <utility>"),
          ("""            if (waited >= 4) {
                dklog("giving up on the fence: continuing (the slot's memory may still be in use)");
                break;
            }""",
           """            // A timeout never transfers ownership of in-flight command
            // memory or descriptors, so wait on, but not forever: a failed queue
            // or half a minute without this frame ends with a message instead.
            // Counted in waits: the clock runs on while the console sleeps.
            waitedMs += r == DkResult_Timeout ? 2000 : 10;
            if (dkQueueIsInErrorState(R.queue) || waitedMs >= 30000)
                fatal("the GPU did not finish frame %llu", (unsigned long long)s.frame);
            if (r != DkResult_Timeout) std::this_thread::sleep_for(std::chrono::milliseconds(10));"""),
          ("        for (int waited = 0;; waited++) {\n            DkResult r;",
           "        int waitedMs = 0;\n        for (int waited = 0;; waited++) {\n            DkResult r;"))
