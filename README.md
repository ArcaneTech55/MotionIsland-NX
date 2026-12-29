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
> **Status of 2.4:** builds, and its motion code was checked by replaying recordings from a real Switch. How it plays has
> **not yet been confirmed on a Switch**. [docs/HARDWARE-TESTS.md](docs/HARDWARE-TESTS.md) lists what is open. Reports are welcome.

## Features

**Motion** ([how it works](docs/MOTION.md))
- In Table Tennis and Swordplay the paddle and the sword now have exactly the angle of the Joy-Con. The game's own estimate, made for a Wii
  Remote that sees a sensor bar, used to pull them back towards level
- Every player has a filter, a centre and a recentring click of their own. Where someone stands, where the console stands and what the
  others do makes no difference
- An error-state Kalman filter follows each Joy-Con's orientation, gyro drift **and accelerometer error** together
- Gyro drift is measured while a Joy-Con verifiably lies still. A slow aim is never taken for drift. **Lay both Joy-Cons on a table for three
  seconds once**, while a game runs: every Joy-Con's own calibration is kept in `calibration.cfg`
- Sensors are read on a thread of their own every 4 ms, independent of the frame rate, and no sample is dropped or used twice
- Direction and pointer are brought forward to the moment the game reads them, so the age of a radio packet does not show as lag or jitter
- The pointer is a real ray through the screen's plane, from the gyro alone. No sensor bar is needed or supported. It tells the movement
  you mean from the tremble of the hand, so it stands like a mouse pointer and still moves at once
- A wrong sense of level and a wrong gain of the gyro are found from the player's own movements, for each Joy-Con, while the game runs
- One stick click recentres, as soon as the hand has arrived

**Controllers**
- A right and a left Joy-Con become one player by themselves: the right one is the Wii Remote, the left one the Nunchuk
- Players keep their number, and their centre and drift, through sleep, an empty battery and reconnecting. The lights on the Joy-Cons show it
- No press is needed to join; a line at the start says what can be changed. Hold SL and SR for a second to split a
  pair into two players, and again to join them

**Speed, picture and sound** (mostly versions 1.2 to 1.5 of this work, see the [changelog](CHANGELOG.md))
- Native replacements for the hottest routines of Swordplay Showdown, checked against the translated code
- Sound on a host thread of its own, disc reads and saves in the background
- Ordered texture and palette updates; shaders for every known pipeline compiled in advance; a surface that is not ready is waited for
  instead of left out
- `speed.txt` beside each game says after a session how fast every sport ran on your console

**WuhuMotion Lab**, a small stand-alone test program, shows what a Joy-Con really reports and records it for analysis.

## Results

Everything in this table was measured **on a PC**, in simulation or in the PC test build. Console results will be added when there are any.

| What | 1.8 | 1.9 | 2.0 |
|---|---:|---:|---:|
| Frames in four seconds with 10 % of the Joy-Con's packets lost (240 is right) | | 160 | **240** |
| Longest stall in the same test | | 281 ms | **none** |
| Pointer held still by a normal hand, movement per frame (1920x1080) | 0.68 px | **0.60 px** | 0.93 px |
| The same, a shaky hand | 1.84 px | **1.51 px** | 2.91 px |
| Small moves, half-way: steady hand | 13 ms late | 10 ms late | **8 ms late** |
| The same, normal hand | 20 ms late | 13 ms late | **9 ms late** |
| The same, shaky hand | 29 ms late | 21 ms late | **12 ms late** |
| Past the target after a quick move, normal hand: mean / worst | 0.4 / 4.0 px | 0.4 / 3.9 px | **0.2** / 4.0 px |
| Heading error after three minutes in the hand, typical Joy-Con | 9.2° | 7.9° | 9.2° |
| Direction of a sword at the moment of the read, cuts (RMS) | 1.12° | 1.07° | 1.12° |

Measured for 1.8: boxing and leaning in Baseball are identical to 1.7 for the same movements; 98 of 98 simulated
swings pass tennis' first test and 87 its stricter second one (1.7: 98 and 89); Joy-Cons joining, splitting, sleeping and returning in another
order end up right in 96 of 96 cases. The paddle and the sword of Resort have exactly the Joy-Con's angle, as since 1.7.

**What 2.0 gave up.** The motion code is simpler and trusts the Joy-Con's gyro as it is. A pointer held still moves more than in 1.9, most of all
with a shaky hand, and is quicker in return. Drift is no longer guessed at in the hand or remembered from another day: lay the Joy-Con down
for two seconds and it is measured anew.

Run them yourself: `python tools/motion-bench/run.py`. It compares with Madgwick, Mahony, xioTechnologies' Fusion and
GamepadMotionHelpers too. The rows about the games' code come from tests that need your disc.

**Frame rate.** The games aim at 60 FPS. On a Switch at 1785 MHz, 1.9 held it with 0.4 to 1 % late pictures in Archery, Cycling and the menus.
At the stock 1020 MHz the busiest thread would need 54 to 86 % of its time there on average and more than all of it in the busiest seconds, so
drops are to be expected, most of all in Swordplay Showdown. That is a calculation; a recording at stock clocks is still missing. Please send
`speed.txt`.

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
| `pointer_yaw`, `pointer_pitch` | 20, 14 | Degrees from the middle to the edge of the screen |
| `pointer_ahead` | 8 | Milliseconds the pointer is shown ahead, 0 to 40 |
| `players_menu` | 0 | 1 opens the players menu at every start, as up to 1.7 |
| `gyro_zero_drift` | 0 | The system's own drift correction: 0 loose, 1 standard (up to 2.2), 2 tight |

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
| Versions 1.6 to 2.0: everything in `source/motion`, WuhuMotion Lab, benchmark | this fork |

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
