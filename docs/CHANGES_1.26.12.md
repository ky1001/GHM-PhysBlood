# GHM PhysBlood 1.26.12

## New setting: Thick pools
Look tab > **Thick pools** (`ghmpb_thick_pools`, off by default, per player).
- Blood on the world holds 1.8x the Simulation > Thickness setting's surface pinning before it spreads (capped at 4.5):
  pools stand deeper and rounder and cover a little less floor for the same blood. Deep pools get the dark middle below.
- The film relief of world blood is 1.5x: raised rims that catch the light.
- Blood on bodies is not changed. Works live.

## Shine back on pools and blood
Players found 1.26.11's blood "not shiny or reflective any more". `G.SHADER_COMP.refl` (6/64) dims the reflection so the
blurred sky / probe reflection does not lay a milky veil over red pools - but it dimmed the sharp reflections and the
light highlights with it (about 18 % of physical on a fresh pool, 9 % once clotted).
The sharp parts now have their own scale (`ghmpb_sharpScale` in `ghmpb_shade.h`): about physical strength at Shine 1
(100 % fresh, 75 % once gelled), still scaled by the Shine slider and by drying.
- Light highlights (sun, flashlight, map lamps, meniscus rim glints) on pools and on blood on bodies.
- The reflection of the scene itself (screen-space reflection at low angles, the mirrored floor) on pools.
- The blurred sky / probe / cubemap reflection keeps the 1.26.11 level.

## Pool look v2
- **Refracted light path** (n = 1.35): pools look deeper and darker seen from low down (up to ~1.22x optical depth).
- **Deep centres:** past 0.5 mm the red is absorbed as well (Beer-Lambert both ways): thin rims and spatter stay crimson,
  the middle of a deep pool goes dark maroon, darker as it clots.
- **Micro edge cut-out:** a pool's thin rim does not end on a smooth contour - tiny dry pores show through
  (world-anchored noise, scaled by how thick the pool is).
- A Bingham yield in the solver (finite sheets and fingers on faint slopes) is in the source but off
  (`GHMPB_YIELD_ON 0`): it kept splats from levelling and drew lines through spatter. Back once it is tuned.

## Shaders
| Shader | Change | Instruction slots / temp registers |
|---|---|---|
| `surfbase_ps30` | pool look v2 | 2929 -> 3060 / 29 |
| `surfcoat_ps30` | pool look v2 cut-out, sharp shine | 3640 -> 3759 / 30 |
| `surfstatic_ps30` | pool look v2, sharp shine | 3802 -> 3942 / 29 |
| `bodyfilm_ps30` | sharp highlights | 3009 -> 3015 / 32 |
| `bodystatic_ps30` | sharp highlights | 2832 -> 2837 / 31 |

Unchanged: `sim_ps30` (byte-identical), `surface_ps30` (the single-pass fallback, at its limit), the DirectX 11 `_ps50`
files. Built with the Windows SDK fxc 10.0.26100; the 1.26.11 sources rebuild byte-identical (see the README).
