# How it all fits together

## From your disc to the Switch

`source/build_nx.py` does four things for each game:

1. **Stage:** gets the KartPadNX toolkit, points it at this game's addresses, and adds this project's changes from `source/tooling/edits_*.py`
2. **Translate:** WiiCompiled turns the game's code (`main.dol`) into C++, one function at a time
3. **Configure:** CMake sets everything up for the Switch, with the shaders already compiled
4. **Compile:** clang and lld make the finished NRO

Other projects' code isn't copied in here. It's downloaded at one fixed version, and if something in it isn't what we expect, the build stops instead of guessing.

## While you play

The Switch only gives a game three cores, so who runs where is decided by hand:

| Thread | What it does |
|---|---|
| **Game** | The translated game code, plus the parts rewritten to be faster |
| **Graphics** (`gx_hle`, `gx_worker`) | Reads what the game wants drawn and turns it into Switch graphics commands |
| **Sound** | On its own, so a slow frame doesn't hold up the music |
| **Disc and saves** | In the background, so the game doesn't stop for them |
| **Sensors** | Reads every Joy-Con every 4 ms |

**Graphics.** The Wii's drawing commands (GX) are translated to deko3d. Shaders are compiled in advance, so the game doesn't stop to make them.

**Faster parts.** The slowest functions were rewritten in C++ and NEON. Each one ran against the original with 10,000 to 60,000 random inputs and had to
give the exact same answer.

**Quitting.** Sound goes off first, then the sensors, then the rest. That order matters: anything that isn't handed back stays open until you restart the Switch.

## Speed

How much work the game thread has per frame, in million cycles (measured on a PC):

| | 1.4 | 1.5 to 1.8 |
|---|---:|---:|
| Resort, Swordplay Showdown | 9.27 | 7.43 (−20 %) |

At stock clocks (1020 MHz) there's room for 17.0 M cycles per frame. Version 2.4 runs well there when you play it, but nobody has measured it yet. The older numbers: The ARM cores need more cycles than a PC for the same work: older console
logs show 18 to 28 M in heavy scenes. The first `speed.txt` (`speed_report18.h`) from a console, 1.9 at 1785 MHz, gives about
14.6 M in Archery, 13.4 M in the menus and 9.2 M in Cycling, on average; the busiest single seconds need 24 to 27 M.
