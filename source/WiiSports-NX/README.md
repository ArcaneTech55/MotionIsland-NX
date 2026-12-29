# Wii Sports

This folder holds what only *Wii Sports* needs: its controllers, its faster native routines, its menus and its address map. Everything both games share is in
[`source/motion`](../motion) and [`source/tooling`](../tooling).

You need your own American disc with both games on it (`SP2E01`). [Build it yourself, and change it](../../docs/BUILDING.md) has the steps, and the
[main page](../../README.md#controls) shows the controls.

| Folder | What's in it |
|---|---|
| `platform/switch/` | Joy-Cons, players menu, update check, loading and native routines |
| `projects/wsports/` | Address map and function names |
| `scripts/` | Preparing the game for the translator, and helper scripts |
| `deko/` | Shaders recorded on a Switch, so they're ready from the first start |

**No game code or data belongs in here.** `work/` and `out/` stay on your PC, and so do the DOL and the finished NRO.

## Credits

WiiCompiled by patchzyy (GPLv3), ResortCompiled by redluigi323 (GPLv3, `scripts/analyze.py`, `xmatch.py`, `rekey.py` and the runtime patches), KartPadNX by KawaiiBunga (GPLv3), used with
their permission; Aurora and nod by Luke Street; Dolphin's replacement fonts; the Joy-Con axis conversion follows nezumiiruka (GPLv2+).

License: GPLv3, as the projects it derives from. See [LICENSE](LICENSE).
