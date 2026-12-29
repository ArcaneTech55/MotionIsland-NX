#!/usr/bin/env python3
"""Turns a console kartpad-runtime.log into a short report: what crashed, where time goes, what to fix.

    py -3 scripts/log_report.py work/logs/console/runNN/kartpad-runtime.log [crash_report.log]

Sections: crash (guest call chain with names), hangs, FPS by stretch, the stretches that miss 60 and
why (GPU sync mode, shader compiles, display lists, disc reads), and the GPU totals.
"""
import bisect
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def load_map():
    rows = []
    for line in (ROOT / "projects/wsports/MAP.txt").read_text(errors="ignore").splitlines():
        parts = line.split(None, 1)
        if len(parts) == 2:
            try:
                rows.append((int(parts[0], 16), parts[1].strip()))
            except ValueError:
                pass
    rows.sort()
    return rows


MAP = load_map()
KEYS = [r[0] for r in MAP]


def guest_name(addr):
    i = bisect.bisect_right(KEYS, addr) - 1
    if i < 0:
        return "?"
    base, name = MAP[i]
    return name if not name.startswith("0x") else f"func_{base:08X}"


def num(pattern, text, default=0.0):
    m = re.search(pattern, text)
    return float(m.group(1)) if m else default


def main():
    log = Path(sys.argv[1]).read_text(errors="ignore").splitlines()
    out = []

    # Crash and hang.
    crash = [l for l in log if l.startswith("[diag] CRASH")]
    if crash:
        out.append("## Crash\n")
        out.append(f"`{crash[0][7:]}`\n")
        for l in log:
            m = re.match(r"\[diag\] (live|ambient) sp ([0-9a-f]+):(.*)", l)
            if m and m.group(3).strip():
                chain = [guest_name(int(a, 16)) for a in m.group(3).split()]
                out.append(f"- {m.group(1)} ({m.group(2)}): " + " <- ".join(chain[:8]))
        out.append("")
    hangs = [l for l in log if l.startswith("[diag] no frame") or "hang: aborting" in l]
    if hangs:
        out.append("## Freezes\n")
        out += [f"- `{h}`" for h in hangs[:4]]
        out.append("")

    # One row per second of [perf] + [stages].
    secs = []
    sync = False
    pending = None
    for l in log:
        if "course transition: each GPU operation completes" in l:
            sync = True
        elif "race running: GPU operations asynchronous" in l:
            sync = False
        elif l.startswith("[perf] fps="):
            pending = {
                "fps": num(r"fps=([\d.]+)", l),
                "worst": num(r"period\(ms\) mean=[\d.]+ min=[\d.]+ max=([\d.]+)", l),
                "sync": sync,
            }
        elif l.startswith("[stages]") and pending is not None:
            pending.update({
                "p95": num(r"p95=([\d.]+)", l),
                "compiles": num(r"compiles=(\d+)", l),
                "gxwait": num(r"gxw rec=\d+ MB=[\d.]+ sync=\d+ wait ms/s=([\d.]+)", l),
                "dlms": num(r"draw=\d+ uniq=\d+ ([\d.]+)ms", l),
                "dvdms": num(r"dvd reads=\d+ KB=\d+ ms=([\d.]+)", l),
                "cpu": num(r"cpu=(\d+)", l),
            })
            secs.append(pending)
            pending = None
    playing = [s for s in secs if s["fps"] > 0]
    if playing:
        under = [s for s in playing if s["fps"] < 57]
        fps_sorted = sorted(s["fps"] for s in playing)
        out.append("## FPS\n")
        out.append(f"{len(playing)} s with a picture. Median {fps_sorted[len(fps_sorted) // 2]:.0f}, "
                   f"worst 5 % {fps_sorted[len(fps_sorted) // 20]:.0f}, seconds below 57: {len(under)} "
                   f"({100 * len(under) // len(playing)} %). CPU {playing[-1].get('cpu', 0):.0f} MHz.\n")
        causes = {
            "GPU in synchronous mode": sum(1 for s in under if s["sync"]),
            "compiling shaders": sum(1 for s in under if s.get("compiles", 0) > 0),
            "disc reads >50 ms/s": sum(1 for s in under if s.get("dvdms", 0) > 50),
            "display lists >100 ms/s": sum(1 for s in under if s.get("dlms", 0) > 100),
            "waiting for the GX thread >100 ms/s": sum(1 for s in under if s.get("gxwait", 0) > 100),
        }
        out.append("Slow seconds that match each cause (they can overlap):\n")
        for k, v in sorted(causes.items(), key=lambda kv: -kv[1]):
            out.append(f"- {k}: {v}")
        out.append("\nStretches of 10 s:\n")
        out.append("| s | average FPS | worst frame ms | p95 ms | synchronous | shaders | lists ms/s | disc ms/s |")
        out.append("|---|---|---|---|---|---|---|---|")
        for i in range(0, len(secs), 10):
            chunk = [s for s in secs[i:i + 10] if s["fps"] > 0]
            if not chunk:
                continue
            avg = sum(s["fps"] for s in chunk) / len(chunk)
            out.append(f"| {i} | {avg:.0f} | {max(s['worst'] for s in chunk):.0f} | "
                       f"{max(s.get('p95', 0) for s in chunk):.0f} | {sum(s['sync'] for s in chunk)} | "
                       f"{sum(s.get('compiles', 0) for s in chunk):.0f} | "
                       f"{sum(s.get('dlms', 0) for s in chunk) / len(chunk):.0f} | "
                       f"{sum(s.get('dvdms', 0) for s in chunk) / len(chunk):.0f} |")
        out.append("")

    gpu = [l for l in log if l.startswith("[dk] frames ")]
    if gpu:
        out.append("## GPU by stretch\n")
        for l in gpu:
            m = re.search(r"frames (\d+-\d+): ([\d.]+) presents/s.*record ([\d.]+) ms.*longest ([\d.]+) ms, ([\d.]+) submits", l)
            if m:
                out.append(f"- frames {m.group(1)}: {m.group(2)}/s, recording {m.group(3)} ms, "
                           f"worst {m.group(4)} ms, {m.group(5)} submits a frame")
        out.append("")

    errors = [l for l in log if re.search(r"kickoff failed|append failed|retried \d+ times|STALL", l)]
    if errors:
        out.append("## GPU: errors and retries\n")
        out += [f"- `{e[:140]}`" for e in errors[:6]]
        out.append("")

    autos = [l for l in log if l.startswith("[auto]")]
    if autos:
        out.append(f"## Autopilot\n\n{len(autos)} events; last: `{autos[-1]}`\n")

    print("\n".join(out) if out else "Nothing useful in the log.")


if __name__ == "__main__":
    main()
