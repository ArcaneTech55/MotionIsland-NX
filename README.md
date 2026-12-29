<div align="center">

<a href="https://www.steamgriddb.com/icon/112356"><img src="docs/images/icon.png" alt="Wii Sports icon, white sports symbols on blue" width="170"></a>

# MotionIsland NX

**Wii Sports** and **Wii Sports Resort**, running natively on your **Nintendo Switch**.<br>
Real motion controls, rebuilt for Joy-Cons.<br>
<sub>An unofficial fan project, not made by Nintendo</sub>

[![Download](https://img.shields.io/badge/Download-latest%20release-E60012?style=for-the-badge)](https://github.com/ArcaneTech55/MotionIsland-NX/releases/latest) [![Install](https://img.shields.io/badge/How%20to-install-00A8D6?style=for-the-badge)](#install) [![Controls](https://img.shields.io/badge/See%20the-controls-2EA043?style=for-the-badge)](#controls) [![Fixes](https://img.shields.io/badge/Read%20the-code%20fixes-F28C28?style=for-the-badge)](docs/FIXES.md)

<img src="docs/images/game-watermelon.jpg" alt="Two players slicing a watermelon in Speed Slice" width="860">

</div>

**This isn't an emulator.** The games' code gets translated to C++ and built for the Switch itself, so they run natively.

> [!IMPORTANT]
> **No game files are included.** You build the games on your PC from **your own disc**. Please don't share the finished NROs.

<p align="center">
<img src="docs/images/game-egg.jpg" alt="A sliced egg in Speed Slice" width="32%">
<img src="docs/images/game-orange.jpg" alt="A sliced orange in Speed Slice" width="32%">
<img src="docs/images/game-showdown.jpg" alt="A 5-hit combo on the bridge in Swordplay Showdown" width="32%">
<br><sub>Speed Slice and Showdown, straight from the game</sub>
</p>

## Features

| Feature | What you get |
|---|---|
| **All 17 sports** | Everything from both games |
| **Real Joy-Con motion** | Paddles and swords turn exactly as your hand does |
| **No sensor bar** | The pointer works from the gyro alone |
| **Play together** | Every player has their own centre and calibration |
| **It remembers you** | Each Joy-Con's calibration is kept between sessions |
| **Stock clocks** | Runs well without overclocking, played on my own Switch with 2.4 |
| **Your saves are safe** | Saves and Miis stay when you update |

## Install

<img src="docs/images/dock.jpg" alt="A Switch in its dock with a green and a pink Joy-Con" width="400" align="right">

**You need**
- A Switch that runs **homebrew**
- **Your own image** of the American two-game disc (`SP2E01`)
- A **Windows 10 or 11** PC with 16 GB of memory and 12 GB of free space
- [**Python 3.12**](https://www.python.org/downloads/) or newer

**Steps**

1. **Download** the [latest release](https://github.com/ArcaneTech55/MotionIsland-NX/releases/latest) and unpack it to a short path, such as `C:\motionisland`.
2. **Drag** your disc image onto **`Build-MotionIsland.cmd`**. The first run downloads about 1.9 GB of tools. Nothing is uploaded.
3. **Copy** the finished `switch` folder to the root of your SD card. To update, copy only `wiisports.nro` and `wiisportsresort.nro`.
4. **Play:** on the Switch, hold **R** while starting any game to open the homebrew menu, and start a game from there.

> [!TIP]
> **First start:** lay both Joy-Cons on a table for three seconds while the game runs. That's how it learns their drift, and it remembers it for next time.

## Controls

<p align="center"><img src="docs/images/joycons.jpg" alt="A blue and a red Joy-Con in their grip on a wooden table" width="600"></p>

| You want | Do this |
|---|---|
| **Recentre pointer and direction** | Click the stick, pointing at the middle of the screen |
| **Measure the gyro's drift** | Lay the Joy-Con on a table for two seconds |
| **Remote and Nunchuk for one player** | Nothing! A right and a left Joy-Con find each other |
| **One Joy-Con for each of two players** | Hold SL and SR for a second. Do it again to join them back together |
| **Players, buttons, pointer speed** | Hold + for 1.5 s (with one Joy-Con: press a stick, then hold + or - for 1.5 s) |

<p align="center"><img src="docs/images/joycon-side.jpg" alt="A purple and an orange Joy-Con from the side, with their SL and SR buttons" width="460"><br><sub><b>SL</b> and <b>SR</b> are on the side of each Joy-Con</sub></p>

| Wii Remote | Right Joy-Con | Left Joy-Con |
|---|---|---|
| A | A | Right |
| B | ZR | ZL |
| 1 / 2 | X / Y | Up / Left |
| + / - | + / B | SL / - |

Hold a Joy-Con like a Wii Remote: rail to the side, top edge to the TV.

**Playing together?** Everyone points at the middle of the screen from where they stand and clicks the stick once. That's forward for you, and only you.

Want to tweak it? Put these into `controls.cfg` in the game's folder:

| Key | Default | |
|---|---:|---|
| `pointer_yaw`, `pointer_pitch` | 20, 14 | Degrees from the middle to the edge of the screen |
| `pointer_ahead` | 8 | Milliseconds the pointer is shown ahead, 0 to 40 |
| `players_menu` | 0 | 1 opens the players menu at every start, as up to 1.7 |
| `gyro_zero_drift` | 0 | The system's own drift correction: 0 loose, 1 standard (up to 2.2), 2 tight |

## How it works

```
your disc ─► translator (PowerPC → C++) ─► compiler ─► native Switch app
                                              ▲
                  runtime: motion, graphics, sound, files, menus
```

| Part | How it's done |
|---|---|
| **Reading the Joy-Cons** | Every 4 ms on its own thread. Lost a packet? It just keeps going |
| **Which way you're facing** | A Kalman filter that knows gyros drift and sensors lie a bit |
| **Calibration** | Drift, gyro and accelerometer errors, for each Joy-Con |
| **Pointer** | A straight line from your Joy-Con to the screen. Calm when you're calm, quick when you're quick |
| **Graphics** | The Wii's drawing commands turned into Switch ones, with shaders ready in advance |
| **Sound, disc, saves** | In the background, so the game doesn't wait for them |

Want the details? See [how the motion works](docs/MOTION.md), [how it all fits together](docs/ARCHITECTURE.md) and [the benchmarks](docs/BENCHMARKS.md).

## Code fixes

| What happened | Why | Now |
|---|---|---|
| **"Forward" slowly wandered off** | The Switch hid the drift behind a fake zero | The real drift gets measured and saved |
| **Paddles and swords were tilted** | The Joy-Cons were wrong about "down" by 9 to 21 degrees | The game works that out while you play |
| **It could freeze when a packet got lost** | It waited for a packet that was never coming | It reads what's there and moves on |
| **Paddles got pulled back to level** | The game was looking for a sensor bar. There isn't one | They use your real angle |
| **Cars changed colour in Speed Slice** | A graphics setting was written too early | It happens in the same order as on a Wii |
| **Blue corner in Island Flyover** | Transparency got mistaken for blue | Tunnels look like tunnels |
| **Memory kept filling up** | 15 MB leaked every minute | It gets handed back |
| **Miis with no face** | Their memory was deleted before they were drawn | It waits until the drawing is done |

Here's the memory leak. It cleared the buffer but only gave back the newest block. Why throw the rest away? So:

```diff
-    dkCmdBufClear(R.cmd);           // forgets every block but the newest
+    recycle_control_chunks(R.cmd);  // hand them all back first
+    dkCmdBufClear(R.cmd);
```

**[Read all the big ones here](docs/FIXES.md)**, with before and after code. Every version is in the [changelog](CHANGELOG.md).

## Good to know

- **You'll still recentre now and then.** A gyro can't see your TV. Just click the stick
- **American disc only** (`SP2E01`), with Joy-Cons or a Pro Controller
- **Weak jabs in Boxing don't count.** That's the game, a real Wii Remote has the same problem
- **2.4 feels good on a real Switch**, but nobody has measured its drift there yet. [Want to help test?](docs/HARDWARE-TESTS.md)

## For developers

**[Build it yourself, and change it](docs/BUILDING.md)** has everything: what gets downloaded, how to change something, and where the speed comes from.

```
python source/build_nx.py tools      unpack the tools (web/build_pc.py fetches them)
python source/build_nx.py sports     build Wii Sports
python source/build_nx.py resort     build Wii Sports Resort
python source/build_nx.py lab motionisland-lab.nro
```

Running out of memory? Lower `NX_JOBS`. It runs 5 compilers by default, and each can need 2.5 GB.

| Folder | Contents |
|---|---|
| `source/motion/` | Motion code, shared by both games |
| `source/WiiSports-NX/`, `source/WiiSportsResort-NX/` | Controllers, native routines and address maps |
| `source/tooling/` | Changes to the runtime |
| `tools/` | MotionIsland Lab and the motion benchmark |
| `launcher/`, `web/` | Launcher and PC builder |

## How it was made

I develop this project with AI assistance. I decide what each version has to do, test it on my own Switch, track down faults and
make manual fixes. Most of the redundant code was written with AI assistants but manual fixes were done as the AI often makes mistakes and introduces unnecessary memory leaks for some reason.

Playing it for real showed what no PC test did: crashes, drift, wrong paddle angles, missed swings and music falling behind.
I also helped track down the memory leaks, worked out how to break Speed Slice on purpose (just keep cutting the same thing), and noticed that the
broken Miis were the same bug in every sport.

## Thanks

| Who | What |
|---|---|
| [patchzyy](https://github.com/patchzyy/Wiicompiled) | WiiCompiled, the recompiler |
| [redluigi323](https://github.com/redluigi323/ResortCompiled) | ResortCompiled |
| [KawaiiBunga](https://github.com/KawaiiBunga/KartPadNX) | KartPadNX, the Switch toolkit |
| [Luke Street](https://github.com/encounter/aurora) | Aurora and nod |
| [switchbrew](https://github.com/switchbrew/libnx), devkitPro, deko3d | libnx, toolchain, graphics API |
| [WiiBrew](https://wiibrew.org/) | Documentation of the Wii Remote and MotionPlus |
| [xioTechnologies](https://github.com/xioTechnologies/Fusion), [JibbSmart](https://github.com/JibbSmart/GamepadMotionHelpers) | Filters compared with in the benchmark (not used in the games) |
| [ChanseyIsTheBest](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), [Guto Recomp](https://github.com/gerisson1996/gow-collection-nx) | Guides and ideas |
| Dolphin, Nunito | Replacement fonts, typeface |

Icon: [Wii Sports icon](https://www.steamgriddb.com/icon/112356) by **SynergyPS3** on SteamGridDB.

Game pictures: screenshots of this project, Speed Slice on a real Switch and Showdown in the PC test build. The games and their art belong to Nintendo.

Photos: Joy-Cons in their grip from [rawpixel](https://www.rawpixel.com/image/6113825/photo-image-background-aesthetic-public-domain) (CC0),
[Switch in its dock](https://commons.wikimedia.org/w/index.php?curid=128196663) by bfishadow ([CC BY 2.0](https://creativecommons.org/licenses/by/2.0/), cropped),
[Joy-Cons from the side](https://commons.wikimedia.org/w/index.php?curid=159530182) by ShyAndroid (CC0).

## Licence

GPLv3, see [LICENSE](LICENSE). [NOTICE.md](NOTICE.md) lists the origin and licence of each part.

This is an unofficial fan project. It has nothing to do with Nintendo, and they haven't approved it.
