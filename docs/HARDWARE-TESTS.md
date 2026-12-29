# What still has to be tested on a Switch

A PC cannot answer these. Copy `wuhumotion-lab.nro` (in the release) to `/switch`, start it from the homebrew menu.
Results and recordings go to `/switch/wuhumotion-lab`. They hold sensor values only.

## With WuhuMotion Lab

- [ ] **Accelerometers.** Each Joy-Con lying still in several poses: the first number should be 1.000 ± 0.05 g. If not, recalibrate it in System
      Settings, Controllers and Sensors, and look again.
- [ ] **Drift modes.** Put the Joy-Con on a table and press Minus. After a minute it shows the drift left with the system's loose, standard and
      tight correction. The games use loose since 2.4; if another one is much better, set `gyro_zero_drift` (1 standard, 2 tight).
- [ ] **The system's fusion.** Click the stick, swing for a minute, put the Joy-Con back exactly as it was: compare *ours* and *the system's*.
- [ ] **Sensor age.** *Newest … ms old* should stay between 0 and 15. *Missed* should hardly grow.
- [ ] **At rest.** *At rest* must say yes on a table and no in the hand, also a very steady one. The number of measurements must not grow in the hand.

## In the games

- [ ] **New in 2.4, forward**: start a game, lay both Joy-Cons on a table for three seconds, then play Table Tennis for ten minutes. How often is a
      stick click needed, compared with 2.2? The same with `gyro_zero_drift 1`. Please send `motion.txt` of both
- [ ] **New in 2.4, stillness**: do sword, paddle and pointer stand still in a still hand? Do they follow a slow aim and a fast cut at once?
- [ ] **New in 2.4, the next evening**: start the game again without laying anything down. Is it as good as before?
- [ ] **New in 2.2, level**: after a few minutes of play, does the paddle lie flat when the Joy-Con does? Open and close the players menu: is it still right?
- [ ] **New in 2.2, recentring**: how often is a stick click needed in ten minutes of Table Tennis, compared with 2.1?
- [ ] **New in 2.2, Wii Sports boxing**: do left and right punches count alike, and does the boxer stand upright with calm fists? Do both dodges work?
- [ ] **New in 2.2**: send `motion.txt`. It shows what was learnt about each Joy-Con
- [ ] **New in 2.1, Speed Slice**: do the cars behind the fountain keep their colour and their windows for a whole match?
- [ ] **New in 2.1, Island Flyover**: fly through the tunnel in the volcano. Is the upper left quarter of the picture as bright as the rest?
- [ ] **New in 2.1, Swordplay and Table Tennis**: does the direction hold through hard swings with the thumb on the stick? Does Down with a calm hand
      still set the sword straight?
- [ ] **New in 2.0, freezes**: play for an hour, also some metres away or with a hand over the Joy-Con, so that packets are lost. Does the game
      still freeze or stop? If it does, please send `last_error.txt` and the crash report. `motion.txt`, written when you leave, says how many
      reports were lost
- [ ] **New in 2.0, Joy-Con asleep**: let one fall asleep in the middle of a sport, wait ten seconds, wake it. Does the game run on?
- [ ] **New in 1.9, flicker**: which sport and which surface still flickers, and is it always there or only the first time?
- [ ] **New in 2.0, pointer**: small moves between two buttons, compared with 1.9. Is it calm enough for a shaky hand?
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
