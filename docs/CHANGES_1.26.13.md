# GHM PhysBlood 1.26.13

## Pools from GHM PhysBlood for Arma 3
GHM: GMod's pools were "still not the same as the Arma DLL's" (shape, speed and size, look, slopes and edges).

**Floors run the Arma pool solver's edges** (`gpb_pool.cpp` `sink`), in a sim build of their own, `simfloor_ps30` (new).
Floors are planes with gravity into them over 300 cm/s² (up to about 75°); walls, steep slopes and bodies keep `sim_ps30`.
- A dry texel takes blood only once the head at the pool's edge reaches its own threshold: the Arma front
  ((0.5 + 2.2 pin) mm: 1.3 on sealed floors, 1.6 on concrete, 2 on soil, 2.7 on sand) x the floor's lognormal pinning lobes
  x the contact line's curvature (0.8 in a notch .. 1.8 at a tip). A film thinner than puddle depth gets only a share of a drop
  below it.
- Bingham yield: no flow while ρ g h slope ≤ 0.012 Pa (+ 3 Pa x clot²). Lubrication flux ρ g h³ / (3 μ) slope, μ 4.5 mPa·s
  (x (1 + 45 clot³)); per step at most 15 % of the head difference and 16 % of the blood above the retained film
  (diagonals 3.75 % / 4 %). Both texels of an edge work it out alike, so blood is conserved.
- Slopes: the tip rule eases off on a slope (as in the Arma solver), and the front feels the plane's fall over one of the
  Arma solver's 1.7 cm cells, not over one texel. The per-step caps lean downhill on a slope (each way out of a texel gets
  exp(beta x its alignment with downhill) of them, normalised so all eight still add up to the same total): on fine texels the
  caps had held blood to a quarter of the speed its flux gives down a slope. Offline on a 1 in 20 slope (3 mm texels) the
  pool covers 0.111 / 0.329 m² at 5 / 15 s (Arma 0.183 / 0.463; without these 0.103 / 0.286). Arma's narrow streams are not
  matched yet: GMod's slope pools stay broader.
- The levelling of a pool's interior is a tenth of the old rate at 6 mm texels and keeps the same reach in metres at any
  texel size.
- Blood fed to a floor pool lands as the Arma solver pours it: a round cap at the pool's own depth, 2.5 to 10 cm across
  (it landed in 1 to 5 cm and had to run out from there).

Measured offline (the Arma solver built from its source next to a mirror of the GMod sim shader, the same bleeding body on
concrete, 1227 ml over 60 s):

| | 5 s | 15 s | 30 s | 60 s |
|---|---|---|---|---|
| Arma 3 (1.7 cm cells): wet area / mean depth | 0.125 m² / 1.4 mm | 0.261 / 1.8 | 0.380 / 2.0 | 0.499 / 2.3 |
| GMod 1.26.13, 6 mm texels | 0.111 / 1.6 | 0.237 / 1.9 | 0.380 / 1.9 | 0.562 / 1.9 |
| GMod 1.26.13, 3 mm texels | 0.097 / 1.8 | 0.211 / 2.1 | 0.347 / 2.1 | |
| GMod 1.26.13, 1.5 mm texels (Ultra) | 0.091 / 1.9 | 0.210 / 2.1 | | |
| GMod 1.26.12-v17 (old edges), 6 mm | | | 1.65 x Arma's area, half as deep | |

**Floor settings now reach floors.** `GPU.SimParams` tested `hf[4] > 300` for floors since 1.26.9d, but `hf[4]` is gravity
along the plane's normal: negative on a floor. The floor settings (the Arma front, the retained film, the floor viscosity
and pressure pinning, no feed thinning) went to ceilings, and floors ran with the wall pinning (the 1.6 mm Arma front stood
at 0.5). Fixed.

**Arma pool colour.** The two-flux pool colour uses the Arma hook's current absorption (green and blue die within a tenth of
a mm): thin films read red, not orange. `surfbase_ps30`, `surfstatic_ps30`.

**Opaque blood.** GHM: the blood "looks transparent". The layer only absorbed, and red light crossed a 1 mm pool and back at
36 %: pools read as red glass over a light floor. Blood is turbid (the red cells scatter, ~2 / mm in the red), so the light
crossing it is now taken with that loss too: a 1 mm pool lets about 1 % back, 0.3 mm about 20 %, a 0.1 mm smear still 55 %.
The layer reaches its own colour that much sooner and the floor's pattern is gone past 0.1 mm (was 0.25). Its own colour is
a little lighter (Kubelka-Munk with that scattering: R(inf) about 0.3 in the red, was 0.23), so pools keep their brightness
without the floor's light.

**Pool detail.** Cazanu's pool detail (used with permission) adds a stronger relief: x 4.5, at most 0.7 (was x 3 / 0.5).

**No more glitter.** GHM: the blood "glitters" - single white pixels and grain over every stain, and stains a few metres
away turned flat white or black with dark specks. The pool detail sits in a render target whose lower mip levels the driver
makes (auto mip-map) or not, and on GHM's PC they were wrong: a stain far enough away to read them got a random normal per
pixel, or the same strongly tilted one over the whole stain. The detail is now read from the top level only and fades out
before a pixel spans two of its texels (it showed up to twelve). It shows within about a metre or two of the eye, where it
has its full relief. `surfbase_ps30`, `surfcoat_ps30`, `surfstatic_ps30`.

## Floor spray
GHM and players found one bullet's floor spray "cartoony": an even star of long streaks all pointing away from the hit.
`W.RadialStreaks` now throws:
- forward spray (most of it, in a cone along the bullet's path over the floor, the farthest drops; only those land shallow
  enough for a short tail),
- back spatter (a smaller, finer fan towards the shooter),
- a crown (a dense ring of small, nearly round dots close round the hit; all of it for a shot from straight above).
Drop sizes follow a power law (many specks of a few tenths of a mm, a few drops of 2 mm). Twice the drops of the old ring
but far fewer tails, about as many stains in all; fewer with less detail (quality setting, slow frames, big fights).
Settings: "Floor spray round hits near the floor" (`ghmpb_splat_radial`).

## Bodies that hit something hard
GHM: "disable bloodpooling on impact for ragdolls". A dead body that hits something hard (a long fall, a hard throw:
150 damage or more) poured a pool onto the floor under it. That pool is now off by default: the splash of drops stays.
Settings, Collisions: "Pool under a body that hits something hard" (`ghmpb_ragdoll_impact_pool`, 0 / 1).
`ghmpb_physics_blood 0` still turns off all blood from physics impacts.

## Performance
Players: "FPS drops to 20 when hitting NPCs and recovers very slowly".
- **Quiet pools step less often.** The squares joined by blood form groups. A group no new blood has reached steps 1 in 2
  after 12 s, 1 in 3 after 30 s, 1 in 4 after a minute, 1 in 6 after two minutes, with a longer step (never over 0.15 s).
  A bleeding body's pool, and every square joined to it, still steps every time. Before, every square stepped at the full
  rate as long as any blood anywhere was new. A group steps together (blood crossing between its squares adds up) and its
  squares share one step count (the levelling's alternate steps match across their borders).
- **The adaptive quality sees the graphics card.** The blood's share counted only its Lua time; most of its cost is the
  world squares' simulation on the graphics card. 1.5 million simulated texels a frame or more now count as the blood's load.
- **Floors no longer run both edge models.** One sim build with both edges ran both for every edge (a ?: in ps_3_0 runs both
  sides); `simfloor_ps30` runs only the Arma edges.
- The floor spray follows the detail level.

## Shaders
Built with Garry's Mod's own `d3dcompiler_47.dll` (the same compiler as the Windows SDK fxc: the v17 shaders rebuild
byte-identical), ps_3_0.

| Shader | Change | Instruction slots |
|---|---|---|
| `simfloor_ps30` | new: floors, Arma edges, slope caps | 3856 |
| `sim_ps30` | unchanged (walls, steep slopes) | 3918 |
| `surfbase_ps30` | Arma pool colour, opaque blood, pool detail relief, no glitter | 2857 |
| `surfcoat_ps30` | pool detail relief, no glitter | 3417 |
| `surfstatic_ps30` | Arma pool colour, opaque blood, pool detail relief, no glitter | 3915 |
| `surface_ps30` | unchanged | 3986 |
| `pforce_ps30` | Arma floor relief and pinning (from the v15-v17 tests) | 1861 |

`simbody_ps30` and the body shaders stay as in 1.26.12 (not part of these tests; `bodyfilm_ps30` no longer builds from the
v15 `ghmpb_shade.h`: too many temp registers - to fix before the body shaders change again). The DirectX 11 `_ps50` set is
unchanged and has no floor build: there floors keep `sim_ps30` and their old settings.

## Tests
- `tests/mp_mock/test_client_stepgroups.lua` (new): group stepping, step length cap, shared parity, joining.
- `tests/mp_mock/test_client_corpse_impact.lua`: no pool under a smashed body by default, a pool with
  `ghmpb_ragdoll_impact_pool 1`. All other mock tests give the same results as 1.26.12.
- In game: (to fill in)
