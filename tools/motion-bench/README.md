# Motion benchmark

`python run.py` builds and runs five simulations on a PC in under a minute. It needs clang++ or g++ (C++20) and, the first time, a
connection: the two libraries it compares with are fetched from their own pages. A g++ in a folder with a
space in its path may fail to link; give the folder of another compiler then: `python run.py C:/llvm-mingw/bin`.

| Program | What it measures |
|---|---|
| `filters.cpp` | Six sports of three minutes, three hands (steady, normal, shaky), four qualities of sensor, two seeds. Every filter gets the same samples |
| `pointing.cpp` | Samples in radio packets, read once a frame: pointer and direction against the truth at that moment. Slow turns on purpose |
| `pointer.cpp` | How still the pointer stands, how far it overshoots and how late it is, in pixels, for three hands. `WANDER=1`: a tremble whose frequency wanders; `SEED0`, `SEEDS`: other hands |
| `memory.cpp` | The drift remembered for each Joy-Con: late answers, damaged files, two threads at once |
| `players.cpp` | Which Joy-Con belongs to which player: pairs, singles, sleep, reconnecting, about 265,000 random changes |

The hands are models (`sportsim.h`): an arm, a wrist, sway and tremor, gyro noise and drift, accelerometer noise, scale error, offset and
its 8 g limit. The errors are of the size seen in logs of real Joy-Cons. A model is not a player: read the results as a comparison, not as a promise.
`motion15.h` is version 1.5's code. The other libraries run with settings close to their defaults.
