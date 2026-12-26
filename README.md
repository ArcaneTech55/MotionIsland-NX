# Sports Collection NX

*Wii Sports* and *Wii Sports Resort* as native Nintendo Switch homebrew, with one launcher for both. Made through static
recompilation: the games' code is translated to C++ and compiled for the Switch. It is not an emulator.

**[Open the web installer](https://youlax.github.io/sports-collection-nx/install/)**

> [!IMPORTANT]
> This repository has no game code, game data or finished NROs. The installer makes them in your browser, from your own disc.
> Do not share the NROs it makes: they contain translated game code.

**Original author:** [Alex](https://github.com/Alexgg1014), who started the port and got both games running.
**Port continued by:** youla, with the work listed under [What changed](#what-changed-since-the-first-version).

## Important: clock speed

The games never raise your console's clocks. (From 1.1, handheld mode uses Nintendo's stock 460.8 MHz GPU profile; see
[Version 1.1](#version-11-in-testing).) For smooth gameplay, these are the speeds they were tested at. Set them
yourself with a clock tool such as sys-clk or Horizon OC:

| Part | Handheld | Docked |
|---|---|---|
| CPU | 1785 MHz | 1785 MHz |
| GPU | 768 MHz | 921 MHz |
| Memory | 1600 MHz | 1600 MHz |

> [!WARNING]
> **Switch v1 or Lite:** do not simply copy these. They can be too much for your console, above all in handheld mode. Read up
> on safe limits for your model first. Raising clocks makes more heat, uses more battery and is at your own risk.

At stock speed the games run, but matches slow down.

## Version 1.5, both games (in testing)

Measured in the PC test build and in simulations; speed, feel, sound and flicker still have to be confirmed on a console.

- **Motion**: the pointer no longer steers the controller's direction (it caused locked paddles and an unwanted pull to the centre).
  The game now learns each sensor's drift carefully, for the small errors a calibrated Joy-Con really has. Simulated: a paddle held for
  a minute ends at most 1.7 degrees off instead of 59; slow aiming stays within 0.3 degrees. With a very steady hand, golf and bowling
  can drift a few degrees more than in 1.4; clicking the stick recentres.
- **Pointer** is shown 24 ms ahead of the hand (12 ms in 1.4; `pointer_ahead` in `controls.cfg`, 0 = off).
- **Colours and textures**: a palette or texture changed in place is now always read again, a possible cause of flicker.
- **Speed**: in Resort's Swordplay Showdown about 20 % less work for the game thread (PC). Whether the heaviest fights now hold 60 FPS at
  stock clocks is not known.
- **Sound** is computed on a thread of its own, so a slow frame no longer delays it. If the sound or stability got worse, put
  `wsports_snd_host 0` in the game's `perf.cfg`: that is the way 1.4 did it.

## Version 1.4, Wii Sports (in testing)

The Resort work of 1.2 to 1.4, moved to this game's own code. Measured in the PC test build; speed, feel and sound still have to be
confirmed on a console.

- **Motion**: every movement sample reaches the game once and in order (before, about 2 % of the Nunchuk hand's were lost or doubled).
  The pointer stays centred and is shown 12 ms ahead of the hand (`pointer_ahead` in `controls.cfg`, 0 = off).
- **Boxing with one Joy-Con**: the resting fist no longer repeats the punches of the other one, and leaning is as strong as with two.
- **Loading**: big disc reads and saves no longer stop the game (`dvd_async`, 0 = off).
- **Speed**: up to 5 % less work for the game thread. 60 FPS in every match is still not expected at stock clocks.
- **Music**: gaps while a sport loads are shorter (longest per load 10-70 ms before, 0-50 ms now, on a slowed PC; `audio_int_tick`, 0 = off).
- **Mii pictures** wait until they are drawn before their memory is reused.
- **Shaders**: compiled in advance for all pipelines seen on a console or in the tests, multiplayer and training included.
- **HOME menu**: Wii Menu ends the game in order, Reset returns to the title.

## Version 1.4, Resort only (in testing)

Measured in the PC test build; speed, feel and sound still have to be confirmed on a console.

- **Speed**: about 7 % less processor work per frame, up to 20 % less on the thread that prepares the graphics. The heaviest scenes
  (Swordplay with many opponents) are still not expected to hold 60 FPS at stock clocks.
- **Motion**: slow turns, fast swings and long sessions no longer pull the controller's direction away; the pointer stays centred
  better and is shown 12 ms ahead of the hand (`pointer_ahead` in `controls.cfg`, 0 = off).
- **Music** goes on while a sport loads (`audio_int_tick`, 0 = off).
- **Instructional Video** no longer ends the game (it returns to the title), and leaving the game shuts everything down in order.
- **After sleep** the game continues where it was instead of replaying the missed time.
- **Shaders**: 126 more pipelines, and none without its compiled code any more.

## Version 1.3.2, Resort only (in testing)

- Crashes during play fixed (Power Cruising and anything else with splashes, sparks or dust). 1.3 had switched on a shortcut that does not fit this game.
- The same shortcut made the game wait for the graphics at every effect. That is gone; how much faster Swordplay Showdown gets on a console is not measured yet.
- A damaged draw no longer ends the game; the reason is written to `last_error.txt`.

## Version 1.3.1, Resort only (in testing)

- 1.3 crashed on the console at its first save, usually while a sport loaded. Fixed; quitting also waits for unfinished saves.

## Version 1.3, Resort only (in testing)

"PC" means checked in the PC test build; speed and feel still have to be confirmed on a console.

- **Speed Slice**: 1.2 compared whole vertex arrays for every cut piece, which slowed matches to 14-36 FPS and still left pieces out.
  Each array is now uploaded once and compared only if the game wrote to it. PC.
- **Pauses**: scene changes run their slowest loops natively, saving happens in the background, and 182 more pipelines are included,
  most of them for Golf, which stood still for about 13 seconds the first time. PC.
- **Motion**: the heading no longer drifts to one side (Table Tennis), Frisbee throws are read better, the stick recentres.
- **Game threads** start with the Wii's floating point mode. PC.

## Version 1.2, Resort only (in testing)

Wii Sports stays at 1.1 for now. "PC" means compared side by side with 1.1 in the PC test build; the rest still has to be
confirmed on a console.

- **Mii pictures** no longer miss glasses, faces or whole heads. The game frees a picture's shapes right after drawing it;
  that memory is now given back only when the queued drawing has read it (`EGG::ExpHeap::destroy`). PC.
- **Speed Slice**: pieces and scenery no longer vanish after many cuts. Vertex arrays shared by many pieces go to the GPU
  once a frame, not once a piece. PC.
- **Pauses of 1 to 6 seconds** on the first visit to a sport: the shaders recorded on a console are included.
- **Memory**: command memory that deko3d 0.5.0 lost every frame (about 15 MiB a minute) is used again.

## Version 1.1 (in testing)

The source for 1.1 is in this repository. The web installer still builds 1.0 until its parts are rebuilt.

**Faster:**
- The GPU compresses colour and depth buffers (perf.cfg `dk_compress 3`), which saves memory bandwidth in every frame.
- The 2,000 functions that run most are placed side by side in the program (`work/pgo/*.order.ld`, made from profiles
  recorded on the console). This means fewer cache and memory-page misses. It changes layout only, not behaviour.
- Resort: vertex data is no longer hashed twice per frame when it fits in memory, and one GPU cache pass is skipped
  (`dk_pass_l2 0`).
- Handheld: the games use Nintendo's own 460.8 MHz handheld GPU profile, the one Nintendo gives other games, in place
  of 307.2 MHz. CPU and memory clocks are not touched. Turn it off with `gpu_handheld_460 0` in perf.cfg.
- perf.cfg `logging 0` (Resort) turns off perf.txt and kartpad-runtime.log.

**Fixed:**
- Swordplay's Speed Slice no longer closes after about a minute.
- Wii Sports motion: gyro drift is learnt only while the Joy-Con lies still. Slow aiming, such as with a bow or the
  pointer, is no longer cancelled out as drift.

## Known issues

- **Baseball can stay on the VS screen.** It accepts A only at certain moments: press A several times until it moves
  on. The cause is not found yet.
- **Not smooth at stock clocks.** Expect slowdowns in matches. See [clock speed](#important-clock-speed).
- **The first version raised the clocks by itself.** If you have it, build the games again and replace the files.
- **Mii avatars can look corrupted**, mostly the small Mii pictures at the top of the screen. This is flagged and will be
  fixed later, not in this version.
- Memory use in Resort grows slowly during a long session. Restart the game after a few hours.
- The first visit to a sport can stutter or pause while its shaders are prepared. The next start has them ready.
- Wii Sports: golf (drive, iron, putt) works in the PC test build, not yet confirmed on a console. Some banners were reported missing before 1.4.

## Install

Everything happens in the installer's page. There is nothing to install, and your files are not uploaded. You need:

- Chrome or Edge on a computer with at least 8 GB of memory.
- your own image of the American disc with both games on it (`SP2E01`), as `.iso`, `.wbfs` or `.nkit.iso`. Other discs have
  different builds and are refused.
- a Switch that runs homebrew, with 1.5 GB free on its SD card.

1. Open the [web installer](https://youlax.github.io/sports-collection-nx/install/) and pick your disc image.
2. Press *Build my games* and pick a folder, or the SD card itself. Keep the tab open until it is done.
3. Copy the finished `switch` folder to the root of the SD card, if you did not pick the card.
4. On the Switch, hold **R** while starting any game to open the homebrew menu, then open the launcher. The Album does not
   give the games enough memory.

The installer makes three programs: `wiisports-launcher.nro`, `wiisports.nro` and `wiisportsresort.nro`.

The games use the Miis saved on your Switch. The first time you start a game it also converts the console's own Mii face and
hair parts, which takes a few seconds.

## Launcher

| Button | Does |
|---|---|
| Left / Right, or touch | Choose a game |
| A | Play |
| Y | Music on or off |
| + | Exit |

The tune is an original one, made for this launcher. To use your own, put `music.mp3` in
`/switch/wiisports-launcher/`. Your own pictures: pick a cover in the installer.

## Controls

With two or more controllers connected, the game starts with a players menu. It looks like each game's
own menus, with the title, the sports and the Wii Remote taken from your disc files (nothing of the game
is in this repository), and the text in the console's own font. L and R change its tab:

- **Players.** Press a button on each controller to put it in the list, then left or right on it to choose
  what it is: a player, or the Nunchuk of a player who holds the opposite Joy-Con. X (down on a left
  Joy-Con) takes it off the list. Each card shows the controller in its own colours.
- **Controls.** The Wii buttons of the controller that pressed last, one set for a left Joy-Con and one for
  everything else. Pick a row and press A (a stick click on a left Joy-Con), then the button you want.
  The pointer speed is set here too. Kept in `buttons.cfg` and `controls.cfg` next to the game.
- **Updates.** The version installed and the newest one; press A to check. A new version is built again
  with the installer, from your disc.

Press + or - to play. SL and SR are not needed.

| You want | Do this |
|---|---|
| Open the players menu again | Hold + for 1.5 s (or press a stick and hold + or - for 1.5 s); your players stay as they were |
| Remote and Nunchuk for one player | In the menu: left or right on the opposite Joy-Con |
| Another player with one Joy-Con | In the menu: press a button on that Joy-Con |
| Other buttons | In the menu: Controls |
| Without the menu (one controller at start) | Press a button to join; the opposite Joy-Con becomes the Nunchuk, SL + SR makes it a player |
| Re-center the pointer | Click the stick |

The standard buttons:

| Wii Remote | Right Joy-Con | Left Joy-Con |
|---|---|---|
| A | A | Right |
| B | ZR | ZL |
| 1 / 2 | X / Y | Up / Left |
| + / - | + / B | SL / - |

## What changed since the first version

- 60 frames a second in most scenes with raised clocks, up from about 20. How it was done is in
  [the porting guide](docs/PORTING-A-WII-GAME.md#6-speed).
- Motion is no longer inverted, and one person can hold two Joy-Cons.
- Fixed: the blank screen in table tennis, the two-player screen, missing and repeating sound, and several crashes.
- Picture up to 720p, never below the Wii's, and shaders prepared before the game starts.
- A launcher, an installer that builds the games inside a web page, and builds that need no second disc.

## Make the next Wii port

[docs/PORTING-A-WII-GAME.md](docs/PORTING-A-WII-GAME.md) has the whole method, what went wrong, the tools in this
repository and a prompt to start another game.

| Folder | What is in it |
|---|---|
| `source/` | The port: build script, runtime changes, controllers, address maps |
| `launcher/` | The launcher and its PC preview |
| `docs/` | The website, the online installer and the guide |
| `web/` | How the online installer's parts are made, and the same build on a PC |

## Credits

| Who | What |
|---|---|
| **[Alex](https://github.com/Alexgg1014)** | Original author of both ports |
| **youla** | Author of this version: launcher, installer, controls, fixes and the 1.1 optimisations |
| [patchzyy](https://github.com/patchzyy/Wiicompiled) | WiiCompiled, the recompiler |
| [redluigi323](https://github.com/redluigi323/ResortCompiled) | ResortCompiled |
| [KawaiiBunga](https://github.com/KawaiiBunga/KartPadNX) | KartPadNX, the Switch toolkit |
| [Luke Street](https://github.com/encounter/aurora) | Aurora and nod |
| [ChanseyIsTheBest](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) | The porting and optimising guides this work followed |
| [Guto Recomp](https://github.com/gerisson1996/gow-collection-nx) | The idea of a collection launcher |
| [ChanseyIsTheBest](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_installer) | The web installers this one is modelled on |
| Dolphin, devkitPro, deko3d, Nunito | Replacement fonts, toolchain, graphics API, typeface |

Parts of this version were written with Claude.

Licence: GPLv3, as the projects it comes from. See [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md).

This is an unofficial fan project, not connected to or approved by Nintendo. Game and console names belong to their owners
and are used only to say what the software works with.
