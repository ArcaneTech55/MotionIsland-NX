# shaderc_nx: the console's shaders, compiled on a PC

The Switch keys its shader cache by the WGSL text, so a change to the renderer's shader generator (`gx/shader.cpp`)
makes the shaders shipped in `<game>/deko/dksh_extra.bin` useless: the console would compile each again, about a second
apiece. This tool runs the console's own steps (WGSL -> Tint -> GLSL -> uam -> DKSH) here. Checked against a console's
cache: 820 of 820 shaders byte-identical.

1. Build it with CMake (`CMakeLists.txt`); it needs Dawn at commit 80ee0043018a51532ea0fa2e77496cc66634157e with the
   toolkit's Tint edits, and the toolkit's uam.
2. Get the texts: a PC build that writes each WGSL module it makes to `wgsl/<hash>.wgsl`, started with the game's
   `initial_pipeline_cache.db` as its pipeline cache, makes all of them at boot.
3. `python console_wgsl.py <pc texts> <console texts>` puts in the two places where the console's text differs.
4. `shaderc_nx compile out.bin 19 <console texts> [part parts]` (19: GX config version). Parts can run side by side.
5. Merge the parts with `deko-training.py pack-dksh` into `<game>/deko/dksh_extra.bin`.

`shaderc_nx check <cache.bin> 19 <texts>` compares with a console's cache, `shaderc_nx text <file>` prints the GLSL,
`ops.py` counts a compiled shader's instructions, `test_tev.cpp` compares the float colour stages with the integer ones.
