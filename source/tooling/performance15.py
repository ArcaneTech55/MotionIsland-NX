"""v1.5 native CPU paths, applied to an already staged v1.4 runtime."""
from pathlib import Path

HERE = Path(__file__).resolve().parent
RESORT_SYMBOLS = ("802A7E80", "80044A50", "80044B20", "8034F1BC", "80346C0C")


def _write(path, data):
    if not path.exists() or data != path.read_bytes():
        path.write_bytes(data)


def _edit(path, changes):
    original = path.read_bytes()
    text = original.decode("utf8").replace("\r\n", "\n")
    for before, after in changes:
        if after in text:
            continue
        if text.count(before) != 1:
            raise RuntimeError(f"{path}: expected one {before!r}")
        text = text.replace(before, after)
    if b"\r\n" in original:
        text = text.replace("\n", "\r\n")
    _write(path, text.encode("utf8"))


# The normal call used to enter CloseStream and WaitForSpace even if no
# stream was open and the producer already knew it had room. Keep the
# original reservation path for wrap markers, backpressure and mixed FIFO
# streams. Unchanged RecordClosed publishes batches and wakes the consumer.
_FAST = """void SubmitCall(CallFn fn, const void* payload, uint32_t payloadBytes) {
    using namespace ring;
    const uint64_t pos = g_pos;
    const uint64_t slot = pos % kRingBytes;
    const uint32_t bytes = RecordBytes(payloadBytes);
    if (g_open == nullptr && payloadBytes <= 80 && slot + bytes <= kRingBytes &&
        pos + bytes - g_knownRead <= kRingBytes && g_inlineCapture) [[likely]] {
        auto* header = reinterpret_cast<Header*>(g_ring + slot);
        if (CopySmallCapture(header + 1, payload, payloadBytes)) [[likely]] {
            header->kind = kCall;
            header->bytes = payloadBytes;
            header->fn = fn;
            g_pos = pos + bytes;
            RecordClosed();
            return;
        }
    }
    SubmitCallSlow(fn, payload, payloadBytes);
}
"""


def _ring(src):
    _edit(src / "hle/gx/gx_hle_thread.cpp", [
        ("""inline void CopyCallPayload(void* out, const void* in, uint32_t size) {
    if (g_inlineCapture) {
#define GX_CAPTURE_COPY(N) case N: std::memcpy(out, in, N); return""",
         """inline bool CopySmallCapture(void* out, const void* in, uint32_t size) {
#define GX_CAPTURE_COPY(N) case N: std::memcpy(out, in, N); return true"""),
        ("""            GX_CAPTURE_COPY(48); GX_CAPTURE_COPY(64);
            default: break;
        }
#undef GX_CAPTURE_COPY
    }
    if (size) std::memcpy(out, in, size);""",
         """            GX_CAPTURE_COPY(36); GX_CAPTURE_COPY(40); GX_CAPTURE_COPY(48);
            GX_CAPTURE_COPY(52); GX_CAPTURE_COPY(64); GX_CAPTURE_COPY(68); GX_CAPTURE_COPY(80);
            default: return false;
        }
#undef GX_CAPTURE_COPY
}

inline void CopyCallPayload(void* out, const void* in, uint32_t size) {
    if (g_inlineCapture && CopySmallCapture(out, in, size)) return;
    if (size) std::memcpy(out, in, size);"""),
        ("void SubmitCall(CallFn fn, const void* payload, uint32_t payloadBytes) {",
         "static __attribute__((noinline)) void SubmitCallSlow(CallFn fn, const void* payload, uint32_t payloadBytes) {"),
        ("} // namespace detail\n\nbool IsCaughtUp()", _FAST + "\n} // namespace detail\n\nbool IsCaughtUp()"),
    ])


def _apply(tree, toolkit):
    src = tree / "runtime/src"
    _ring(src)
    loading = src / "wsports_loading.cpp"
    if "func_802ADBA8" not in loading.read_text(encoding="utf8"):
        return False
    _write(src / "native_matrix_kernel.h", (toolkit / "switch/src/native_matrix_kernel.h").read_bytes())
    _write(src / "wsr_scene15.h", (HERE / "wsr_scene15.h").read_bytes())
    _write(src / "wsr_grid15.h", (HERE / "wsr_grid15.h").read_bytes())
    for header in ("wsr_scene15.h", "wsr_grid15.h"):
        line = f'#include "{header}"'
        if line not in loading.read_text(encoding="utf8"):
            _write(loading, loading.read_bytes() + f"\n{line}\n".encode())
    return True


def apply(ws):
    ws = Path(ws)
    if _apply(ws / "build/wiicompiled-fpscr", ws):
        start = "set(KARTPAD_GUEST_WRAP_SYMBOLS "
        _edit(ws / "switch/cmake/GraphicsLink.cmake",
              [(start, start + "".join(f"func_{symbol} " for symbol in RESORT_SYMBOLS))])


def apply_pc(tree):
    """The PC caller adds --wrap=func_<symbol> for each RESORT_SYMBOLS entry."""
    _apply(Path(tree), HERE.parents[1] / "build/ws-wsr")
