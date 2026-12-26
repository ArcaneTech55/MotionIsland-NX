# WuhuMotion NX

*Wii Sports* and *Wii Sports Resort* as native Nintendo Switch homebrew, with the Joy-Con motion pipeline rebuilt from the sensor up.

[![Licence: GPL v3](https://img.shields.io/badge/licence-GPLv3-blue.svg)](LICENSE)
![Platform: Nintendo Switch](https://img.shields.io/badge/platform-Nintendo%20Switch%20(AArch64)-red.svg)
![Language: C++20](https://img.shields.io/badge/C%2B%2B-20-00599C.svg)

WuhuMotion NX is a fork of [**Sports Collection NX**](https://github.com/youlaX/sports-collection-nx) by
[Alex](https://github.com/Alexgg1014) and [youla](https://github.com/youlaX). They ported both games, and everything here stands on
their work. The games are **statically recompiled**: their PowerPC code is translated to C++ and compiled for the Switch's ARM64
processor. It is not an emulator. [What this fork adds](#upstream-and-this-fork) is listed separately from what it inherited.

> [!IMPORTANT]
> There is no game code, game data or finished game NRO in this repository or its releases. You build the games on your own PC from
> your own disc. Do not share the NROs you build: they contain translated game code.

> [!NOTE]
> **Status of 1.7:** builds, and passes its simulations and PC tests, some of them inside the running game. How it feels has **not yet been
> confirmed on a Switch**. [docs/HARDWARE-TESTS.md](docs/HARDWARE-TESTS.md) lists what is open. Reports are welcome.

## Features

**Motion** ([how it works](docs/MOTION.md))
- In Table Tennis and Swordplay the paddle and the sword now have exactly the angle of the Joy-Con. The game's own estimate, made for a Wii
  Remote that sees a sensor bar, used to pull them back towards level
- Every player has a filter, a centre and a recentring click of their own. Where someone stands, where the console stands and what the
  others do makes no difference
- An error-state Kalman filter follows each Joy-Con's orientation, gyro drift **and accelerometer error** together
- Gyro drift is only measured while a Joy-Con verifiably lies still. A movement is never taken for drift
- Sensors are read on a thread of their own every 4 ms, independent of the frame rate, and no sample is dropped or used twice
- Direction and pointer are brought forward to the moment the game reads them, so the age of a radio packet does not show as lag or jitter
- The pointer is a real ray through the screen's plane, from the gyro alone. No sensor bar is needed or supported
- One stick click recentres at once

**Speed, picture and sound** (versions 1.2 to 1.5 of this work, see the [changelog](CHANGELOG.md))
- Native replacements for the hottest routines of Swordplay Showdown, checked against the translated code
- Sound on a host thread of its own, disc reads and saves in the background
- Ordered texture and palette updates; shaders for every known pipeline compiled in advance

**WuhuMotion Lab**, a small stand-alone test program, shows what a Joy-Con really reports and records it for analysis.

## Results

Everything in this table was measured **on a PC**, in simulation or in the PC test build. Console results will be added when there are any.

| What | 1.6 | 1.7 |
|---|---:|---:|
| **In the running game:** angle between the Joy-Con and the paddle, mean / worst | 14.0° / 64° | **0.0° / 0.0°** |
| **In the running game:** angle between the Joy-Con and the sword, mean / worst | 13.7° / 68° | **0.0° / 0.0°** |
| Two players moving differently at once, same angle, both sports | not measured | **0.0° for both** |
| Four players, Wii Sports' controller code: change in one player's pointer and acceleration caused by the others, or by standing up to 52° to the side | not measured | **none, bit for bit** |
| Drift measurements taken while a hand holds the Joy-Con (simulated hands, 0 is right) | many, by design | **0** |
| Worst heading error in a sport, sensor without drift: mean of 27 cases | 1.35° | **0.24°** |
| Pointer's false movement per frame while aiming, picture 33 ms late (RMS) | 0.160° | **0.142°** |

The first two rows follow a Joy-Con with known angles through swings and rolls. They show that the game uses the right angle, not that a
real Joy-Con's angle is known to that precision; that is the filter's job:

| Simulated, three minutes without putting the Joy-Con down | 1.5 | 1.6 | 1.7 |
|---|---:|---:|---:|
| Tilt error, typical Joy-Con: median / 95 % / worst | 2.12° / 3.12° / 20.6° | 0.56° / 2.11° / 3.7° | 0.61° / 2.12° / 3.7° |
| Tilt error, poorly calibrated Joy-Con: median / 95 % / worst | 4.36° / 6.54° / 22.8° | 1.18° / 4.73° / 9.0° | 1.43° / 4.79° / 9.1° |
| Heading error, typical Joy-Con: mean / worst | 7.9° / 22.3° | **6.7° / 17.3°** | 9.2° / 19.9° |
| Direction at the moment of the read, sword cuts (RMS) | 5.16° | 1.24° | 1.25° |

**What 1.7 gives up.** It no longer guesses drift in the hand, because that guess could not be told from a slow movement. A Joy-Con that is
never put down therefore keeps the drift it has: with 0.04 °/s left, the heading is wrong by 11.5° instead of 8.7° at the worst moment, and
with 0.3 °/s by about 15° more than in 1.6. Two seconds on a table measure it, and a stick click recentres. The table of 1.6 also gave the
pointer's false movement as 0.234° -> 0.023°. That was for a screen without any delay; with a real one it was 0.257° -> 0.160°.

Run them yourself: `python tools/motion-bench/run.py`. It compares with Madgwick, Mahony, xioTechnologies' Fusion and
GamepadMotionHelpers too. The rows about the running game, the players and the 27 cases come from tests that run the games' own code and
need your disc.

**Frame rate.** The games aim at 60 FPS. They hold it in most scenes with raised clocks. At stock clocks heavy scenes are expected to
drop below it: older console logs show Swordplay Showdown needing more than one frame's time. 1.5 takes about 20 % off its busiest thread
(PC), which may not be enough. 1.6 and 1.7 keep 1.5's speed work and add none.

## Install

You need Windows 10 or 11, [Python 3.12](https://www.python.org/downloads/) or newer, 16 GB of memory, 12 GB of free space, your own image
of the American disc with both games on it (`SP2E01`), and a Switch that runs homebrew.

1. Get the source: the zip of the [latest release](https://github.com/ArcaneTech55/WuhuMotion-NX/releases/latest), or
   `git clone https://github.com/ArcaneTech55/WuhuMotion-NX`. Put it in a short path without spaces, such as `C:\wuhumotion`.
2. Drag your disc image onto **`Build-WuhuMotion.cmd`**, or run
   ```
   python web/build_pc.py <disc image> <output folder>
   ```
   The first run downloads about 1.9 GB of compilers and sources from their own pages and checks them. Nothing is uploaded.
3. Copy the finished `switch` folder to the root of the SD card. If you already have the games, copy only `wiisports.nro` and
   `wiisportsresort.nro` to keep your saves and settings.
4. On the Switch, hold **R** while starting any game to open the homebrew menu, then start the launcher or a game. The Album does not
   give the games enough memory.

The upstream project's [web installer](https://youlax.github.io/sports-collection-nx/install/) needs only a browser, but it builds
**upstream's version**, without the work described here.

## Controls

| You want | Do this |
|---|---|
| Recentre pointer and direction | Click the stick, pointing at the middle of the screen |
| Measure the gyro's drift | Lay the Joy-Con on a table for two seconds |
| Players, buttons, pointer speed | Hold + for 1.5 s (with one Joy-Con: press a stick, then hold + or - for 1.5 s) |
| Remote and Nunchuk for one player | In the menu: left or right on the opposite Joy-Con |
| Another player with one Joy-Con | In the menu: press a button on that Joy-Con |

| Wii Remote | Right Joy-Con | Left Joy-Con |
|---|---|---|
| A | A | Right |
| B | ZR | ZL |
| 1 / 2 | X / Y | Up / Left |
| + / - | + / B | SL / - |

Hold a Joy-Con like a Wii Remote: rail to the side, top edge to the TV.

**Several players on one TV.** Each player points at the middle of the screen from where they stand and clicks the stick once. That
direction is then forward for this player only.

`controls.cfg` beside each game takes these settings too:

| Key | Default | |
|---|---:|---|
| `pointer_yaw`, `pointer_pitch` | 35, 25 | Degrees from the middle to the edge of the screen |
| `pointer_ahead` | 25 | Milliseconds the pointer is shown ahead, 0 to 40 |
| `gyro_zero_drift` | 1 | The system's own drift correction: 0 loose, 1 standard, 2 tight |

## Architecture

```
your disc ─► main.dol ─► translator (PowerPC → C++) ─► clang / lld ─► wiisports.nro, wiisportsresort.nro
                                                          ▲
           native runtime: motion, graphics (GX → deko3d), sound, files, menus
```

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) describes the threads, the graphics path and how the changes are applied.
[docs/PORTING-A-WII-GAME.md](docs/PORTING-A-WII-GAME.md) is upstream's guide to porting another game.

| Folder | What is in it |
|---|---|
| `source/motion/` | The motion pipeline: filter, timing, pointing, direction, Resort's paddle and sword. Header-only C++ |
| `source/WiiSports-NX/`, `source/WiiSportsResort-NX/` | Each game's controllers, native routines, address maps and build scripts |
| `source/tooling/` | Changes to the runtime, by version, and the tools that made them |
| `tools/motion-lab/` | The Joy-Con test for the Switch |
| `tools/motion-bench/` | The simulations behind the table above |
| `launcher/`, `web/`, `docs/install/` | Upstream's launcher, builder and web installer |

## Build steps for developers

```
python source/build_nx.py tools                  unpack the toolkit (web/build_pc.py does this and fetches the sources)
python source/build_nx.py sports                 stage, translate, configure, compile Wii Sports
python source/build_nx.py resort compile         only the last step, after a change to the staged tree
python source/build_nx.py lab wuhumotion-lab.nro the test program; needs no game files
python tools/motion-bench/run.py                 the simulations; needs clang++ or g++
```

`NX_JOBS` sets the number of compilers (default 5; each can need 2.5 GB). The lab also builds with a normal devkitPro installation:
`python tools/motion-lab/build.py`.

## Limitations

- Joy-Cons and Pro Controller only. Real Wii Remotes are not supported.
- Nothing measures where the TV is, so heading drifts slowly. Click the stick to recentre.
- A Joy-Con with a faulty accelerometer still points wrongly for its first seconds. If WuhuMotion Lab shows an acceleration far from
  1.000 g at rest, recalibrate it in the console's System Settings.
- Weak jabs in Boxing are not counted. The game asks the same of a real Wii Remote (simulated: 129 of 216 jabs, with Joy-Cons 128).
- At stock clocks, heavy scenes can run below 60 FPS.
- Only the American two-game disc `SP2E01` is supported.
- Baseball can stay on its VS screen until A is pressed a few times (upstream issue).

## Upstream and this fork

| | Who |
|---|---|
| Both ports, address maps, the first native controllers | [Alex](https://github.com/Alexgg1014) |
| Launcher, web installer, players menu, PC builder, versions up to 1.1 | [youla](https://github.com/youlaX) and Alex |
| Versions 1.2 to 1.5: loading, sound threads, texture ordering, native hot paths, first Kalman drift estimate | this fork |
| Versions 1.6 and 1.7: everything in `source/motion`, WuhuMotion Lab, benchmark | this fork |

The commit history keeps upstream's commits as they were. This fork's work begins after `3b15c81`.

### How this fork was made

The maintainer directed the project, tested it on a real Switch, and helped debug it and review the changes. Most of the code was
written with AI assistants working to that direction, as parts of upstream were. The maintainer's part:

- **Direction and requirements**: what each version had to fix and in what order, Joy-Cons only, stock clocks as the target, saves
  and Miis never touched
- **Testing on a Switch**: playing the builds up to 1.6 and reporting what no PC test showed, such as the crashes in 1.3, the Power
  Cruising crash, slowdowns and music drifting in Showdown, and the drift, wrong angles and missed fast swings that led to 1.6, and the sensor bar's lag and
  the still restricted paddle that led to 1.7
- **Debugging**: finding ways to reproduce faults, for example slicing the same object repeatedly to break Speed Slice, and spotting
  that the broken Mii portraits were one fault shared by all sports
- **Design of the 1.6 and 1.7 controls**: orientation kept separate from the pointer, no duplicate filtering, calibration for each Joy-Con and only at rest,
  immediate recentring

## Acknowledgements

| Who | What |
|---|---|
| [patchzyy](https://github.com/patchzyy/Wiicompiled) | WiiCompiled, the recompiler |
| [redluigi323](https://github.com/redluigi323/ResortCompiled) | ResortCompiled |
| [KawaiiBunga](https://github.com/KawaiiBunga/KartPadNX) | KartPadNX, the Switch toolkit |
| [Luke Street](https://github.com/encounter/aurora) | Aurora and nod |
| [switchbrew](https://github.com/switchbrew/libnx), devkitPro, deko3d | libnx, toolchain, graphics API |
| [WiiBrew](https://wiibrew.org/) | Documentation of the Wii Remote and MotionPlus |
| [xioTechnologies](https://github.com/xioTechnologies/Fusion), [JibbSmart](https://github.com/JibbSmart/GamepadMotionHelpers) | Filters compared with in the benchmark (not used in the games) |
| [ChanseyIsTheBest](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), [Guto Recomp](https://github.com/gerisson1996/gow-collection-nx) | Guides and ideas upstream built on |
| Dolphin, Nunito | Replacement fonts, typeface |

## Licence

GPLv3, as the projects it comes from. See [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).

This is an unofficial fan project, not connected to or approved by Nintendo. Game and console names belong to their owners and are used
only to say what the software works with.
