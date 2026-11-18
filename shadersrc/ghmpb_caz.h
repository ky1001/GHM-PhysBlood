// =====================================================================================
// GHM PhysBlood (1.26.12): pool detail from Cazanu Blood Pools (a Cyberpunk 2077 mod by Cazanu, used with his permission),
// drawn the way GHM PhysBlood for Arma 3 draws it (hook\ghm_decals.cpp, kPsPool: "the surface of blood up close - fine detail
// kept inside the normal map is what makes a pool read as blood"). Compiled in when the wrapper defines GHMPB_CAZ 1
// (surfbase / surfcoat / surfstatic).
//   - only his blood-surface map (normal + albedo), not his clot map, at its full detail: 2048 texels for his 2.6 m tile
//     (the Arma hook reads the same 2048 x 2048 maps); the first port squeezed it into 896 texels and added the clot map
//     and a contour rim - none of that is in the Arma version
//   - the normal: his slope x 3 (his normalStrength: at 1 it hardly shows), at most 0.5, in the body of the liquid only
//     (0.04 - 0.45 mm), calmer as the blood gels (x (1 - 0.6 clot)); faded out before a pixel spans two of its texels
//     (1.26.13: read from the atlas' top level only - the render target's mip levels can't be trusted, see caz_detail)
//   - the colour: his albedo's luminance moves the blood's oxygen a little ((lum - mean) x 4, as the hook does), so the
//     colour stays ours (every blood type and the players' colours) and only its shade varies
// The map lives in the material-table atlas (MatT; GPU.MatTable in cl_gpu.lua, 2048 x 2048, F16, auto mip-mapped), packed
// offline by tools/make_caz_atlas.py from his DDS files:
//   blood tile  texels [64, 1984) x [64, 1984)   1920 + a 64 texel wrapped gutter on every side
//   material table at x [0, 64), y [0, 8): the far corner of the gutter, which the detail never reads (it fades out
//   before its footprint reaches 16 texels; GPU.MATTAB_X / _Y, ghmpb_mat in ghmpb_shade.h)
//   every texel: r = albedo luminance / mean / 2.5, g = 0.5 (unused), b, a = tangent normal x, y * 0.5 + 0.5
// World-anchored (guv: patch units, continuous across the patches of a plane, wraps at 16): his 2.6 m = 136.5 u = 3.4125
// patch units.
// =====================================================================================

#define CAZ_AW 2048.0
#define CAZ_AH 2048.0
#define CAZ_ORG 64.0
#define CAZ_SIZE 1920.0
#define CAZ_BLOOD_PER 3.4125

// his blood tile at guv (patch units): x = luminance ratio, y unused, zw = tangent normal xy
// (1.26.13) always from the atlas' top level. GHM: the blood "glitters" - white single pixels and grain over every stain,
// and stains a few metres off turned flat white or black with dark specks. The atlas is a render target: its lower mip
// levels are made by the driver (auto mip-map) or not at all, and on GHM's PC they are not right - a read of them gave a
// random, or the same strongly tilted, normal for a whole stain. The read is no longer filtered by mip level: the detail
// fades out instead before a pixel spans more than about two of its texels (caz_weight), where it would alias
float4 caz_detail(float2 guv, float2 gdx, float2 gdy)
{
	float4 t = tex2Dlod(MatT, float4(CAZ_ORG / float2(CAZ_AW, CAZ_AH) + frac(guv / CAZ_BLOOD_PER) * (CAZ_SIZE / float2(CAZ_AW, CAZ_AH)), 0, 0));
	return float4(clamp(t.x * 2.5, 0.0, 2.5), t.y, clamp(t.zw * 2.0 - 1.0, -1.0, 1.0));
}

// how strongly it shows: the body of the liquid (the hook's smoothstep(.04, .45, depth mm) x (1 - .6 clot)), faded out with
// the footprint (texels of the tile per pixel: full up to 0.8, gone at 2 - his texel is 1.35 mm, so it shows within about
// a metre or two of the eye; was 3 .. 12 with the mip levels)
float caz_weight(float h, float clot, float2 gdx, float2 gdy)
{
	float foot = max(length(gdx), length(gdy)) * (CAZ_SIZE / CAZ_BLOOD_PER);
	return smoothstep(0.04, 0.45, h) * (1.0 - 0.6 * saturate(clot)) * (1.0 - smoothstep(0.8, 2.0, foot));
}

// the slope it adds to the normal (along the patch axes): n.xy / max(n.z, .25) x 4.5, at most .7 (1.26.13, GHM: "very thick
// normal" - the hook's x 3 / .5 read as a flat sheet on GMod's floors), scaled with the film relief setting (1.6 = 1)
float2 caz_slope(float4 d, float wgt)
{
	float2 sl = d.zw / max(sqrt(saturate(1.0 - dot(d.zw, d.zw))), 0.25) * (4.5 * wgt * min(ghmpb_ndepth() / 1.6, 2.0));
	return sl * min(1.0, 0.7 / max(length(sl), 1e-5));
}

// the oxygen shift from his albedo (the hook: oxy += (lum - .164) x 4 x body; lum = ratio x his mean .164)
float caz_oxy(float oxy, float4 d, float wgt) { return saturate(oxy + (d.x - 1.0) * 0.656 * wgt); }
