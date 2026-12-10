// =====================================================================================
// GHM PhysBlood 2.1.0: Per-patch interaction, directional smudge & porous capillary soaking step (dent_ps30).
// Ping-pongs s.dent[1..2] (RGBA16F, 256x256):
//   R (dentH):   signed fluid height displacement (-1..+1 mm): sunken shoe lugs/furrows (-), raised displaced rims (+)
//   G (smudgeX): directional shear/smudge vector X (-1..+1) in patch tangent U
//   B (smudgeY): directional shear/smudge vector Y (-1..+1) in patch tangent V
//   A (soakWick): outward capillary soaking halo intensity (0..1) on porous surfaces only
//
// Samplers (screenspace_general, 4 tex):
//   s0 = State (h, s, mx, my)
//   s1 = Aux   (clotVol, -, froth, altVol)
//   s2 = DentPrev
//   s3 = Force (bedH_cm, curv, pinNoise, texelCm)
// Constants:
//   C0 = (1/res, dt, porosity, wickSpeed)
//   C1 = (soakRamp, time, patchOffU, patchOffV)
//   C2 = (isFloor, dryProgressHint, 0, 0)
// =====================================================================================
#include "ghmpb_common.h"

sampler State    : register(s0);
sampler Aux      : register(s1);
sampler DentPrev : register(s2);
sampler Force    : register(s3);

float4 C0 : register(c0);
float4 C1 : register(c1);
float4 C2 : register(c2);

struct PS_INPUT
{
	float4 t0 : TEXCOORD0;
};

float4 main(PS_INPUT i) : COLOR
{
	float2 uv = i.t0.xy;
	float tx = C0.x;
	float dt = clamp(C0.y, 0.0, 0.15);
	float porosity = saturate(C0.z);
	float wickSpeed = max(C0.w, 0.0);

	float4 fc = tex2Dlod(Force, float4(uv, 0, 0));
	if (fc.w <= 0.0) return float4(0, 0, 0, 0);

	float4 st = tex2Dlod(State, float4(uv, 0, 0));
	float4 ax = tex2Dlod(Aux, float4(uv, 0, 0));
	float4 dn = tex2Dlod(DentPrev, float4(uv, 0, 0));

	float h = max(st.x, 0.0);
	float s = max(st.y, 0.0);
	float tot = h + s;
	float cf = h > 1e-4 ? saturate(ax.x / h) : (s > 1e-3 ? 1.0 : 0.0);
	float dryP = saturate(cf * 0.70 + (s / max(tot, 0.02)) * 0.65);

	float2 lo = 0.5 * tx;
	float2 hi = 1.0 - 0.5 * tx;

	// 4 cardinal neighbors of DentPrev for Laplacian reflow & soaking
	float4 dnL = tex2Dlod(DentPrev, float4(clamp(uv - float2(tx, 0), lo, hi), 0, 0));
	float4 dnR = tex2Dlod(DentPrev, float4(clamp(uv + float2(tx, 0), lo, hi), 0, 0));
	float4 dnU = tex2Dlod(DentPrev, float4(clamp(uv - float2(0, tx), lo, hi), 0, 0));
	float4 dnD = tex2Dlod(DentPrev, float4(clamp(uv + float2(0, tx), lo, hi), 0, 0));

	// 1. Viscosity-scaled footprint dent healing + Laplacian liquid reflow
	//    Fresh liquid (cf < 0.15, h > 0.15 mm): heals in 1-2s as raised rims flow back into hollows.
	//    Coagulating / drying (cf = 0.35..1.0) or thin tacky film: lingers 30-180s and freezes permanent once dried!
	float thinTack = 1.0 - smoothstep(0.05, 0.18, h);
	float viscF = saturate(max(cf, thinTack * 0.62));
	float frozen = step(0.015, s) * (1.0 - step(0.015, h));

	float tauHeal = lerp(1.4, 150.0, pow(viscF, 1.55)) * lerp(0.82, 1.75, saturate(h / 1.5));
	float Dflow = 1.6 * (1.0 - cf) * (1.0 - cf) * smoothstep(0.08, 0.28, h);
	float diffK = min(Dflow * dt * 11.0, 0.44);

	float lapH = (dnL.r + dnR.r + dnU.r + dnD.r) * 0.25 - dn.r;
	float healMul = frozen > 0.5 ? 1.0 : exp(-dt / max(tauHeal, 0.2));
	float dentNew = (dn.r + lapH * diffK) * healMul;

	// 2. Directional smudge shear vector persistence (1.8s fresh liquid -> 60-240s thick/drying -> frozen when dry)
	float tauSmudge = lerp(1.8, 190.0, pow(viscF, 1.45)) * lerp(0.85, 1.5, saturate(h / 1.5));
	float smHeal = frozen > 0.5 ? 1.0 : exp(-dt / max(tauSmudge, 0.25));
	float2 lapSm = ((dnL.gb + dnR.gb + dnU.gb + dnD.gb) * 0.25 - dn.gb) * (diffK * 0.5);
	float2 smNew = (dn.gb + lapSm) * smHeal;

	// Cleanly decay stray displacement on bare dry ground where no blood exists
	if (tot < 0.008)
	{
		float clr = exp(-dt * 4.5);
		dentNew *= clr;
		smNew *= clr;
	}

	dentNew = clamp(dentNew, -1.0, 1.0);
	float smLen = length(smNew);
	if (smLen > 1.0) smNew /= smLen;

	// 3. Surface-dependent outward capillary soaking rim (soakWick in A)
	//    Non-porous surfaces (metal, glass, sealed/tile, rubber, ice): porosity = 0 -> soakWick = 0!
	//    Porous surfaces (concrete, wood, plaster, soil, brick, carpet, paper, sand, gravel):
	//    Isotropic 8-neighbor diffusion modulated by pore noise (Force.z) & drying progress,
	//    organically blooming 1.5-5.0 cm (5-16 texels) outward beyond the pool edge!
	float soakNew = 0.0;
	[branch] if (porosity > 0.05)
	{
		float dTL = tex2Dlod(DentPrev, float4(clamp(uv + float2(-tx, -tx), lo, hi), 0, 0)).a;
		float dTR = tex2Dlod(DentPrev, float4(clamp(uv + float2( tx, -tx), lo, hi), 0, 0)).a;
		float dBL = tex2Dlod(DentPrev, float4(clamp(uv + float2(-tx,  tx), lo, hi), 0, 0)).a;
		float dBR = tex2Dlod(DentPrev, float4(clamp(uv + float2( tx,  tx), lo, hi), 0, 0)).a;

		// Organic pore-scale capillary heterogeneity anchored in world/patch coords
		float2 gp = (uv + C1.zw) / tx;
		float poreN = 0.6 * ghmpb_vnoise(gp * 0.24 + 5.1) + 0.4 * ghmpb_vnoise(gp * 0.68 + 19.7);
		float pinMod = clamp(fc.z, 0.45, 2.0);
		float poreAtten = lerp(0.955, 1.018, poreN) * lerp(1.01, 0.96, saturate((pinMod - 0.5) / 1.5));

		// Natural steady-state equilibrium width ~1.5-5.0 cm (atten ~ 0.87..0.942 per texel)
		float attenC = clamp(lerp(0.865, 0.942, porosity) * poreAtten, 0.78, 0.958);
		float attenD = attenC * sqrt(attenC); // isotropic diagonal decay (no octagonal halo)

		float nbCard = max(max(dnL.a, dnR.a), max(dnU.a, dnD.a)) * attenC;
		float nbDiag = max(max(dTL, dTR), max(dBL, dBR)) * attenD;
		float target = max(nbCard, nbDiag);

		// Capillary drive accelerates as serum/blood ages and dries, modulated by soakRamp
		float ageDrive = 0.28 + 0.72 * saturate(max(dryP, C2.y));
		float ramp = saturate(C1.x);
		float rate = porosity * wickSpeed * (0.14 + 0.62 * ramp) * ageDrive * dt * 2.2;

		float seed = smoothstep(0.035, 0.085, tot);
		soakNew = max(dn.a, lerp(dn.a, target, saturate(rate)));
		soakNew = max(soakNew, seed);
		// Keep tiny floating noise from crawling forever across the entire patch
		if (soakNew < 0.012 && seed < 0.01) soakNew = 0.0;
		soakNew = saturate(soakNew);
	}

	return float4(dentNew, smNew.x, smNew.y, soakNew);
}
