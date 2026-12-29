# Help me test this

A PC can't tell me how it feels, only a real Switch can. Got ten minutes? Pick anything from this list and tell me how it went.

**Please send:** `motion.txt` for anything about motion, `speed.txt` for speed, `last_error.txt` if it crashed. They're in the game's folder after you quit.

## Most useful right now (2.4)

- [ ] **Does "forward" stay put?** Lay both Joy-Cons on a table for three seconds, then play ten minutes of Table Tennis. How often did you have to
      click the stick? Now try the same with `gyro_zero_drift 1`
- [ ] **Hold still.** Do the sword, paddle and pointer stay still too? Do they move straight away when you do?
- [ ] **Come back tomorrow.** Start the game without laying anything down. Still good?
- [ ] **Stock clocks.** Play Swordplay Showdown, quit, send `speed.txt`

## Motion

- [ ] **Every sport:** direction, swing strength, recentring. Table Tennis, Swordplay, Archery, Bowling, Golf and Boxing first
- [ ] **Paddle and sword:** do they turn exactly like your wrist, palm up and palm down, and still do after hard swings?
- [ ] **Level:** after a few minutes, is the paddle flat when your Joy-Con is flat? And after opening the players menu?
- [ ] **Thumb on the stick:** swing hard. Does your aim stay? Does Down still set the sword straight when your hand is calm?
- [ ] **Boxing:** do left and right punches count the same? Do both dodges work?
- [ ] **Archery:** does a slow aim stay where you put it?
- [ ] **Bowling:** does the ball go where your arm goes, every throw?
- [ ] **Pointer:** does it stay on a button and stop when you stop? Try `pointer_ahead` 16 and 25

## Playing together

- [ ] **Two pairs:** is the right Joy-Con the remote and the left one the Nunchuk? Do the lights match the players?
- [ ] **Sleep:** let a Joy-Con fall asleep, or the whole Switch, and wake it up. Same player as before?
- [ ] **Split and join:** hold SL and SR for a second, then do it again
- [ ] **Standing far left and far right:** everyone clicks once. Is it the same for all of you?
- [ ] **One player clicks the stick:** nobody else should notice

## Picture, sound and crashes

- [ ] **Speed Slice:** do the parked cars keep their colour and their windows?
- [ ] **Island Flyover:** fly through the volcano tunnel. Is the top left corner as bright as the rest?
- [ ] **Flicker:** if something flickers, which sport and what? Every time, or only the first time?
- [ ] **Bad signal:** play an hour, stand far away, put a hand over the Joy-Con. Does it ever freeze?
- [ ] **Quitting:** does the music stop straight away? Is there still sound after starting the games fifteen times?

## With MotionIsland Lab

Copy `motionisland-lab.nro` to `/switch` and start it from the homebrew menu. It only records sensor values, into `/switch/motionisland-lab`.

- [ ] **Is your Joy-Con okay?** Lay it down in a few different ways. The first number should be 1.000 ± 0.05 g. If not, recalibrate it in System Settings
- [ ] **Which drift mode is best?** Put it on a table and press Minus. After a minute you see what's left with loose, standard and tight
- [ ] **Ours or the Switch's?** Click the stick, swing for a minute, put it back exactly as it was, and compare *ours* with *the system's*
- [ ] **How old is a sample?** *Newest* should stay between 0 and 15 ms, and *Missed* should hardly go up
- [ ] **Table or hand?** *At rest* has to say yes on a table and no in your hand, even if you're really steady
