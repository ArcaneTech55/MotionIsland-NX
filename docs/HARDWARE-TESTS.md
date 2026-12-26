# What still has to be tested on a Switch

A PC cannot answer these. Copy `wuhumotion-lab.nro` (in the release) to `/switch`, start it from the homebrew menu.
Results and recordings go to `/switch/wuhumotion-lab`. They hold sensor values only.

## With WuhuMotion Lab

- [ ] **Accelerometers.** Each Joy-Con lying still in several poses: the first number should be 1.000 ± 0.05 g. If not, recalibrate it in System
      Settings, Controllers and Sensors, and look again.
- [ ] **Drift modes.** Put the Joy-Con on a table and press Minus. After a minute it shows the drift left with the system's loose, standard and
      tight correction. The games use standard; if another one is much better, set `gyro_zero_drift` (0 loose, 2 tight).
- [ ] **The system's fusion.** Click the stick, swing for a minute, put the Joy-Con back exactly as it was: compare *ours* and *the system's*.
- [ ] **Sensor age.** *Newest … ms old* should stay between 0 and 15. *Missed* should hardly grow.
- [ ] **At rest.** *At rest* must say yes on a table and no in the hand, also a very steady one. The number of measurements must not grow in the hand.

## In the games

- [ ] **New in 1.9, drift remembered**: lay both Joy-Cons on a table for five seconds in the game, play, leave, start again. Is there a
      `joycons.cfg` beside the game with a line for each? Does the direction hold better from the start than in 1.8?
- [ ] **New in 1.9, flicker**: which sport and which surface still flickers, and is it always there or only the first time?
- [ ] **New in 1.9, pointer**: small moves between two buttons, compared with 1.8
- [ ] **Joy-Cons and players**, the main change of 1.8. Two pairs: is each right one the remote and its left one the Nunchuk, and do the
      lights match the players on the screen? Let one pair fall asleep and wake it. Put the console to sleep and wake it. Take a pair apart with
      SL and SR held for a second, and join it again
- [ ] Table Tennis and Swordplay: does the paddle turn exactly with the wrist, palm up, palm down, both ways, and stay so after hard swings?
- [ ] Docked, the console beside the TV: one player in the middle, one far left, one far right, each recentred once. Is it the same for all?
- [ ] One player clicks the stick: nothing may move for the others
- [ ] The Down button in Table Tennis and Swordplay, and "hold at the TV, press A and B" before a match
- [ ] Bowling: does the ball go where the arm swings, throw after throw?
- [ ] Pointer: does it stand still on a button, and stop where the hand stops? Does it trail? Try `pointer_ahead` 16 and 25
- [ ] Every one of the 17 sports: orientation, swing strength, recentring. First Table Tennis, Swordplay, Archery, Bowling, Golf, Boxing
- [ ] Each Joy-Con alone, both together, four players
- [ ] Ten minutes of Table Tennis and Swordplay without recentring: how far does the direction drift?
- [ ] Slow aiming in Archery: does the aim stay where it is put?
- [ ] The same after laying the Joy-Cons on a table for two seconds first
- [ ] Frame rate at **stock clocks**, handheld and docked, Showdown above all: play, leave the game, send `speed.txt`
- [ ] Leaving, by the menu and by HOME: does the music stop at once? Is there still sound after starting the games fifteen times in a row?
- [ ] Sound and textures in Showdown; loads; sleep and wake
