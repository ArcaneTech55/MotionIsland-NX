#!/usr/bin/env python3
"""Build and run the motion simulations on this PC. No Switch, no game files.

    run.py [folder with clang++ or g++]     results are printed and written to results.txt

The two libraries compared with (both MIT) are fetched from their own pages into .cache, at fixed versions.
"""
import io
import os
import shutil
import subprocess
import sys
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
CACHE = HERE / ".cache"
OTHERS = {"Fusion": ("xioTechnologies/Fusion", "1c688c3e924e22b3173c4475b334a9f2cf48f551"),
          "GamepadMotionHelpers": ("JibbSmart/GamepadMotionHelpers", "f1a76007ec058122a4bb6f19c816c6c0c7b7f12a")}


def compiler():
    names = [n + e for n in ("clang++", "g++") for e in ("", ".exe")]
    for n in names:
        if len(sys.argv) > 1 and (Path(sys.argv[1]) / n).is_file():
            return str(Path(sys.argv[1]) / n)
    return next((p for p in map(shutil.which, names) if p), None) or sys.exit("No clang++ or g++ found. Give its folder.")


def main():
    CACHE.mkdir(exist_ok=True)
    for name, (repo, commit) in OTHERS.items():
        if (CACHE / name).exists():
            continue
        with urllib.request.urlopen(f"https://codeload.github.com/{repo}/zip/{commit}", timeout=60) as r:
            z = zipfile.ZipFile(io.BytesIO(r.read()))
        z.extractall(CACHE / "part")
        next((CACHE / "part").iterdir()).rename(CACHE / name)
    cxx = compiler()
    cc = cxx.replace("clang++", "clang").replace("g++", "gcc")
    env = dict(os.environ, PATH=str(Path(cxx).parent) + os.pathsep + os.environ["PATH"])
    tail = ["-static"] if os.name == "nt" else ["-pthread"]

    def c(path):
        out = CACHE / (path.stem + ".o")
        subprocess.run([cc, "-O2", "-w", "-c", str(path), "-o", str(out)], check=True, env=env)
        return str(out)

    def cpp(name, *objects):
        exe = CACHE / (name + ".exe")
        subprocess.run([cxx, "-std=c++20", "-O2", "-march=x86-64-v2", "-w", "-D_USE_MATH_DEFINES", f"-I{HERE.parents[1] / 'source/motion'}",
                        f"-I{CACHE}", str(HERE / f"{name}.cpp"), *objects, *tail, "-o", str(exe)], check=True, env=env)
        return exe

    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(c, (CACHE / "Fusion/Fusion").glob("*.c")))
        jobs = [("Orientation: degrees off, over six sports and three hands", pool.submit(cpp, "filters", *objects)),
                ("Timing and pointing", pool.submit(cpp, "pointing")),
                ("The pointer in pixels of a 1920x1080 picture", pool.submit(cpp, "pointer")),
                ("Joy-Cons and players", pool.submit(cpp, "players")),
                ("The drift remembered from before", pool.submit(cpp, "memory"))]
        parts = [f"## {title}\n{subprocess.run([str(job.result())], capture_output=True, text=True, check=True, env=env, cwd=CACHE).stdout}" for title, job in jobs]
    (HERE / "results.txt").write_text("\n".join(parts), encoding="utf8", newline="\n")
    print("\n".join(parts))


if __name__ == "__main__":
    main()
