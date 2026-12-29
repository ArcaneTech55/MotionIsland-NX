# Wii Sports Resort

This folder holds what only *Wii Sports Resort* needs: its controllers, its faster native routines, its menus and its address map. Everything both games share is in
[`source/motion`](../motion) and [`source/tooling`](../tooling).

You need your own American disc with both games on it (`SP2E01`). [Build it yourself, and change it](../../docs/BUILDING.md) has the steps.

| Folder | What's in it |
|---|---|
| `platform/switch/` | Joy-Cons, players menu, update check, loading and native routines |
| `projects/wsr/` | Address map and function names |
| `scripts/` | Preparing the game for the translator, and helper scripts |
| `deko/` | Shaders recorded on a Switch, so they're ready from the first start |

**No game code or data belongs in here.** `work/`, `out/` and `out-switch/` stay on your PC, and so do the DOL and the finished NRO.

Built with [WiiCompiled](https://github.com/patchzyy/Wiicompiled) and [ResortCompiled](https://github.com/redluigi323/ResortCompiled) (GPLv3),
[KartPadNX](https://github.com/KawaiiBunga/KartPadNX) (with KawaiiBunga's permission) and [Aurora](https://github.com/encounter/aurora) (MIT).
