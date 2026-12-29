# The motion pipeline

All of it is in `source/motion` (header-only C++20, no game code), shared by both games and by WuhuMotion Lab.

```
Joy-Con ──radio, 3 samples per 15 ms──► HID service
   │                                       │ sensor thread, every 4 ms: number, time, arrival
   │                                       ▼
   │                                   ring buffer ──► once a frame, every sample in order
   │                                                      │
   │                        motion_fusion.h   Rest ─► Estimator ─► Tracker
   │                                                      │ attitude, true rate, true acceleration
   │                ┌─────────────────────────────────────┼──────────────────────────┐
   │                ▼                                     ▼                          ▼
   │        motion_pointing.h                      motion_pose.h                 KPAD samples
   │        ray through the screen                 MotionPlus direction          acceleration, rates
   │                                                      │
   │                                               resort_hands.h: the same direction for paddle and sword
```

## What was wrong before 1.6

Found in the code and in logs recorded on the console with earlier versions:

1. **Joy-Con accelerometers are not perfect.** One of the logged Joy-Cons reads 0.8 to 3.5 g lying still, another 0.90 g. Every version so
   far took the reading for the truth, so "down" was wrong by degrees, and with it the axis every turn was measured about.
2. **Two drift corrections ran one after the other.** The system's own (`Standard` by default) can take a slow turn for drift before the
   game sees it. 1.6 set it to `Loose`, 1.7 went back to `Standard`, because it no longer learnt drift in the hand itself, and 2.4 uses `Loose` again (see `Rest`). What each mode does is not documented; see
   [HARDWARE-TESTS.md](HARDWARE-TESTS.md).
3. **Samples were treated as if they were new.** They arrive in packets, up to 15 ms old, with another age in every frame. In a fast cut
   that is several degrees, and while aiming it is jitter that no filter can remove without adding lag.
4. **Slow turns were learnt as drift**, up to about 1 °/s.

## What was still wrong in 1.6

All tests up to 1.6 looked at what these files hand to the game. In Table Tennis and Swordplay the game does not use it. Its hand class
(`8037C7F4` in the American version) adds up the rotation rates itself and corrects the sum every frame: a little towards gravity, and 3 %
towards where the pointer says the remote is, *with the roll of the two infrared lights*. A Joy-Con has no such lights. The port reported a
pair that is always level, so the game kept turning the paddle back to level, and past 90 degrees over to the other side. Swordplay also
pulls a fast sword towards a neutral pose.

A Joy-Con rolled 76 degrees showed a paddle at 36. After swings the error stayed at 13 to 56 degrees for seconds.

`resort_hands.h` runs after the game's own update and replaces that direction with ours, for each hand and each fresh sample. Speeds,
swing detection and everything else stay the game's. The other sports read our direction directly (Basketball, Canoeing, Archery, Frisbee,
Bowling), or add up the rates correctly and start afresh at each stroke (Golf).

## Which filter

Compared in `tools/motion-bench` on simulated hands in six sports with the errors above:

| Filter | Tilt error 95 %, typical Joy-Con | Worst | Heading lost in 3 min |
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

The libraries ran with default settings close to them, not tuned for these movements, so this is a reason for a choice and not a verdict
on them. The system's own fusion cannot be simulated. WuhuMotion Lab shows and records it beside ours.

## The filter

`Estimator` is an error-state Kalman filter with twelve states: attitude error, gyro bias, accelerometer offset and the hand's velocity.

- The gyro alone moves the attitude. Everything else only corrects it, slowly, so there is no added delay.
- A hand cannot keep accelerating: over time its velocity stays small. That turns the accelerometer into a gravity reference **during**
  movement. The faster the hand turns, the less it counts.
- The console reports at most 7 g and 5 turns a second on an axis. A sensor at that limit says little, and is trusted accordingly.
- This reference may not touch the heading, which gravity cannot show, nor the gyro's drift. That is measured at rest. What is left of it about the level axes, `Drift`
  learns from how gravity turned between two calm moments; about the vertical nothing in play tells it.
- `Solve` collects calm moments in different poses and solves gravity and offset directly. It is for badly calibrated sensors.

`Rest` measures drift, and only when the Joy-Con lies still: for 1.5 s the rate is below 5 °/s, hardly noisy, does not sway, gravity does not
tilt by 0.13 degrees, and the system agrees (`hidIsSixAxisSensorAtRest`). Simulated hands, however steady, never passed in ten minutes for
each case; on a table it takes 1.5 s and is right to 0.013 °/s.

Up to 2.2 this measured nothing: with the console's `Standard` correction a Joy-Con that lies still reads exactly 0, and its real rate only comes back
when it moves. An exact 0 is therefore no measurement now, and the games ask the console for `Loose`. With a rate that was measured, `Drift` starts anew.

`joycon_memory.h` keeps the rest rate, the accelerometer's zero and the gyro's gain of every Joy-Con in `calibration.cfg`. A rest rate counts only for the
correction mode it was measured in. A background thread reads and writes the file; the game never waits for it.

`Level` finds what the console's calibration left over: the accelerometer's zero and the gyro's gain on each axis. Every calm tenth of a second gives a
pose in which the sensor must read 1 g, and two of them give a turn of gravity that must be the gyro's. Six unknowns, one sum of least squares. The zero
is used when it is known to 0.03 g, the gain of an axis when it is known to 2 %. `Learnt` keeps both while the program runs, so that a sensor attached
anew starts with them; if it turns out to be another Joy-Con, they are dropped or outweighed within minutes. `motion.txt` shows them.

The acceleration goes to the game without that offset.

## Reading the sensor

`sensor_reader.h` reads the system's list of the last 16 reports. libnx's own function starts over until all of them follow one another, so one
packet lost on the radio holds it for 80 ms, and for good if the Joy-Con then goes silent. Here a gap ends nothing: `SampleClock` gives the
report after it the time of the missing ones.

## Players

`joycon_players.h` decides who holds what. It looks at the places the system reports and gives one order at a time, to join two Joy-Cons or to
swap two places, until the system's numbers are the players' numbers. If the system refuses an order the player is kept all the same.

Everything here exists once per Joy-Con: filter, drift, sample clock, pointer, direction. Nothing is shared, and nothing refers to the
console or to the TV except the direction the player confirmed with a stick click. So it does not matter where the console stands or
whether a player stands beside the TV. In the test four players with different movements, drift and directions of up to 52 degrees to the side
get bit for bit the same data as alone and in the middle.

A sport may set "forward" itself, but only within half a second of a press of A or B, and only within 46 degrees of the known direction.
In Swordplay and Table Tennis Down on the stick sets it as well, unless the hand is in a swing (`heading::Swing`): there the thumb has slipped.

## Time

`SampleAge` compares each sample's own clock with its arrival. The smallest delay seen is the radio's; anything above it is waiting.
`Tracker::Ahead` turns the attitude forward by that age. It follows the rate and how the rate changes, since a straight line is off by a quarter
of a degree after 15 ms in a cut. A braking hand comes to a stop there and is never turned back.
Rates and accelerations are not turned forward.

## Pointing

The pointer is where a ray from the controller meets the screen's plane (`tan`, not degrees). Centring stores a quaternion, so it works in
any grip. A click counts when the hand has arrived (`Press`): at once if it is calm, within a quarter of a second if not, never during a swing. The controller's own orientation is never changed by the pointer, so a paddle
cannot lock at the edge of the screen.

**Tremble.** A hand trembles 7 to 12 times a second. `Steady` is one low-pass that opens with the speed of the hand, averaged over a tremble,
because a tremble goes nowhere. It learns how strong the tremble usually is; what clearly exceeds it opens the filter within one sample. The lead
grows with the same speed, so a tremble is not led.

**Sword and paddle.** `Hold` does the same to the attitude the hand is shown with, and never lets it be further than 1.5 degrees from the hand. The
rates and accelerations that a game judges a swing by do not pass through it.

**Ahead of the screen.** The pointer is led by 8 ms (25 in 1.7). More would hide more of a TV's delay, and overshoot when the hand stops:
with a shaky hand in the simulation up to 21 pixels in 1.7, 9 now. `pointer_ahead` changes it.

There was a sensor bar mode in 1.6, with the right Joy-Con's infrared camera. It lagged on a real Switch and was removed.
