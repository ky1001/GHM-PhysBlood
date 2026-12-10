# GHM PhysBlood 2.1.3

Shader prefix `ghmpbc03_` (was `ghmpbc02_`), 39 shaders (Shader Model 3).

## Fluid Surface, Normals & Wall PBR Shaders
- **Dynamic fluid normal RT (`fluidnrm_ps30`)**: Dedicated fluid-height normal map eliminates the bright white specular leak-blob artifact on dripping and pooling blood (capped Fresnel + tamed grazing SSR) and gives believable flowing fluid relief.
- **Viscosity-scaled footprints, dents & smudging (`dent_ps30`, `footstamp_ps30`, `bakedent_ps30`)**: Players and NPCs leave dynamic footprint dents in blood pools. Fresh liquid pools heal footprints in 1–2 seconds, drying pools hold imprints much longer, and stepping through thick pools smudges and drags blood dynamically.
- **Surface-aware porous capillary soaking (`sh_config.lua`, `ghmpb_surface_main.h`, `ghmpb_surf_split.h`)**: Porous surfaces (concrete, brick, plaster, wood, dirt, sand, carpet, cloth, paper) wick blood outward over time with bright capillary drying edges, while non-porous materials (metal, glass, tile, ice, rubber) stay crisp.
- **Per-pixel PBR wall blood shader (`wallblood_ps30`, `ghmpb_wall_shader 1`)**: Replaces flat modulate wall spatters with wet-to-dry per-pixel normals, wall bump bleed-through, specular highlights, and porous soaking.
- **Ragdoll center/impact auto-pooling fixed**: Stops unwanted blood pools from spawning automatically under ragdoll centers or non-bleeding ragdoll impacts.

## Co-op / Multiplayer Sync & Live Bleeding
- **Late-joiner & co-op history sync (`sv_core.lua`, `sv_history.lua`, `sv_mp.lua`)**: Other players connecting to a local server or multiplayer session now receive previously spawned blood pools, spatter, and body wounds.
- **Improved live NPC bleeding & GHM FLESH bridge (`cl_flesh.lua`, `cl_wounds.lua`)**: Reliable arterial spurts, weeping wounds, and anatomical hit-site bleeding for both live NPCs and corpses.

## Performance & ARC9 / PiP Optics Optimization
- **ARC9 / PiP scope FPS fix (`cl_render.lua`, `cl_surfaces.lua`, `cl_vat.lua`, `cl_entities.lua`)**: Skips redundant fluid stepping, read-backs, and expensive secondary passes during Picture-in-Picture weapon scope renders.
- **CPU & GPU overhead reductions (`cl_governor.lua`, `cl_particles.lua`, `cl_probes.lua`, `cl_bsptex.lua`, `cl_maplights.lua`, `cl_splatmesh.lua`, `cl_screen.lua`)**: Tighter adaptive governor pressure tracking, lower trace and per-frame allocation overhead, and smoother frame pacing in heavy combat.
