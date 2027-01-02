# How the motion works

The idea is simple: you move, the game moves, and nothing gets in the way. All of it lives in `source/motion`, and both games plus
MotionIsland Lab share it.

```
Joy-Con ──► sensor thread (every 4 ms) ──► ring buffer ──► once a frame, every sample in order
                                                                  │
                                                    filter: which way is the Joy-Con facing?
                                                                  │
                          ┌───────────────────────────────────────┼─────────────────────────────┐
                          ▼                                       ▼                             ▼
                   pointer on screen                     sword, paddle, direction        speed and force
                  motion_pointing.h                 motion_pose.h, resort_hands.h        for the game
```

## Two motions

The games use B. A is off unless you ask for it: `motion_b 0` plays with A, and with `motion_switch 1` you hold the stick in for a second to change between them. `motion_engine.h` runs both all the time and makes sure nothing jumps.

- **B, the new one** (`motion_direct.h`): the gyro turns the paddle, gravity keeps it level, the Switch takes care of the drift. No smoothing, no guessing ahead. Gravity
  only corrects while your hand moves, so you never see it
- **A, 2.4's**: the Kalman filter, smoothing and guessing ahead described below

`motion_recorder.h` writes down what both of them do, and `tools/motion_report.py` compares them.

## Reading the Joy-Con

The Switch keeps a list of the last 16 reports. The usual library function wants all 16 in a row, so one lost packet makes it wait 80 ms, or
forever if the Joy-Con goes quiet. Why wait for something that's gone? `sensor_reader.h` takes what's there, and `SampleClock` works out how much time is missing.

Samples also arrive up to 15 ms old. In a fast cut that's several degrees! So `Tracker::Ahead` moves the direction forward to right now. If your
hand is braking, it stops there and never swings back.

## Working out the direction

`Estimator` is an error-state Kalman filter with twelve states. Sounds scary, but the idea is simple:

- **The gyro does the moving.** Everything else only corrects it slowly, so there's no added delay
- **Gravity shows which way is down**, even while you play. The faster you turn, the less it counts
- **Gravity can't show where the TV is**, so it's never allowed to touch "forward"
- **At its limit a sensor isn't trusted much.** That's 7 g, or 5 turns a second

## Getting rid of drift

Every gyro drifts a bit. The trick is to measure it while the Joy-Con really lies still, and that's what `Rest` does. It needs 1.5 seconds of proper
stillness, and the Switch has to agree. In simulations no hand ever passed as a table, however steady.

Up to 2.2 this measured... nothing. The Switch's standard mode shows an exact 0 for a Joy-Con at rest, so the drift was hidden. Now an exact 0 doesn't
count, and the games ask for the loose mode. Nintendo doesn't say what the modes really do. Motion B uses the standard mode again and measures nothing itself.

- **`Level`** works out how wrong the accelerometer and the gyro are, from calm moments while you play
- **`Drift`** catches what gravity can still show about leftover drift
- **`joycon_memory.h`** saves all of it in `calibration_a.cfg` and `calibration_b.cfg`, for each Joy-Con. The game never waits for that file

## Pointing

The pointer is a straight line from your Joy-Con to the screen. No sensor bar.

- **Shaky hands are normal.** A hand trembles 7 to 12 times a second. `Steady` calms that down and opens up as soon as you really move
- **Swords and paddles** get the same treatment from `Hold`, and are never more than 1.5 degrees away from your hand. Swing speed and force skip it completely
- **It's shown 8 ms ahead** to hide a bit of delay. You can change that with `pointer_ahead`
- **Clicking to recentre** waits until your hand has arrived, so a click in the middle of a swing doesn't mess up your aim

1.6 had a mode that used the Joy-Con's infrared camera. It lagged on a real Switch, so it's gone.

## Table Tennis and Swordplay

These two were weird. The game ignored the direction it was given and worked out its own, using a sensor bar that isn't there. So it kept pulling you
back to level: hold the Joy-Con at 76 degrees and the paddle showed 36.

`resort_hands.h` now runs right after the game's own update and puts the real direction back. Speed and swing detection stay the game's.

## More than one player

Every Joy-Con has its own filter, drift, pointer and direction. Nothing is shared, so it doesn't matter where you stand or what the others do. In a
test, four players got exactly the same data together as they did alone.

`joycon_players.h` makes sure everyone keeps their number, also after sleep or an empty battery.

## Why this filter?

Because it did best in the test. Simulated hands, six sports:

| Filter | Tilt error (95 %) | Worst | "Forward" lost in 3 min |
|---|---:|---:|---:|
| Gyro only | 19.3° | 25.8° | 10.4° |
| Madgwick, β 0.04 | 3.0° | 5.8° | 10.4° |
| Mahony, Kp 0.5 | 7.4° | 12.1° | 12.6° |
| xioTechnologies Fusion | 3.0° | 37.7° | 33.7° |
| GamepadMotionHelpers | 3.9° | 9.5° | 33.2° |
| Version 1.5 | 3.1° | 20.6° | 7.9° |
| Version 1.6 | 2.1° | 3.7° | 6.7° |
| Versions 1.7 and 1.8 | 2.1° | 3.7° | 9.2° |
| Version 1.9 | 2.1° | 3.6° | 7.9° |
| **Version 2.0** | **2.1°** | **3.7°** | **9.2°** |

To be fair, the other libraries ran close to their default settings and weren't tuned for this. Run it yourself with `python tools/motion-bench/run.py`.
