# What still has to be tested on a Switch

A PC cannot answer these. Copy `wuhumotion-lab.nro` (in the release) to `/switch`, start it from the homebrew menu.
Results and recordings go to `/switch/wuhumotion-lab`. They hold sensor values only.

## With WuhuMotion Lab

- [ ] **Accelerometers.** Each Joy-Con lying still in several poses: the first number should be 1.000 ± 0.05 g. If not, recalibrate it in System
      Settings, Controllers and Sensors, and look again.
- [ ] **Drift modes.** Put the Joy-Con on a table and press Minus. After a minute it shows the drift left with the system's loose, standard and
      tight correction. If loose is much worse than standard, set `gyro_zero_drift 1`.
- [ ] **The system's fusion.** Click the stick, swing for a minute, put the Joy-Con back exactly as it was: compare *ours* and *the system's*.
- [ ] **Sensor age.** *Newest … ms old* should stay between 0 and 15. *Missed* should hardly grow.
- [ ] **Sensor bar.** Right Joy-Con, press A, then B for the bar's place, bottom edge to the TV. Are there dots? Two? At 1, 2 and 3 metres?
      Stick up/down and left/right change the brightness needed and the gain. Record it with Y.

## In the games

- [ ] Every one of the 17 sports: orientation, swing strength, recentring. First Table Tennis, Swordplay, Archery, Bowling, Golf, Boxing
- [ ] Each Joy-Con alone, both together, four players
- [ ] Ten minutes of Table Tennis and Swordplay without recentring: how far does the direction drift?
- [ ] Slow aiming in Archery: does the aim stay where it is put?
- [ ] Sensor bar mode, above and below the TV; walking out of view and back
- [ ] Frame rate at **stock clocks**, handheld and docked, Showdown above all: `logging 1` in `perf.cfg`, then `perf.txt`
- [ ] Sound and textures in Showdown; loads; sleep and wake; reconnecting; leaving the game, also with the camera on
