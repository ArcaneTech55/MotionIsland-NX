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
> **Status of 1.8:** builds, and passes its simulations and PC tests, some of them inside the running games. How it plays and how fast it
> runs have **not yet been confirmed on a Switch**. [docs/HARDWARE-TESTS.md](docs/HARDWARE-TESTS.md) lists what is open. Reports are welcome.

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
- The pointer is a real ray through the screen's plane, from the gyro alone. No sensor bar is needed or supported. It tells the movement
  you mean from the tremble of the hand, so it stands like a mouse pointer and still moves at once
- One stick click recentres at once

**Controllers**
- A right and a left Joy-Con become one player by themselves: the right one is the Wii Remote, the left one the Nunchuk
- Players keep their number, and their centre and drift, through sleep, an empty battery and reconnecting. The lights on the Joy-Cons show it
- No press is needed to join; a line at the start says what can be changed. Hold SL and SR for a second to split a
  pair into two players, and again to join them

**Speed, picture and sound** (mostly versions 1.2 to 1.5 of this work, see the [changelog](CHANGELOG.md))
- Native replacements for the hottest routines of Swordplay Showdown, checked against the translated code
- Sound on a host thread of its own, disc reads and saves in the background
- Ordered texture and palette updates; shaders for every known pipeline compiled in advance
- `speed.txt` beside each game says after a session how fast every sport ran on your console

**WuhuMotion Lab**, a small stand-alone test program, shows what a Joy-Con really reports and records it for analysis.

## Results

Everything in this table was measured **on a PC**, in simulation or in the PC test build. Console results will be added when there are any.

| What | 1.7 | 1.8 |
|---|---:|---:|
| Pointer held still by a normal hand, movement per frame (1920x1080) | 1.05 px | **0.68 px** |
| The same, a shaky hand | 7.30 px | **1.71 px** |
| Pointer past the target after a quick move, normal hand: mean / worst | 2.0 / 20.0 px | **1.3 / 13.5 px** |
| Delay of the pointer in moves of a few degrees, normal hand | **8 ms** | 22 ms |
| Direction of a sword at the moment of the read, cuts (RMS) | 1.25° | **1.12°** |
| Wii Sports' own code: distance from where the hand points, mean / 95 % | 0.62° / 2.68° | **0.33° / 0.86°** |
| Boxing and leaning in Baseball, same movements | | identical |
| 98 simulated swings: seen by tennis' first test / its stricter second one | 98 / 89 | 98 / 87 |
| Joy-Cons joining, splitting, sleeping, returning in another order: 12 stories, 4 ways the system can behave, both games | | 96 of 96 right |
| Code in the Switch build, Resort / Wii Sports | 50.0 / 31.4 MB | **45.7 / 30.0 MB** |

The paddle and the sword of Resort still have exactly the Joy-Con's angle, as since 1.7 (14° off on average before).

**What got worse, and what did not get better.** The calmer pointer is 14 ms later in small moves. It is also led by 8 ms instead of 25: that
takes about a third off the overshoot, but on a TV that needs 33 ms for its picture the pointer trails a quick move by a little more (1.99° instead of
1.68° RMS). `pointer_ahead 25` in `controls.cfg` gives the old lead back. Drift in a Joy-Con that is never put down is as in 1.7: with
0.3 °/s of drift left, 30° after three minutes. Two seconds on a table measure it, and a stick click recentres.

| Simulated, three minutes without putting the Joy-Con down | 1.5 | 1.6 | 1.7 and 1.8 |
|---|---:|---:|---:|
| Tilt error, typical Joy-Con: median / 95 % / worst | 2.12° / 3.12° / 20.6° | 0.56° / 2.11° / 3.7° | 0.61° / 2.12° / 3.7° |
| Heading error, typical Joy-Con: mean / worst | 7.9° / 22.3° | **6.7° / 17.3°** | 9.2° / 19.9° |

Run them yourself: `python tools/motion-bench/run.py`. It compares with Madgwick, Mahony, xioTechnologies' Fusion and
GamepadMotionHelpers too. The rows about the games' code come from tests that need your disc.

**Frame rate.** The games aim at 60 FPS. They hold it in most scenes with raised clocks. At stock clocks heavy scenes are expected to
drop below it: older console logs show Swordplay Showdown needing more than one frame's time. 1.5 takes about 20 % off its busiest thread
(PC), which may not be enough. 1.8 makes Resort's code 9 % smaller and Wii Sports' 4 %, which the PC does not reward (12.5 M cycles per frame in
Basketball before and after) and the Switch's small instruction cache may. Please send `speed.txt` if a sport is slow for you.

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
| Remote and Nunchuk for one player | Nothing: a right and a left Joy-Con belong together |
| One Joy-Con for each of two players | Hold SL and SR for a second. The games remember it. The same again on one of them joins a pair |
| Players, buttons, pointer speed | Hold + for 1.5 s (with one Joy-Con: press a stick, then hold + or - for 1.5 s) |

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
| `pointer_ahead` | 8 | Milliseconds the pointer is shown ahead, 0 to 40 |
| `players_menu` | 0 | 1 opens the players menu at every start, as up to 1.7 |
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
| Versions 1.6 to 1.8: everything in `source/motion`, WuhuMotion Lab, benchmark | this fork |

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
