# Changelog

Versions 1.2 and later are this fork's. 1.1 and 1.0 are upstream's ([Sports Collection NX](https://github.com/youlaX/sports-collection-nx)).
"PC" and "simulated" mean measured in the PC test build or in simulation. Unless a line says otherwise, nothing after 1.1 has been
confirmed by measurements on a console.

## Version 2.4, both games

About forward turning away during play. There was no 2.3; what was made for it is in here. Numbers come from replaying one player's recordings.
**The first point cannot be replayed**, because the recordings were made with the console's own correction. Only the console can show what it brings.

- **The gyro's rest rate is measured for the first time.** The console's standard drift correction puts an exact 0 in the place of the rate of a Joy-Con
  that lies still. In the recordings that was so in every still moment, 1757 of them, and in none was a real rate left. The games
  took the 0 for a perfect measurement, "no drift", and trusted it, while in movement the sensor's own rate was back.
  Whenever the same stance came back within seconds during play, forward had crept by 0.3 to 0.7 degrees a second in the middle, in three sessions to the
  same side; between the rallies far less. The games now use the console's loose correction (`gyro_zero_drift` 0), and a forced 0 is no measurement any more.
  What the loose mode does is not documented by Nintendo. If forward turns away faster than in 2.2, `gyro_zero_drift 1` brings the old mode back
- **Every Joy-Con's own calibration is kept in `calibration.cfg`**: the gyro's rest rate, the accelerometer's zero and the gyro's gain. The file holds a hash of
  the Joy-Con's address and these numbers. What is kept is only a start: a second learner that knows nothing of it runs beside it and replaces it
  if the sensor reads otherwise. **Once, lay both Joy-Cons on a table for three seconds while a game runs**
- **Drift about the level axes is also learnt in play**, from gravity between calm moments. In the session with the largest error the tilt after big movements went from 5.0
  to 3.0 degrees, in the two others it stayed the same
- **Sword and paddle stand still in a still hand.** In calm moments they move 20 to 40 % less from frame to frame. From 100 degrees a second on they are at most
  0.01 degrees behind the hand, in slow aims 0.16. There is no dead zone. The swings the game judges are not touched by this
- Wii Sports: a left Joy-Con that changes between Nunchuk and Wii Remote keeps the right level (the known fault of 2.2)
- `motion.txt` shows how often a player recentred and how far off forward was, and each Joy-Con's rest rate
- Tried and not used, because it did not hold in every session: learning the drift about the vertical from the player's stance

## Version 2.2, both games

From about 100 minutes of one player's recordings on a console (Table Tennis, boxing, menus). The numbers below come from replaying those recordings;
how it plays has to be confirmed on the console.

- **"Down" was wrong by 9 to 21 degrees, and with it paddles, swords and the pointer.** Both Joy-Cons' accelerometers were off by 0.16 to 0.3 g,
  constant within a session, most likely from a calibration of the console on a surface that was not level. 2.0 and 2.1 handed that to the games. Now it is learnt
  from the player's own movements: held calmly a sensor must read 1 g, and between two calm moments gravity must turn as the gyro does
- **The gyro's gain is corrected per axis.** The right Joy-Con read 5 to 8 % too little in pitch and 6 % too much in roll, in all three
  sessions long enough to tell. After
  big swings the tilt was off by 5.2 degrees (one in ten by 12.6), now by 3.1 (7.3). It is used only once it is known to 2 %
- **What was learnt survives the players menu, a Nunchuk that comes or goes, and sleep.** Each of these threw it away, and it takes one to five minutes to
  learn. In the first ten seconds after that the tilt was off by 14.5 degrees, now by 3. It is still not stored between two starts
- **A Joy-Con that is attached in the middle of a swing** took "down" from that one report and could be upside down for up to a minute. The first calm
  moment now sets it right
- **Recentring waits for the hand.** Of 315 recorded stick clicks 40 came in a swing or within 0.2 s of one, and made forward wherever the
  hand was; the next click was then needed soon. A click now counts when the hand has arrived, at once if it is calm, within a quarter of a second otherwise
- **Wii Sports boxing: both fists by the same measure.** The game takes a punch's strength from the whole acceleration. The left fist ended at a Nunchuk's
  2.1 g and came out weaker; it now has the remote's 3.4 g. In the recording its punches get 5 to 15 % stronger; how many
  count stays the same (53 of 75 forward strokes of the left hand). Leaning gets the corrected "down"
- The console reports at most 7.00 g and 1800 degrees a second. The filter waited for 7.6 g, which never comes. It now trusts a sensor at its end less
- The pointer needs 20 and 14 degrees to the edges of the screen instead of 35 and 25
- `mpls_log` is off by default. The version is shown by the program itself, on the Updates tab and in the Homebrew Menu
- Known fault, Wii Sports only: a left Joy-Con that changes between Nunchuk and Wii Remote (a pair is split or joined) starts with its
  level turned the wrong way round, until it is learnt anew
- Not solved: with a gyro alone the heading still wanders. Between two recentrings it was off by 13 to 19 degrees in the middle, before and after these changes

## Version 2.1, both games

From one player's 16 minutes of Resort on a console: a recording of the sensors and the renderer, and screenshots of the faults. All three faults
below were reproduced on a PC and are gone there; the console still has to confirm it.

- **Swordplay, Speed Slice: the parked cars changed colour and lost their windows** from one moment to the next. The game picks a texture matrix by
  writing the register itself, right after telling Nintendo's library another one. The library only makes a note and writes it with the next draw it
  starts; the port wrote it at once and so undid the game's choice, and the cars were painted with whatever matrix the draw before had left.
  Before, none of 436 recorded choices was the right one; now all are. The port keeps the library's order everywhere, in both games
- **Island Flyover: a dark blue upper left quarter** in tunnels and other dark places. For its distance blur the game writes into the alpha channel by
  switching the picture's format from RGBA6 to RGB8 for one draw, where the same bits are the end of blue. The port took them for blue. They now go to
  alpha, which the blur then reads, as on the Wii
- **Swordplay and Table Tennis: the direction jumped in the middle of a cut.** Down on the stick sets the sword straight, and the thumb lies on the
  stick. In the recording Down came twice at over 1000 degrees a second; one of them turned forward by 98 degrees until the next Down six seconds
  later. Down no longer counts while the hand turns faster than 300 degrees a second or did 0.2 seconds ago. The player's own recentrings all came
  under 180
- In that recording the gyro itself did not drift: no jump of the direction without a button, 0 pictures with draws left out, no crash. No radio
  packet was lost either (the reports missing in `motion.txt` are the seconds in which the whole game was paused), so the cure of 2.0 for hangs
  is still not confirmed on a console
- The shaders and pipelines the corrected draws need are shipped, so nothing has to be compiled on the console the first time
- `perf.cfg` `logging 1` also records the sensors' reports, draws that were left out and pictures that differ from both neighbours

## Version 2.0, both games

The stall is reproduced and its cure is tested, on a PC; that it was behind the hangs on the console still has to be confirmed there.

- **Freezes, slow controls and hangs from a lost radio packet.** The Joy-Cons' motion reports were read with libnx's
  `hidGetSixAxisSensorStates`, which starts over until the numbers of all 16 reports follow one another. One lost report leaves a gap for 80 ms,
  or for ever if the Joy-Con goes silent after it. The sensor thread span there with the lock the game's thread needs. In all three crash reports
  of 1.9 it was inside that function. The games now read the list themselves (`sensor_reader.h`), once, and bridge a gap. In a test with the
  same threads and lock and 10 % loss, the old read gave 161 of 240 frames and stalls of 280 ms; the new one 240 and none.
  `motion.txt`, written when the game is left, says how many reports were lost
- **Crash handler.** Four threads ran without thread-local storage, the watchdog among them. A fault there crashed the crash handler too, and
  the report hid the first cause. They have it now, and `last_error.txt` names the place of a crash and the right version
- **Speed**: memory under a texture that is copied to in every frame was hashed anew in every frame. That is left out where it cannot matter; it
  was 4 % of the game thread's work in Resort's menus (PC). The first `speed.txt` from a console, 1.9 at 1785 MHz: 60 FPS with 0.4 to 1 % late
  pictures. Its busiest thread needs about 14.6 M cycles a frame in Archery; stock clocks give 17.0, so 60 FPS there is likely on average and
  not in the heaviest moments
- **Motion simplified.** The gyro is taken at its word: its rest rate is measured when the Joy-Con lies still and nowhere else. The correction by
  gravity in the hand and the drift remembered from another day (`joycons.cfg`) are gone; the file may be deleted. The acceleration goes to the
  game as measured; only a faulty sensor's offset is still taken off. Recentring works as before
- **Pointer**: one filter that opens with the speed of the hand, in place of two Kalman filters and a third behind them. Half-way through a small
  move it is 9 ms late instead of 13 with a normal hand, 12 instead of 21 with a shaky one. The price: held still it moves more, 0.93 pixels a
  frame instead of 0.60, and 2.9 instead of 1.5 with a shaky hand

## Version 1.9, both games

Measured in simulations and in the PC test build; feel, drift and flicker still have to be confirmed on a console.

- **Pointer quicker in small moves**, and calmer at the same time. The movement and the tremble of the hand are now followed as two things of
  their own (`pointing::Hand`), so the filter no longer has to wait to tell them apart. Half-way through a small move it is 13 ms late instead of
  20 with a normal hand, 21 instead of 29 with a shaky one; held still it moves 12 to 18 % less
- **Drift is remembered.** What was measured on a Joy-Con that lay still is written to `joycons.cfg` and used the next time that Joy-Con is
  picked up. Three simulated minutes in the hand end 1.7 degrees off instead of 9.2. The file holds a hash of the Joy-Con's address and three
  numbers; it may be deleted
- **Drift in the hand**: what gravity proves is corrected a little again, on the two axes where it can. A slow aim looks different to gravity, and
  is as safe as in 1.8 (tested). With a faulty accelerometer nothing is learnt that way
- **Missing surfaces**: both games ran with a setting that leaves a surface out of the picture until its pipeline is ready, so it flickered in.
  The frame now waits for it, 30 ms at most and once for each. A shader the console has never seen still takes longer, and is left out as before
- Benchmark: the simulated gyro lost slow turns to a rounding error, so some pointer figures given for 1.7 and 1.8 were wrong. Corrected below
  and in the README

## Version 1.8, both games

Measured in simulations and in the PC test build; feel and speed still have to be confirmed on a console.

- **Joy-Cons find their player by themselves.** A right and a left one are one player, Wii Remote and Nunchuk, without a menu and without
  pressing a button. A player keeps number, centre and drift through sleep and reconnecting, also when the system hands the Joy-Cons back in
  another order. SL and SR held for a second split or join a pair. The players menu no longer opens at the start (`players_menu 1`); hold +
  for 1.5 s as before
- **Only the remote recentres.** With a pair, a click of the Nunchuk's stick no longer moves the centre
- **Pointer** rewritten: it separates the movement that is meant from the tremble of the hand by its direction. Standing still it moves
  about a quarter as much (corrected in 1.9), and it overshoots less. It is led by 8 ms instead of 25. The price: some 28 ms more delay in
  small moves (14 was given here first, wrongly)
- **Direction between two samples** follows how the hand speeds up, brakes and curves, not a straight line (`Tracker::Ahead`)
- **Sound stops when the game does.** Leaving waits for the game and writes the saves; the music went on meanwhile. The sound output was
  never closed either, so each game started from the homebrew menu left one open behind
- **Shaders**: 89 pipelines of Resort and 8 of Wii Sports that a console had met in play are compiled in advance now, so they no longer stutter
  the first time
- **Smaller code**: the test for a number format that these games never use is gone from every paired load and store. Resort's
  code is 9 % smaller on the console, Wii Sports' 4 %. No gain in speed on a PC; on a console unknown
- **`speed.txt`**: after each session, how fast every sport ran, how long it stalled and which thread was full. Written once, at the end.
  `speed_report 0` in `perf.cfg` turns it off
- Wii Sports: + and - pressed together no longer change the thread layout, a leftover of testing

## Version 1.7, both games

Measured in simulations and in the PC test build; feel still has to be confirmed on a console.

- **Table Tennis and Swordplay**: paddle and sword take the Joy-Con's real angle. Since 1.0 the game had worked out an angle of its own for
  them, corrected by a sensor bar that was only pretended: it turned them back towards level, limited the wrist and got worse after
  swings. Measured in the running game: 14 degrees off on average and up to 68 before, 0 now
- **Recentring**: a sport can only change what is forward when A or B was pressed just before. Bowling used to do it by itself. The Down
  button and "hold at the TV, press A and B" recentre the hand completely
- **Drift** is measured only while a Joy-Con lies still by our own test and the system's. Nothing is learnt in the hand any more, and
  gravity no longer changes heading or drift. The cost: more heading drift for a Joy-Con that is never put down (simulated 9.2 degrees
  after three minutes instead of 6.7)
- The system's own drift correction is back to its standard mode (`gyro_zero_drift`), as it was up to 1.5
- **Pointer** is shown 25 ms ahead (16 in 1.6; `pointer_ahead`)
- **Several players**: tested that players do not influence each other, wherever they stand
- **Removed**: the sensor bar mode of 1.6. On a real Switch it lagged. The settings `sensor_bar`, `bar_*` and `ir_*` are ignored
- WuhuMotion Lab shows whether a Joy-Con counts as lying still; its camera page is gone

## Version 1.6, both games: WuhuMotion NX

**Motion**
- New orientation filter: an error-state Kalman filter for attitude, gyro drift, accelerometer offset and hand velocity. Simulated,
  typical Joy-Con: tilt error 95 % 3.1 -> 2.1 degrees, worst 20.6 -> 3.7
- The accelerometer's own error is found and taken out, for the filter and for the acceleration the games read. Golf's swing speed with a
  0.1 g error: 6.2 % off -> 1.2 %
- Drift is told from slow deliberate turns by the pose: a turn of 1 degree/s to the side loses 0.9 degrees instead of 3.3
- The system's own drift correction, which ran before ours, is set to its loose mode (`gyro_zero_drift`)
- Sensors are read every 4 ms (20 before), so each sample's arrival time is known
- Direction and pointer are brought forward to the moment of the read. Simulated: a sword cut's direction 5.2 -> 1.2 degrees off
- The pointer is a true projection on the screen's plane, with a filter that calms tremor and adds at most 0.12 degrees of lag
- The Nunchuk hand's Joy-Con has a filter of its own (Boxing, Canoeing, bows)
- Worse than 1.5: tilt with a perfect sensor (median 0.13 -> 0.26 degrees), long steady sweeps (1.75 -> 2.36), slow upward turns (up to 0.9
  degrees lost), and a shaky hand that keeps one pose for more than five minutes

**Infrared, experimental**
- Optional sensor bar support with the right Joy-Con's camera: bar above or below the TV, self-calibrating lens, centre by stick click,
  falls back to the gyro. Off by default. Simulated only

**Tools**
- WuhuMotion Lab, a test program for the Switch: sensor health, drift of the system's three modes, its fusion beside ours, the camera's
  picture, recording to CSV
- `tools/motion-bench`: the simulations, with Madgwick, Mahony, Fusion and GamepadMotionHelpers for comparison
- `Build-WuhuMotion.cmd`: drop a disc image on it to build both games and the launcher
- The update check looks at this project's version

**Speed, picture, sound, stability**
- As in 1.5, whose work is kept unchanged. The new filter costs more than the old one: 13 microseconds a frame with four players on a PC
  (6 in 1.5), which is well under 1 % of a frame on the console by estimate

## Version 1.5, both games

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

## Version 1.4, Wii Sports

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

## Version 1.4, Resort only

Measured in the PC test build; speed, feel and sound still have to be confirmed on a console.

- **Speed**: about 7 % less processor work per frame, up to 20 % less on the thread that prepares the graphics. The heaviest scenes
  (Swordplay with many opponents) are still not expected to hold 60 FPS at stock clocks.
- **Motion**: slow turns, fast swings and long sessions no longer pull the controller's direction away; the pointer stays centred
  better and is shown 12 ms ahead of the hand (`pointer_ahead` in `controls.cfg`, 0 = off).
- **Music** goes on while a sport loads (`audio_int_tick`, 0 = off).
- **Instructional Video** no longer ends the game (it returns to the title), and leaving the game shuts everything down in order.
- **After sleep** the game continues where it was instead of replaying the missed time.
- **Shaders**: 126 more pipelines, and none without its compiled code any more.

## Version 1.3.2, Resort only

- Crashes during play fixed (Power Cruising and anything else with splashes, sparks or dust). 1.3 had switched on a shortcut that does not fit this game.
- The same shortcut made the game wait for the graphics at every effect. That is gone; how much faster Swordplay Showdown gets on a console is not measured yet.
- A damaged draw no longer ends the game; the reason is written to `last_error.txt`.

## Version 1.3.1, Resort only

- 1.3 crashed on the console at its first save, usually while a sport loaded. Fixed; quitting also waits for unfinished saves.

## Version 1.3, Resort only

"PC" means checked in the PC test build; speed and feel still have to be confirmed on a console.

- **Speed Slice**: 1.2 compared whole vertex arrays for every cut piece, which slowed matches to 14-36 FPS and still left pieces out.
  Each array is now uploaded once and compared only if the game wrote to it. PC.
- **Pauses**: scene changes run their slowest loops natively, saving happens in the background, and 182 more pipelines are included,
  most of them for Golf, which stood still for about 13 seconds the first time. PC.
- **Motion**: the heading no longer drifts to one side (Table Tennis), Frisbee throws are read better, the stick recentres.
- **Game threads** start with the Wii's floating point mode. PC.

## Version 1.2, Resort only

Wii Sports stays at 1.1 for now. "PC" means compared side by side with 1.1 in the PC test build; the rest still has to be
confirmed on a console.

- **Mii pictures** no longer miss glasses, faces or whole heads. The game frees a picture's shapes right after drawing it;
  that memory is now given back only when the queued drawing has read it (`EGG::ExpHeap::destroy`). PC.
- **Speed Slice**: pieces and scenery no longer vanish after many cuts. Vertex arrays shared by many pieces go to the GPU
  once a frame, not once a piece. PC.
- **Pauses of 1 to 6 seconds** on the first visit to a sport: the shaders recorded on a console are included.
- **Memory**: command memory that deko3d 0.5.0 lost every frame (about 15 MiB a minute) is used again.

## Version 1.1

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
