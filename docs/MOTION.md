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
   │                ▲
   └─infrared─► joycon_ir.h ─► sensor_bar.h ─► moves the pointer's centre, slowly
```

## What was wrong

Found in the code and in logs recorded on the console with earlier versions:

1. **Joy-Con accelerometers are not perfect.** One of the logged Joy-Cons reads 0.8 to 3.5 g lying still, another 0.90 g. Every version so
   far took the reading for the truth, so "down" was wrong by degrees, and with it the axis every turn was measured about.
2. **Two drift corrections ran one after the other.** The system's own (`Standard` by default) can take a slow turn for drift before the
   game sees it. Now it is set to `Loose` and only one correction decides. What each mode does is not documented; see
   [HARDWARE-TESTS.md](HARDWARE-TESTS.md).
3. **Samples were treated as if they were new.** They arrive in packets, up to 15 ms old, with another age in every frame. In a fast cut
   that is several degrees, and while aiming it is jitter that no filter can remove without adding lag.
4. **Slow turns were learnt as drift**, up to about 1 °/s.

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
| **Version 1.6** | **2.1°** | **3.7°** | **6.7°** |

The libraries ran with default settings close to them, not tuned for these movements, so this is a reason for a choice and not a verdict
on them. The system's own fusion cannot be simulated. WuhuMotion Lab shows and records it beside ours.

## The filter

`Estimator` is an error-state Kalman filter with twelve states: attitude error, gyro bias, accelerometer offset and the hand's velocity.

- The gyro alone moves the attitude. Everything else only corrects it, slowly, so there is no added delay.
- A hand cannot keep accelerating: over time its velocity stays small. That turns the accelerometer into a gravity reference **during**
  movement. The faster the hand turns, the less it counts.
- An accelerometer at its limit (8 g) says little, and is trusted accordingly.
- This reference may not touch the heading, which gravity cannot show.
- `Solve` collects calm moments in different poses and solves gravity and offset directly. It is for badly calibrated sensors.

`Rest` learns drift from a controller that lies still, and from a hand that only holds it. A rate counts as drift when it stays the same
*in the controller's own axes* while the hand changes its pose, or when it is too slow or goes on too long to be aiming.

## Time

`SampleAge` compares each sample's own clock with its arrival. The smallest delay seen is the radio's; anything above it is waiting.
`Tracker::Ahead` turns the attitude forward by that age with the current rate, less when the hand is braking, so a stop is not overshot.
Rates and accelerations go to the game unchanged.

## Pointing

The pointer is where a ray from the controller meets the screen's plane (`tan`, not degrees). Centring stores a quaternion, so it works in
any grip and at once. `Steady` calms tremor below about a tenth of a degree and lets go as soon as the hand moves. The controller's own
orientation is never changed by the pointer, so a paddle cannot lock at the edge of the screen.

## The sensor bar

**Experimental, and not yet tried on hardware.** The right Joy-Con has an infrared camera, a sensor bar is two groups of infrared lights.

- **Grip.** The camera looks out of the bottom edge. In the normal grip that is towards the player, so for this mode the Joy-Con is turned
  round. Motion, pointer and stick turn with it.
- **Finding the bar.** The system's clustering processor returns up to 16 bright spots per picture. Two that are level in the room (by the
  gyro's attitude), about equally bright and still for a third of a second are the bar. Lamps and reflections fail one of these.
- **The lens.** Field of view and mounting are not documented. A light that stands still moves in the picture exactly as the gyro says the
  hand turned; a least-squares fit of the two gives scale, rotation and mirroring in a few seconds. It is kept in `ir_camera.cfg`.
- **What it corrects.** Only the pointer's centre, with a half-second time constant. The gyro steers. When the bar goes out of view nothing
  jumps; the pointer simply drifts as it does without a bar.
- **Calibration.** Point at the middle of the screen and click the stick: the bar's position relative to it is saved.

In simulation (camera with 45 to 75° of view, mirrored or turned, one or two lamps in the room, 1 °/s of gyro drift) the pointer stays 1.3
to 2.3° from the truth on average and at most 4.5°. Without the bar in view the same drift costs 10° in ten seconds.

**Unknown until tested:** whether the camera's filter lets a sensor bar's light (about 940 nm) through strongly enough, at what distance,
the picture rate and delay, and whether reading it disturbs the radio with several players.
