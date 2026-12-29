# Notices

This repository is licensed under the GNU General Public License, version 3 (`LICENSE`).

It is a modified version of [Sports Collection NX](https://github.com/youlaX/sports-collection-nx), started from its commit `3b15c81` and changed
from 2026-12-20 on. The commit history shows every change.

| Part | Origin | Licence |
|---|---|---|
| `source/WiiSports-NX`, `source/WiiSportsResort-NX` | [Alex](https://github.com/Alexgg1014), changed by youla from 2026-12-12 on | GPLv3 |
| `scripts/analyze.py`, `xmatch.py`, `rekey.py` | ResortCompiled, redluigi323 | GPLv3 |
| `scripts/deko_native_modules.patch` and the Switch host code | KartPadNX, KawaiiBunga, used with permission and credit | GPLv3 |
| Joy-Con axis conversion | Follows nezumiiruka | GPLv2 or later |
| `source/sd/*/font_*.bin` | Dolphin Emulator's free replacement fonts | See the Dolphin project |
| `launcher/fonts/Nunito-*.ttf` | The Nunito Project Authors | SIL Open Font License 1.1 (`launcher/fonts/OFL-Nunito.txt`) |
| `source/motion`, `tools/motion-lab`, `tools/motion-bench`, versions 1.2 and later | MotionIsland NX contributors | GPLv3 |
| `source/tooling/mii` | Written for this project. The layout of the Wii's file follows the documentation in [SMGCommunity/Petari](https://github.com/SMGCommunity/Petari) | GPLv3 |
| `docs/images` | Photos: `joycons.jpg` from [rawpixel](https://www.rawpixel.com/image/6113825/photo-image-background-aesthetic-public-domain), `dock.jpg` by [bfishadow](https://commons.wikimedia.org/w/index.php?curid=128196663), `joycon-side.jpg` by [ShyAndroid](https://commons.wikimedia.org/w/index.php?curid=159530182), all cropped | CC0, CC BY 2.0, CC0 |
| `docs/images/icon.png` | [Wii Sports icon](https://www.steamgriddb.com/icon/112356) by SynergyPS3 on SteamGridDB, unchanged | Belongs to its maker, the Wii Sports logo to Nintendo. We found no stated licence; not covered by the GPL |
| `docs/images/game-*.jpg` | Screenshots of the games running in this project, cropped | The games and their art belong to Nintendo; not covered by the GPL |
| Launcher pictures and tune | Made for this project | GPLv3 |

## Inside the online installer

`docs/install/engine` holds these parts in compiled form, so that the page can build the games. Each one's source is at the
link, and [web/README.md](web/README.md) says how they were compiled.

| Part | Version | Licence |
|---|---|---|
| [WiiCompiled](https://github.com/patchzyy/Wiicompiled): runtime, and the translator as WebAssembly | `1912292c804f` | GPLv3 |
| [ResortCompiled](https://github.com/redluigi323/ResortCompiled) | `604878918c53` | GPLv3 |
| [KartPadNX](https://github.com/KawaiiBunga/KartPadNX) and its prebuilt libraries and renderer shaders | `8b4721a3c250`, `014cd11c83f7`, builder 0.5.0-Beta | GPLv3 |
| This project's own changes to them (`source/`) | this repository | GPLv3 |
| [LLVM](https://github.com/llvm/llvm-project/releases/tag/llvmorg-19.1.7): clang and lld as WebAssembly | 19.1.7 | Apache 2.0 with LLVM exception |
| [Emscripten](https://github.com/emscripten-core/emscripten) runtime in those | 7.0.5 | MIT |
| [devkitPro](https://github.com/devkitPro): devkitA64's libraries, libnx, Switch portlibs | from the `devkitpro/devkita64` image | Each library's own |
| [.NET runtime](https://github.com/dotnet/runtime) as WebAssembly | 9.0.5 | MIT |
| [YamlDotNet](https://github.com/aaubry/YamlDotNet) | 15.1.2 | MIT |

`docs/install/lib/disc.js` follows KartPadNX's disc reader (GPLv3). `docs/install/lib/nro.js` follows
[switch-tools](https://github.com/switchbrew/switch-tools) (ISC).

## Only fetched, never included

`tools/motion-bench/run.py` downloads [Fusion](https://github.com/xioTechnologies/Fusion) and
[GamepadMotionHelpers](https://github.com/JibbSmart/GamepadMotionHelpers) (both MIT) to compare with. Neither is part of the games.
`motionisland-lab.nro` is linked with [libnx](https://github.com/switchbrew/libnx) (ISC) and newlib.

No Nintendo code, data, artwork or music is included.
