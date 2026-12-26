#!/usr/bin/env python3
"""Build wuhumotion-lab.nro: the Joy-Con and sensor bar test. No game file is needed.

    build.py [out.nro]                 with devkitPro (devkitA64, libnx) in %DEVKITPRO% or C:/devkitPro
    build_nx.py lab <out.nro>          with the clang and libraries the game build unpacks (calls this with --kartpad)
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
VERSION = "1.6.0"


def main():
    args = sys.argv[1:]
    tools = Path(args[1]) if args[:1] == ["--kartpad"] else None
    if tools:
        args = args[2:]
    out = Path(args[0] if args else "wuhumotion-lab.nro").resolve()
    dkp = tools / "devkitpro" if tools else Path(os.environ.get("DEVKITPRO", "C:/devkitPro"))
    if str(dkp).startswith(("/opt", "\\opt")) and os.name == "nt":
        dkp = Path("C:/devkitPro")
    arch = ["-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-fPIE"]
    exe = ".exe" if os.name == "nt" else ""
    link = dkp / f"devkitA64/bin/aarch64-none-elf-g++{exe}"
    env = dict(os.environ, DEVKITPRO=dkp.as_posix())
    if tools:
        env["KPNX_LLVM"] = str(tools / "llvm")
        cxx = [str(tools / f"llvm/bin/clang++{exe}"), "--target=aarch64-none-elf", f"--sysroot={(dkp / 'devkitA64/aarch64-none-elf').as_posix()}",
               "-stdlib=libstdc++", f"--gcc-toolchain={(dkp / 'devkitA64').as_posix()}", "-Wno-unused-command-line-argument"]
        cxx += [f"-I{p.as_posix()}" for p in (dkp / "devkitA64/aarch64-none-elf/include/c++").glob("*/aarch64-none-elf")]
    else:
        cxx = [str(link), "-mtp=soft"]
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        obj, elf, nacp = tmp / "main.o", tmp / "lab.elf", tmp / "lab.nacp"
        subprocess.run([*cxx, *arch, "-std=gnu++20", "-O2", "-Wall", "-Wextra", "-fno-exceptions", "-fno-rtti", "-D__SWITCH__", "-D_GNU_SOURCE",
                        "-isystem", (dkp / "libnx/include").as_posix(), f"-I{(HERE.parents[1] / 'source/motion').as_posix()}",
                        "-c", str(HERE / "main.cpp"), "-o", str(obj)], check=True, env=env)
        subprocess.run([str(link), f"-specs={(dkp / 'libnx/switch.specs').as_posix()}", *arch, "-o", str(elf), str(obj),
                        f"-L{(dkp / 'libnx/lib').as_posix()}", "-lnx", "-lm"], check=True, env=env)
        bin_ = dkp / "tools/bin"
        subprocess.run([str(bin_ / f"nacptool{exe}"), "--create", "WuhuMotion Lab", "WuhuMotion NX", VERSION, str(nacp)], check=True)
        icon = dkp / "libnx/default_icon.jpg"
        subprocess.run([str(bin_ / f"elf2nro{exe}"), str(elf), str(out), f"--nacp={nacp}", *([f"--icon={icon}"] if icon.is_file() else [])], check=True)
    print(f"{out}: {out.stat().st_size} bytes")


if __name__ == "__main__":
    main()
