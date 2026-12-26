"""v1.8: changes to the staged runtime, both games."""
import re
import shutil
from pathlib import Path

HERE = Path(__file__).parent


def _write(path, text, crlf):
    data = (text.replace("\n", "\r\n") if crlf else text).encode("utf8")
    if data != path.read_bytes():
        path.write_bytes(data)


def _gqr0(tree):
    """Paired singles go through a format register (GQR). GQR0 is 0, plain floats, from the console's start to its end:
    the runtime restores it as 0 with every context, and the only function in either game that writes it is the
    debugger's register restore (Resort 80018F88), which nothing calls. About nine in ten of all paired loads and
    stores use it. Each tested the register and had the path for the other formats beside it, a call for which the
    compiler had to keep every value in memory. Known at compile time, the test and the path are gone."""
    path = Path(tree) / "runtime/include/isa/ppc_isa_quantized.h"
    raw = path.read_bytes().decode("utf8")
    crlf = "\r\n" in raw
    text = raw.replace("\r\n", "\n")
    if "GQR0 is always 0" in text:
        return
    text, read = re.subn(r"const uint32_t gqr = cpu->gqr\[I\];",
                         "const uint32_t gqr = I == 0u ? 0u : cpu->gqr[I];  // GQR0 is always 0", text)
    text, given = re.subn(
        r"(MKW_PPC_FORCE_INLINE (?:double PPC_PsqLGqrInline|void PPC_PsqStGqrInline)\(uint32_t gqrValue,[^)]*\)\n\{\n"
        r"(?:    static_assert[^\n]*\n)+)", r"\1    if constexpr (I == 0u) gqrValue = 0u;  // GQR0 is always 0" + "\n", text)
    if (read, given) != (6, 2):
        raise RuntimeError(f"{path}: {read} reads and {given} arguments of a GQR, expected 6 and 2")
    _write(path, text, crlf)


def _change(path, changes, mark):
    raw = path.read_bytes().decode("utf8")
    crlf = "\r\n" in raw
    text = raw.replace("\r\n", "\n")
    if mark in text:
        return
    for old, new in changes:
        if text.count(old) != 1:
            raise RuntimeError(f"{path}: found {text.count(old)} times, expected once: {old[:80]}")
        text = text.replace(old, new)
    _write(path, text, crlf)


def _speed_report(tree, game):
    """speed.txt (speed_report18.h): what each sport ran at on the player's own console."""
    runtime = Path(tree) / "runtime"
    shutil.copy(HERE / "speed_report18.h", runtime / "include/speed_report18.h")
    path = runtime / "src/perf_diag.cpp"
    _change(path, [
        ('#include "memory_access.h"      // race tick counters ([stages] race)\n',
         '#include "memory_access.h"      // race tick counters ([stages] race)\n#include "speed_report18.h"\n'),
        ("        WriteLine(FormatStages(snapshot));\n",
         "        const std::string stages = FormatStages(snapshot);\n        WriteLine(stages);\n"
         "        SpeedReport::Instance().Second(snapshot.periodSamplesUs, snapshot.periodSampleCount, snapshot.audioUnderruns, "
         "stages);\n"),
        ("    if (st.samplerThread.joinable()) {\n        st.samplerThread.join();\n    }\n",
         "    if (st.samplerThread.joinable()) {\n        st.samplerThread.join();\n    }\n"
         "#if defined(__SWITCH__)\n"
         f'    constexpr const char* kSpeedFile = "sdmc:/switch/{game}/speed.txt";\n'
         "    const bool wanted = !kartpad_perf_int || kartpad_perf_int(\"speed_report\", 1) != 0;\n"
         "#else\n"
         '    constexpr const char* kSpeedFile = "speed.txt";\n    const bool wanted = true;\n'
         "#endif\n"
         "    if (wanted) {\n"
         "        char heading[96] = {};\n        const std::time_t now = std::time(nullptr);\n"
         '        std::strftime(heading, sizeof(heading), "%Y-%m-%d %H:%M, built " __DATE__, std::localtime(&now));\n'
         "        SpeedReport::Instance().Write(kSpeedFile, heading);\n    }\n"),
        ("#include <cstdio>\n", "#include <cstdio>\n#include <ctime>\n"),
    ], "speed_report18.h")
    raw = path.read_bytes()
    if b"WsportsNoteDiscFile" not in raw:
        end = b"\r\n" if b"\r\n" in raw else b"\n"
        path.write_bytes(raw.rstrip() + end * 2 +
                         b'// dvd.cpp, with every file the game reads.' + end +
                         b'extern "C" void WsportsNoteDiscFile(const char* path) { SpeedReport::Instance().File(path); }' + end)


def _sound_ends(tree):
    """The sound stops with the game. Quitting waits up to 1.5 s for the game's thread and then writes the saves; the
    music went on through all of it."""
    _change(Path(tree) / "runtime/src/audio_backend.cpp", [
        ("void AudioBackend::SetMuted(bool muted) {\n",
         "// The first thing any way out of the game does (main_switch.cpp).\n"
         'extern "C" void kartpad_audio_silence() { AudioBackend::Instance().SetMuted(true); }\n\n'
         "void AudioBackend::SetMuted(bool muted) {\n")], "kartpad_audio_silence")


def _sound_session(ws):
    """The output itself was never closed: its thread was only paused, with sound still queued, and the homebrew loader's
    process, which lives on, kept one more open audio session for every game started from it."""
    _change(Path(ws) / "switch/src/main_switch.cpp", [
        ('extern "C" void kartpad_request_return_to_launcher() {\n',
         'extern "C" void kartpad_audio_silence() __attribute__((weak));  // runtime/src/audio_backend.cpp\n'
         'extern "C" void kartpad_request_return_to_launcher() {\n  if (kartpad_audio_silence) kartpad_audio_silence();\n'),
        ("  ParkOtherThreads();\n",
         "  ParkOtherThreads();\n  // Nothing feeds the sound output any more: drop what it still holds, then give the session back.\n"
         "  audoutStopAudioOut();\n  audoutExit();\n")], "kartpad_audio_silence")


def apply_tree(tree, game):
    _gqr0(tree)
    _speed_report(tree, game)
    _sound_ends(tree)


def apply(ws):
    ws = Path(ws)
    apply_tree(ws / "build/wiicompiled-fpscr", "wiisportsresort" if ws.name == "ws-wsr" else "wiisports")
    _sound_session(ws)
