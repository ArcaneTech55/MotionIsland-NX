"""v2.0: changes to the staged runtime, both games."""
from pathlib import Path

from edits_18 import _change

VERSION = "3.0.1"


def _copies_every_frame(tree):
    """What lies in RAM under a texture copy is hashed at the copy, so that a later flush by the game shows whether it wrote
    there. A buffer that is copied to in every frame was read whole in every frame for that, by the game's thread: 4 % of
    its work in Resort's menus. Its hash of the frame before still holds: whatever the game writes there and flushes ends
    the copy anyway. A copy made now and then, such as a Mii's picture, is hashed each time as before."""
    path = Path(tree) / "runtime/src/hle/gx/gx_copy.cpp"
    _change(path, [
        ("    const auto [it, inserted] = g_efbCopyDestinations.try_emplace(canonical, size);\n    if (inserted) {\n",
         "    const auto [it, inserted] = g_efbCopyDestinations.try_emplace(canonical, size);\n"
         "    static std::unordered_map<uint32_t, uint32_t> lastCopied;  // destination: frame\n"
         "    uint32_t& copied = lastCopied[canonical];\n"
         "    const uint32_t frame = static_cast<uint32_t>(g_gxFrameCount);\n"
         "    const bool everyFrame = !inserted && it->second == size && frame - copied <= 2 && g_efbCopySamples.contains(canonical);\n"
         "    copied = frame;\n"
         "    if (inserted) {\n"),
        ("    MarkCopyRam(canonical, size);\n    // The mark must not",
         "    MarkCopyRam(canonical, size);\n    if (everyFrame) return;\n    // The mark must not"),
    ], "everyFrame")


def apply_tree(tree):
    _copies_every_frame(tree)
    path = Path(tree) / "runtime/src/main.cpp"
    text = path.read_bytes().decode("utf8")
    game = "Wii Sports Resort" if "Wii Sports Resort 1.4, unix time" in text or f"Wii Sports Resort {VERSION}, unix time" in text else "Wii Sports"
    _change(path, [(f"{game} 1.4, unix time", f"{game} {VERSION}, unix time")], f"{game} {VERSION}, unix time")


def apply(ws):
    apply_tree(Path(ws) / "build/wiicompiled-fpscr")
