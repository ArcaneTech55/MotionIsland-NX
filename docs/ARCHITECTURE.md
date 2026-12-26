# Architecture

## From disc to NRO

`source/build_nx.py` runs four steps per game:

1. **stage**: takes the KartPadNX toolkit, moves the runtime's addresses to this game's (`scripts/rekey.py` and the address maps), applies
   the changes in `scripts/post_rekey.py`, `scripts/stage_switch.py` and `source/tooling/edits_*.py`, and builds the translator.
2. **translate**: WiiCompiled turns `main.dol` into C++ files ("shards"), one function per guest function.
3. **configure**: CMake for AArch64, with the shaders in `deko/` and the function order in `work/pgo/*.order.ld`.
4. **compile**: clang and lld make the NRO.

Other projects' sources are fetched at fixed commits and are not copied into this repository. This project's changes are patches and scripts
that stop when the text they expect is not there.

## At run time

| Thread | Work |
|---|---|
| Game | The translated code and its native replacements |
| `gx_hle`, `gx_worker` | Read the game's graphics commands, build pipelines and deko3d command lists |
| Sound | Mixes the game's sound; a slow frame does not delay it (`wsports_snd_host`) |
| Disc and saves | File access without stopping the game (`dvd_async`) |
| Sensors | Reads all six-axis sensors every 4 ms into ring buffers |

The Switch leaves three cores to an application, so the threads are placed by hand.

**Graphics.** The Wii's GX commands are interpreted natively. Colour stages become shaders, which are compiled in advance; draws, textures
and palettes are recorded in order with the changes the game makes to them in memory.

**Native routines.** Functions that take the most time are rewritten in C++/NEON and linked over the translated ones
(`-Wl,--wrap`). Each was compared with the translated version on random input (10,000 to 60,000 calls) and had to give identical results.

**Leaving.** The sound is muted first. `kartpad_sensors_stop` ends the sensor thread before the system services close. The homebrew loader's process
lives on after a game, so what is not given back, such as the sound output, stays open until the console restarts.

## Performance work so far

Measured in the PC test build with the same thread layout, in million cycles per frame of the game thread:

| | 1.4 | 1.5 to 1.8 |
|---|---:|---:|
| Resort, Swordplay Showdown | 9.27 | 7.43 (−20 %) |

Budget at the Switch's stock 1020 MHz: 17.0 M cycles per frame. The ARM cores need more cycles than a PC for the same work: older console
logs show 18 to 28 M in heavy scenes. The first `speed.txt` (`speed_report18.h`) from a console, 1.9 at 1785 MHz, gives about
14.6 M in Archery, 13.4 M in the menus and 9.2 M in Cycling, on average; the busiest single seconds need 24 to 27 M.
