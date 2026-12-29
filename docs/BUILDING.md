# Build it yourself, and change it

Everything you need to build both games is in this repo or gets downloaded for you. The only thing you have to bring is **your own disc** (`SP2E01`).

## Just build it

1. Install [Python 3.12](https://www.python.org/downloads/) or newer
2. Unpack the source to a short path without spaces, like `C:\motionisland`
3. Drag your disc image onto **`Build-MotionIsland.cmd`**

You get an `sd-card` folder with both games and the launcher. Copy its `switch` folder to your SD card. If the build stops, just start it again, it carries on where it can.

**You need** 64-bit Windows 10 or 11, 16 GB of memory and 12 GB of free space.

## What gets downloaded

About 1.9 GB, only the first time. Every one is locked to an exact version, so an update somewhere else can't suddenly break your build.

| What | From |
|---|---|
| **WiiCompiled, ResortCompiled, KartPadNX** | GitHub |
| **KartPadNX builder 0.5.0** | GitHub |
| **Clang 19, CMake, Ninja, nodtool** | GitHub |
| **.NET** | Microsoft, if you don't have it |
| **Python** (a small copy for the tools) | python.org |
| **devkitA64, libnx, deko3d** | devkitPro's page on Docker Hub |

> [!TIP]
> Want to be safe if one of those links ever dies? After your first build, keep a copy of `work/dl`, `work/external` and `build`. Keep it to yourself though: `build` has
> pieces of the game in it, and devkitPro doesn't want its files shared somewhere else.

## Change something

```
python source/build_nx.py sports           build all of Wii Sports
python source/build_nx.py resort           build all of Wii Sports Resort
python source/build_nx.py resort compile   only the last step
python source/build_nx.py lab lab.nro      the Joy-Con test app, no game in it
```

Run the drag and drop build once first, it gets the tools and reads your disc. The steps are `stage`, `translate`, `configure` and `compile`. Give one and it builds from there to the end.

- **Change files in `source/`, never in `build/`.** `build/` gets thrown away and made again by `stage`
- **After a change in `source/`, start from `stage`.** It only recompiles what's different
- **The finished games** land in `out/`, the logs in `build/logs/`
- **Running out of memory?** Set `NX_JOBS` to a lower number. Each compiler can need 2.5 GB

## Where the speed comes from

All of this is on by default, so your build gets it too.

| What we did | Where |
|---|---|
| **The busiest functions sit next to each other**, so the Switch finds them faster | `work/pgo/*.order.ld` |
| **Slow game functions rewritten** in C++ and NEON | `source/tooling/performance15.py`, `platform/switch/wsports_natives.cpp` |
| **Cheaper pixel shaders** that give the same picture | `source/tooling/edits_tev.py` |
| **Shaders ready before you play**, so the first visit to a sport doesn't stutter | `source/<game>/deko/` |
| **Fewer steps for every draw** | `source/tooling/draw15.patch`, `graphics15.py` |
| **Sound on its own thread** | `source/tooling/soundhost15.py` |
| **Faster memory for small stuff** | `source/tooling/malloc_switch.c` |
| **The memory leak fix** | `source/tooling/edits_12.py` |
| **Simpler maths where the result is the same** | `single_fma` in `source/build_nx.py` |

**Something to play with:** `source/tooling/pgo/wsr.extbin` is a speed profile of Resort that tells the compiler what runs most. Set `NX_PGO=1` and build Resort to use it. It's off
because it barely helped on a PC, and nobody has proven it on a Switch. There's none for Wii Sports.

## Where the motion lives

`source/motion/`, shared by both games. [How the motion works](MOTION.md) explains it, and `python tools/motion-bench/run.py` tests it without a Switch (that one needs `clang++` or `g++`).

## Before you share anything

Share your **code**, not your **build**. The finished NROs, `build/`, `out/`, `sd-card/` and most of `work/` come from your disc. Git ignores them already, so leave it that way.
