# Benchmarks

The numbers from 1.8 to 2.0, for anyone who likes tables. Newer stuff is in the [changelog](../CHANGELOG.md).

Everything in this table was measured **on a PC**, in simulation or in the PC test build. Console results will be added when there are any.

| What | 1.8 | 1.9 | 2.0 |
|---|---:|---:|---:|
| Frames in four seconds with 10 % of the Joy-Con's packets lost (240 is right) | | 160 | **240** |
| Longest stall in the same test | | 281 ms | **none** |
| Pointer held still by a normal hand, movement per frame (1920x1080) | 0.68 px | **0.60 px** | 0.93 px |
| The same, a shaky hand | 1.84 px | **1.51 px** | 2.91 px |
| Small moves, half-way: steady hand | 13 ms late | 10 ms late | **8 ms late** |
| The same, normal hand | 20 ms late | 13 ms late | **9 ms late** |
| The same, shaky hand | 29 ms late | 21 ms late | **12 ms late** |
| Past the target after a quick move, normal hand: mean / worst | 0.4 / 4.0 px | 0.4 / 3.9 px | **0.2** / 4.0 px |
| Heading error after three minutes in the hand, typical Joy-Con | 9.2° | 7.9° | 9.2° |
| Direction of a sword at the moment of the read, cuts (RMS) | 1.12° | 1.07° | 1.12° |

Measured for 1.8: boxing and leaning in Baseball are identical to 1.7 for the same movements; 98 of 98 simulated
swings pass tennis' first test and 87 its stricter second one (1.7: 98 and 89); Joy-Cons joining, splitting, sleeping and returning in another
order end up right in 96 of 96 cases. The paddle and the sword of Resort have exactly the Joy-Con's angle, as since 1.7.

**What 2.0 gave up.** The motion code is simpler and trusts the Joy-Con's gyro as it is. A pointer held still moves more than in 1.9, most of all
with a shaky hand, and is quicker in return. Drift is no longer guessed at in the hand or remembered from another day: lay the Joy-Con down
for two seconds and it is measured anew.

Run them yourself: `python tools/motion-bench/run.py`. It compares with Madgwick, Mahony, xioTechnologies' Fusion and
GamepadMotionHelpers too. The rows about the games' code come from tests that need your disc.

**At stock clocks**, 2.4 runs well when played on a Switch. The figures below are older.

**Frame rate of 1.9.** The games aim at 60 FPS. On a Switch at 1785 MHz, 1.9 held it with 0.4 to 1 % late pictures in Archery, Cycling and the menus.
At the stock 1020 MHz the busiest thread would need 54 to 86 % of its time there on average and more than all of it in the busiest seconds, so
drops were expected, most of all in Swordplay Showdown. That was a calculation; numbers from stock clocks are still welcome. Please send
`speed.txt`.
