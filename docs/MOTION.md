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
   game sees it. 1.6 set it to `Loose`, 1.7 is back at `Standard`, because it no longer learns drift in the hand itself. What each mode does is not documented; see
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
| **Version 1.9** | **2.1°** | **3.6°** | **7.9°** |
| **Version 1.9, a Joy-Con measured before** | **1.8°** | **3.2°** | **1.7°** |

The libraries ran with default settings close to them, not tuned for these movements, so this is a reason for a choice and not a verdict
on them. The system's own fusion cannot be simulated. WuhuMotion Lab shows and records it beside ours.

## The filter

`Estimator` is an error-state Kalman filter with twelve states: attitude error, gyro bias, accelerometer offset and the hand's velocity.

- The gyro alone moves the attitude. Everything else only corrects it, slowly, so there is no added delay.
- A hand cannot keep accelerating: over time its velocity stays small. That turns the accelerometer into a gravity reference **during**
  movement. The faster the hand turns, the less it counts.
- An accelerometer at its limit (8 g) says little, and is trusted accordingly.
- This reference may not touch the heading, which gravity cannot show. Of the gyro's drift it corrects a little (`kByGravity`), and only on the two
  axes where gravity would show a turn: a tilt the gyro reports and gravity does not see is drift. About the vertical a slow aim and drift look the
  same, and nothing is learnt there. Not in fast movements, and never with a faulty accelerometer. 1.7 and 1.8 did not do this at all.
- `Solve` collects calm moments in different poses and solves gravity and offset directly. It is for badly calibrated sensors.

`Rest` measures drift, and only when the Joy-Con lies still: for 1.5 s the rate is below 5 °/s, hardly noisy, does not sway, gravity does not
tilt by 0.13 degrees, and the system agrees (`hidIsSixAxisSensorAtRest`). Simulated hands, however steady, never passed in ten minutes for
each case; on a table it takes 1.5 s and is right to 0.013 °/s.

`joycon_memory.h` keeps that measurement for each Joy-Con in `joycons.cfg` and gives it to the filter the next time (`Know`): near the truth, but
not sure, so that a new measurement replaces it at once. The game's thread never waits for the system or the card; a background thread does that.

## Players

`joycon_players.h` decides who holds what. It looks at the places the system reports and gives one order at a time, to join two Joy-Cons or to
swap two places, until the system's numbers are the players' numbers. If the system refuses an order the player is kept all the same.

Everything here exists once per Joy-Con: filter, drift, sample clock, pointer, direction. Nothing is shared, and nothing refers to the
console or to the TV except the direction the player confirmed with a stick click. So it does not matter where the console stands or
whether a player stands beside the TV. In the test four players with different movements, drift and directions of up to 52 degrees to the side
get bit for bit the same data as alone and in the middle.

A sport may set "forward" itself, but only within half a second of a press of A or B, and only within 46 degrees of the known direction.

## Time

`SampleAge` compares each sample's own clock with its arrival. The smallest delay seen is the radio's; anything above it is waiting.
`Tracker::Ahead` turns the attitude forward by that age. It follows the rate and how the rate changes, since a straight line is off by a quarter
of a degree after 15 ms in a cut. A braking hand comes to a stop there and is never turned back.
Rates and accelerations go to the game unchanged.

## Pointing

The pointer is where a ray from the controller meets the screen's plane (`tan`, not degrees). Centring stores a quaternion, so it works in
any grip and at once. The controller's own orientation is never changed by the pointer, so a paddle
cannot lock at the edge of the screen.

**Tremble.** A hand trembles 7 to 12 times a second. Up to 1.7 the pointer's filter opened with the speed of that tremble, and leading the
pointer made it twice as large. `Steady` tells the two apart by direction: over a tenth of a second a tremble adds up to nothing, a movement
does not. It learns how strong the tremble usually is; what clearly exceeds it opens the filter within one sample. The lead is given in full
only to a hand that surely moves.

Since 1.9 `Hand` works before it. Two Kalman filters side by side, one for a hand that stands and one for a hand that moves, each follow place,
speed and the tremble as a swinging of its own; how well each foretells the next sample decides which counts. `Steady` then sees the movement
without most of the tremble, and need not wait as long. What it still trails by is given back in part, in the direction of the movement.

**Ahead of the screen.** The pointer is led by 8 ms (25 in 1.7). More would hide more of a TV's delay, and overshoot when the hand stops:
with a shaky hand in the simulation up to 21 pixels in 1.7, 8 now. `pointer_ahead` changes it.

There was a sensor bar mode in 1.6, with the right Joy-Con's infrared camera. It lagged on a real Switch and was removed.
