# GHM PhysBlood 2.0.1

The 2.0 overhaul. Shader prefix `ghmpbc02_` (was `ghmpbb74_`), 34 shaders, Shader Model 3 only.

## Pools
- **Tendrils removed.** `cl_tendrils.lua` and the `ghmpb_pool_tendrils` setting are gone, and so are the tendril valleys
  in the shaders.
- **Floor solver resolution.** Ultra world patches are 256x256 (40 u patches: about 3 mm per texel). `ghmpb_ultra_512 1`
  brings back 512x512 (4x the GPU load and video memory); changing it clears the blood. Quality 2 and 3 use 192 and 256.
  Body films on Ultra are 512x320 (were 640x448), or 640x448 with `ghmpb_ultra_512 1`.
- **Floor shaders** (from the shader manifest notes): directional impact momentum in `simfloor_ps30`; isotropic
  micro-relief and broad floor swells in `pforce_ps30`; a darker meniscus lip and refracted grazing edge light in
  `surfbase_ps30`; slope-safe pool levelling (no ramp seams); deep crimson-oxblood optics; indoor wet key specular;
  wall-run gravity and clean grout normals; the 512 px reflection probe atlas fixed.
- **Settled pools:** settled pools share one quarter-resolution framebuffer blur with a 4-tap screen-space reflection
  (`surfcoat_ps30` / `surfstatic_ps30`), which fixes the bright square seam where a settled pool met a live one.
  Overlapping patches settle together as one group.

## Wounds
- Wound stamps on bodies are placed at the wound's lower lip and run down from it (`StampWoundRim`), with more blood.
- Weeping wounds start more often (from 16 damage) and bleed longer; arterial hits are about 1.45x as likely and a little
  stronger. Nose, mouth and ear bleeding is finer.
- GHM FLESH (`GHMFL_ClientWound` / `GHMFL_ClientBisect`): cut vessels spurt with the heart rate, which rises as the NPC
  loses health, and fade out over 6-9 s after death; deep craters well blood down the body and onto the floor, and a
  moving NPC drips from its open wounds.
- Skin and cloth film parameters changed (less lift, thinner retained film).

## Performance
- The pool detail atlas (2048x2048 RGBA16F, 42 MB) was re-uploaded every 2 s with its mips, a stutter. It is now uploaded
  on start, when a setting or the materials change, and every 60 s as a safety refresh.
- The framebuffer blur is made at most once a frame.
- The full-screen copy before the live blood is skipped when no settled blood was drawn on screen, and the drops reuse
  the copy made this frame.
- GPU read-backs are skipped when there are no patches, body films, smears or pending albedo reads.
- Defaults: `ghmpb_sim_hz` 30 (was 45) and `ghmpb_perf_adaptive` 1 (was 0). A player on an older config version who had
  45 Hz or adaptive quality off is switched to 30 Hz and adaptive on once (config version 2000).

## Native module v6 (`native/ghm_physblood.cpp`, `require("ghmpb_native_v6")`)
- Drops live in a dense array with generation-checked handles; a removed drop is swapped with the last one (no map rebuild
  each frame).
- Coalescence uses a fixed 16,384-bucket spatial hash with a dirty-bucket list (no per-frame heap allocations).
- `RenderData` can cull drops outside the view or too far away before they reach Lua.
- `WetAdd` / `WetAt` / `WetClear`: a 16,384-slot wet-floor grid (4 u cells) in place of per-impact Lua tables.
- `CorpseSync` / `CorpseQuery`: a sphere-segment broadphase for corpses during drop tracing.
- `FarStep`: a fast ballistic sub-stepper for far drops.
- It still uses only the GMod Lua C API (no engine interfaces, no file or network access). The MinGW build imports only
  `KERNEL32.dll` and `msvcrt.dll`.
- `cl_native.lua` loads v6 first, then v5 down to v1, then runs the plain Lua code.

## Shader source (`shadersrc/`)
Changed: `ghmpb_caz.h`, `ghmpb_common.h`, `ghmpb_shade.h`, `ghmpb_sim_main.h`, `ghmpb_surf_split.h`,
`ghmpb_surface_main.h`, `pforce_ps30.hlsl` (ridged tendril valleys removed; organic micro-relief and pinning lobes) and
`surfstatic_ps30.hlsl` (`GHMPB_FBBLUR_STATIC`: the shared framebuffer blur). The 2.0.1 shaders in `prebuilt/` were compiled
from these sources on Windows; they have not been rebuilt byte-for-byte here.

## Known issue: DirectX 11 mods
2.0.1 ships no `_ps50` shaders (1.26.13 had 28 of them). With a DirectX 11 mod installed (the game reports
`mat_dx11_deferred`, `r_dx11_simd`, `dx11_noslimcb` or `lux_dump_shaderparamhelp`), `cl_gpu.lua` still asks for the
`_ps50` names, and the shader check reports the pack as incomplete.

## Tests
The LuaJIT mock tests pin the 1.26.8 defaults; with 2.0.1 these report the expected changes (adaptive quality on, the new
shader pack, the slide and stream timings), and two tests need `render.GetRenderTarget` in the mock.
