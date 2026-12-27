# Shaders and pipelines recorded on a console

Shipped in the NRO's RomFS by `source/build_nx.py` (`deko_seeds`), so they are ready from the first start.

- `dksh_extra.bin`: a console's `Cache/deko/dksh_local.bin`, the shaders it compiled itself. It is merged into the
  toolkit's `initial_dksh_cache.bin` with `deko-training.py pack-dksh`. Without it a sport's first visit compiles about a
  second per shader on the console, and draws whose shader is not ready are skipped.
- `initial_pipeline_cache.db` and `.id`: `deko-training.py pack-pipelines` of the same console's
  `Cache/pipeline_cache_deko.db`. Aurora merges it once per id and prewarms the pipelines at boot.

Both are the renderer's own shaders and pipeline states: no game code or data. To add more, play every sport on a
console, copy those two files from the game's `Cache` folder, and pack them again (the old file goes in first).

Recorded 2026-12-15 on an original Switch, Alex's own play of both games.

Extended 2026-12-23 for 1.4: the same console's cache of 2026-12-22 and the pipelines of the PC test runs, with every
known shader text compiled again by `source/tooling/shaderc` (the console's own translator and compiler). The 1.3.2 set
held 54 stage records whose shader had no compiled code; the console ignores such a record and compiles the shader when
it is first drawn. `pack-dksh` now refuses them.

Extended 2026-12-26 for 1.8: what the same console had compiled itself while playing 1.4 to 1.7.

Extended 2026-12-27 for 2.1: the shaders and pipelines of the draws corrected by `tooling/edits_22.py`, from the PC test runs and compiled with
`tooling/shaderc`, and what the same console had compiled itself. Every shader the shipped pipelines name is in the set.
