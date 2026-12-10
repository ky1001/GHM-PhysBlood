// =====================================================================================
// GHM PhysBlood 2.1.0: Enhanced two-pass world blood surface shader (surfbase_ps30 + surfcoat_ps30).
// Consumes precomputed dynamic fluid normals (s2 = s.nrm from fluidnrm_ps30) and per-patch interaction
// & porous soaking RT (s3 = s.dent from dent_ps30 / footstamp_ps30), eliminating PS3.0 register pressure
// and guaranteeing 100% white-leak-blob-free physically calibrated crimson optics on D3D9 & DX12 RTX!
//
// Pass 1 (surfbase_ps30):
//   s0 State  s1 FB (sharp scene)  s2 FluidNrm (s.nrm)  s3 Dent (s.dent)  s4 Aux  s5 FBBlur  s6 AccT  s7 MatT
//   - Optical body: footprint-modulated absorption path (thin crimson hollows / dark oxblood displaced rims)
//   - Snell's law meniscus refraction & directional sun/flashlight rim caustics using s.nrm.rg
//   - Two-flux crimson-to-oxblood & 4-band Kubelka-Munk optics with physical capped Fr (<= 1.0, NO mvS!)
//   - Surface-dependent porous outward capillary soaking rim (warm crimson -> oxidized amber, matte!)
//
// Pass 2 (surfcoat_ps30):
//   s0 State  s1 FB (Pass 1 output)  s2 FluidNrm (s.nrm)  s3 Dent (s.dent)  s4 Aux  s5 ProbeT  s6 FBBlur  s7 MatT
//   - Silky per-pixel dynamic fluid normals from s.nrm.rg (3x3 Sobel + concentric -div(v) ripples + footprint lugs + smudge grooves)
//   - Per-pixel physically calibrated roughness from s.nrm.a (glossy wet -> matte porous vs satin-glossy non-porous!)
//   - Meniscus rim glints strictly from s.nrm.b (true outer silhouettes & raised footprint rims ONLY!)
//   - Direct GGX specular (Sun, Flashlight, 4 Map Lamps) + luminance-clamped grazing-Fresnel SSR
// =====================================================================================

#define GHMPB_STATIC 0
#define GHMPB_WORLD 1

sampler State    : register(s0);
sampler FB       : register(s1);
sampler FluidNrm : register(s2);   // s.nrm:  (nx, ny, meniscus, rough [0 = void/blocked])
sampler Dent     : register(s3);   // s.dent: (dentH, smudgeX, smudgeY, soakWick)
sampler Aux      : register(s4);
sampler ProbeT   : register(s5);   // Pass 1: quarter-res FBBlur; Pass 2: reflection probe + lamp atlas
sampler AccT     : register(s6);   // Pass 1: accumulator (per-pixel oxy); Pass 2: quarter-res FBBlur
sampler MatT     : register(s7);

#include "ghmpb_shade.h"
#if GHMPB_CAZ
#include "ghmpb_caz.h"
#endif

struct PS_INPUT
{
	float4 t0   : TEXCOORD0;
	float4 t1   : TEXCOORD1;
	float4 t2   : TEXCOORD2;
	float4 t3   : TEXCOORD3;
	float4 wpos : TEXCOORD4;
	float4 eye  : TEXCOORD5;
	float4 vp0  : TEXCOORD6;
	float4 vp1  : TEXCOORD7;
	float4 vp2  : TEXCOORD8;
	float4 vp3  : TEXCOORD9;
	float2 vpos : VPOS;
};

static float gOxyF = 0.75;

float4 fetchFilmA(float2 uv, float tx, bool cubic, out float alt)
{
	float4 st = cubic ? ghmpb_cubic(State, uv, tx) : tex2Dlod(State, float4(uv, 0, 0));
	float4 ax = cubic ? ghmpb_cubic(Aux, uv, tx) : tex2Dlod(Aux, float4(uv, 0, 0));
	float nrmA = tex2Dlod(FluidNrm, float4(uv, 0, 0)).a;
	float mask = smoothstep(0.010, 0.030, nrmA);
	float h = max(st.x, 0.0);
	float s = max(st.y, 0.0);
	alt = saturate(ax.w / max(h + s, 1e-4));
#if GHMPB_SURF_PASS == 1
	float ow = (cubic ? ghmpb_cubic(AccT, uv, tx) : tex2Dlod(AccT, float4(uv, 0, 0))).w;
	gOxyF = saturate(ow / max(h + s, 1e-4));
#else
	gOxyF = saturate(SC1.x);
#endif
	return float4(h, s, h > 1e-4 ? saturate(ax.x / h) : 0.0, mask);
}

float4 fetchFilm(float2 uv, float tx, bool cubic)
{
	float a;
	return fetchFilmA(uv, tx, cubic, a);
}

#if GHMPB_SURF_PASS == 2
// 4-step luminance-clamped screen-space reflection over quarter-res FBBlur (prevents white-coat / bright-viewmodel glare blobs)
float3 ssr6(PS_INPUT i, float3 P, float3 R, float rough, out float conf)
{
	float3 acc = 0;
	float wsum = 0;
	[loop] for (int k = 0; k < 4; k++)
	{
		float d = 12.0 * exp2(1.41 * k);
		float dw = 0.35 + 0.42 * k;
		float4 Q = float4(P + R * d, 1.0);
		float4 c = float4(dot(Q, i.vp0), dot(Q, i.vp1), dot(Q, i.vp2), dot(Q, i.vp3));
		if (c.w > 1.0)
		{
			float2 ruv = c.xy / c.w * float2(0.5, -0.5) + 0.5 + 0.5 * SC0.xy;
			float2 e2 = min(ruv, 1.0 - ruv);
			float ew = saturate(min(e2.x, e2.y) * 11.0);
			float3 sLin = ghmpb_toLinear(tex2Dlod(AccT, float4(ruv, 0, 0)).rgb);
			// Clamp bright foreground highlights (white coats / bright sky) so SSR never paints a milky grey-white blob!
			float sLum = ghmpb_luma(sLin);
			sLin *= min(1.0, 0.85 / max(sLum, 1e-4));
			acc += sLin * ew * dw;
			wsum += ew * dw;
		}
	}
	conf = saturate(wsum / 3.92 * 1.15);
	return wsum > 1e-3 ? acc / wsum : float3(0, 0, 0);
}
#endif

float4 main(PS_INPUT i) : COLOR
{
	gEye = i.eye.xyz;
	float rem2 = SC2.w - 1024.0 * ghmpb_serumOn() - ghmpb_matId() * 32.0;
	gDbg = floor(rem2 / 4.0 + 0.01);
	float smoothMode = rem2 - gDbg * 4.0;

#if GHMPB_SURF_PASS == 2
	if (gDbg > 0.5 && (gDbg < 2.5 || gDbg > 3.5))
	{
		clip(-1.0);
		return float4(0, 0, 0, 0);
	}
#endif

	float tx = SC0.z;
	float2 uv0 = i.t0.xy;
	float3 P = i.wpos.xyz;
	float3 Ng = normalize(i.t3.xyz);
	float3 Tw = i.t1.xyz, Bw = i.t2.xyz;
	float3 Tu = normalize(Tw + 1e-7);
	float3 Bv = normalize(Bw + 1e-7);

	float2 uv = uv0;
	float3 Tw0 = i.t1.xyz, Bw0 = i.t2.xyz;
	float2 guv = float2(dot(P, Tw0) / max(dot(Tw0, Tw0), 1e-8), dot(P, Bw0) / max(dot(Bw0, Bw0), 1e-8));
#if GHMPB_CAZ
	float2 cazDx = ddx(guv), cazDy = ddy(guv);
#endif
	guv = frac(guv / 16.0) * 16.0;
	if (smoothMode > 1.5)
	{
		float2 qn = guv / tx * 0.45;
		uv += (float2(ghmpb_vnoise(qn), ghmpb_vnoise(qn + 37.1)) - 0.5) * tx * 1.6;
	}
	bool cubic = smoothMode > 0.5;
	float altF;
	float4 fm = fetchFilmA(uv, tx, cubic, altF);
	float oxyF = gOxyF;
	float h = fm.x, s = fm.y;

	// Sample precomputed dynamic fluid normal (s.nrm) & footprint/smudge/soaking RT (s.dent)
	float4 nrmS = tex2Dlod(FluidNrm, float4(uv, 0, 0));
	float4 dentS = tex2Dlod(Dent, float4(uv, 0, 0));
	float dentH = clamp(dentS.r, -1.0, 1.0);
	float soakWick = saturate(dentS.a);
	float meniscusMask = saturate(nrmS.b);
	float nrmRough = clamp(nrmS.a, 0.035, 0.94);

	// Surface porosity & dryRough from MatT row 4
	float4 m4 = ghmpb_mat(4.0, 0.0);
	float porosity = saturate(m4.x);

	float4 m2 = ghmpb_mat(2.0, 0.0);
	[branch] if (m2.z > 0.0)
	{
		float2 gp = guv / tx * m2.w;
		float gn;
		float grainKind = ghmpb_mat(3.0, 0.0).x;
		if (grainKind > 1.5) gn = ghmpb_vnoise(float2(gp.x * 2.2, gp.y * 0.35)) * 0.7 + ghmpb_vnoise(gp * 1.7 + 3.3) * 0.3;
		else if (grainKind > 0.5) { float2 gg; gn = 1.0 - smoothstep(0.0, 0.35, ghmpb_crack(gp, gg)); }
		else gn = 0.6 * ghmpb_vnoise(gp) + 0.4 * ghmpb_vnoise(gp * 2.3 + 7.1);
		float gm = lerp(lerp(1.0 - m2.z, 1.0 + m2.z, gn), 1.0, smoothstep(0.3, 1.2, h));
		h *= gm;
		s *= gm;
	}

#if GHMPB_CAZ
	float cazW = caz_weight(h, fm.z, cazDx, cazDy);
	float4 cazD = caz_detail(guv, cazDx, cazDy);
#if GHMPB_SURF_PASS == 2
	float2 cazSl = caz_slope(cazD, cazW) * 0.65;
#endif
#endif

	float amount = h + s * 0.4;
	float cov;
	if (cubic)
	{
		float aw = max(fwidth(amount) * 1.1, 2e-4);
		cov = smoothstep(0.004 - aw, 0.004 + aw, amount);
	}
	else
	{
		cov = smoothstep(0.0015, 0.03, amount);
	}
	cov *= fm.w;
	float fade = ghmpb_layerFade();
	float alive = cov * fade;

#if GHMPB_SURF_PASS == 1
	float halo = 0.0;
	[branch] if (m2.x > 0.0)
	{
		float r = tx * m2.y;
		float4 a = fetchFilm(uv + float2(r, r * 0.4), tx, false);
		float4 b = fetchFilm(uv - float2(r, r * 0.4), tx, false);
		float4 c = fetchFilm(uv + float2(-r * 0.4, r), tx, false);
		float4 d = fetchFilm(uv + float2(r * 0.4, -r), tx, false);
		float nearB = (a.x + a.y + b.x + b.y + c.x + c.y + d.x + d.y) * 0.25;
		halo = saturate(nearB * 5.0) * m2.x * fm.w * (1.0 - cov);
	}
	float soakVis = (porosity > 0.1) ? (soakWick * saturate(porosity * 1.35) * fm.w * (1.0 - cov) * fade) : 0.0;
	clip(max(max(alive, halo * fade), soakVis) - 0.002);
	float haloW = halo * fade * (1.0 - saturate(alive));
#else
	clip(alive - 0.002);
#endif

	// Reconstruct world-space dynamic fluid normal directly from precomputed s.nrm.rg!
	float2 nXY = clamp(nrmS.rg, -0.92, 0.92);
	float nZ = sqrt(saturate(1.0 - dot(nXY, nXY)));
	float3 Nfluid = normalize(Ng * nZ + Tu * nXY.x + Bv * nXY.y);
	float3 dNx = ddx(Nfluid), dNy = ddy(Nfluid);
	float nvarFluid = 0.25 * (dot(dNx, dNx) + dot(dNy, dNy));

	// Footprint / drag optical thickness modulation:
	// Sunken boot lugs (dentH < -0.05) thin optical depth -> reveals brighter crimson over floor;
	// Pushed-up displaced rims (dentH > 0.05) deepen optical depth -> dark oxblood ridge!
	float hDisp = h > 0.02 ? max(h + dentH * 0.65, 0.02) : h;

	float2 suv = (i.vpos + 0.5) * SC0.xy;
	float3 fbG = tex2Dlod(FB, float4(suv, 0, 0)).rgb;
#if GHMPB_SURF_PASS == 1
	float3 fb = ghmpb_toLinear(fbG);
#endif
	float3 albedo = SC18.rgb;

	GHMPB_Film f;
	f.h = hDisp; f.s = s; f.clot = fm.z; f.slope = Tu * (-nXY.x) + Bv * (-nXY.y);
	f.alt = altF;
#if GHMPB_CAZ && GHMPB_SURF_PASS == 1
	f.oxy = caz_oxy(oxyF, cazD, cazW);
#else
	f.oxy = oxyF;
#endif
	f.flowPos = guv * 3.0;
	f.crackPos = guv / tx * 0.35;
	f.serum = 0.0;
	f.froth = saturate(tex2Dlod(Aux, float4(uv, 0, 0)).z / max(h, 1e-3)) * saturate(ghmpb_frothAmt());
	float texPerPix = length(float2(ddx(uv.x), ddy(uv.x))) / tx + 1e-4;
	f.ring = saturate(length(float2(ddx(s), ddy(s))) / texPerPix / max(s, 0.03) * 0.9) * smoothstep(0.01, 0.06, s);
	f.flowUV = float2(0, 0);
	f.flowW = float3(0, 0, 0);
	f.flowSpeed = 0.0;

	GHMPB_Pre q;
	q.h = hDisp; q.s = s; q.cf = saturate(fm.z);
	q.hL = hDisp; q.sL = s;
	q.Nb = Ng;
	q.N0 = Nfluid;
	q.nvar = nvarFluid;

#if GHMPB_SURF_PASS == 1
	// =========================================================================
	// PASS 1: OPTICAL BODY, LIQUID-LENS REFRACTION, CAUSTICS & POROUS SOAKING
	// =========================================================================
	float3 col = fb;
	float dryP = saturate(q.cf * 0.70 + (s / max(h + s, 0.02)) * 0.65);

	[branch] if (alive > 0.002)
	{
		float fabric = ghmpb_fabric();
		float hL = q.hL, sL = q.sL, cf = q.cf;
		float3 Tt2 = normalize(cross(Ng, float3(0.57, 0.31, 0.76)));
		float3 Bt2 = cross(Ng, Tt2);
		float3 N = q.N0;
		float3 Nb = q.Nb;

		// Shrinkage cracks on dried non-porous crusts
		float sd = sL * 0.3;
		float4 m1 = ghmpb_mat(1.0, 0.0);
		float crackW = smoothstep(0.03, 0.25, sd) * saturate(1.0 - hL / 0.15) * (1.0 - fabric) * (1.0 - porosity * 0.85) * m1.x;
		float crack = 0.0;
		[branch] if (crackW > 0.0)
		{
			float2 gc;
			float cc = ghmpb_crack(f.crackPos, gc);
			crack = (1.0 - smoothstep(0.02, 0.09, cc)) * crackW;
			N = normalize(N + (Tt2 * gc.x + Bt2 * gc.y) * 0.24 * crack);
		}

		float nv = 0.6 * ghmpb_vnoise(f.crackPos * 0.9 + 11.0) + 0.4 * ghmpb_vnoise(f.crackPos * 3.1 + 5.0);
		float hOpt = hL * lerp(0.86, 1.14, nv);
#if GHMPB_POOL_V2
		hOpt *= ghmpb_pathF(saturate(dot(N, normalize(gEye - P))));
#endif
		float gel = smoothstep(0.35, 0.92, cf);
		[branch] if (gel > 0.0 && hL > 0.03)
		{
			float2 lp = f.crackPos * 0.45 + 3.3;
			float fibCell = 0.65 * ghmpb_vnoise(lp) + 0.35 * ghmpb_vnoise(f.crackPos * 1.85 + 9.1);
			float lw = gel * smoothstep(0.08, 0.55, hL);
			hOpt *= lerp(1.0, 0.65 + 0.70 * fibCell, lw);
		}

		float wv = max(ghmpb_poolLookAt(max(SC1.y, -hL)), 0.1);
		float wet = smoothstep(0.003, 0.03, hL * wv);
		float w3s = max(SC3.w, -wet);

		float3 fbS = ghmpb_toLinear(tex2Dlod(ProbeT, float4(suv, 0, 0)).rgb);
		float3 E = ghmpb_irradiance(fbS, albedo);

		// 1. Snell's law liquid-lens meniscus refraction driven by dynamic fluid normal s.nrm.rg
		float3 V = normalize(gEye - P);
		float3 camR = normalize(cross(V, abs(V.z) < 0.98 ? float3(0, 0, 1) : float3(0, 1, 0)));
		float3 camU = cross(camR, V);
		float3 nTilt = N - Nb;
		float2 lensGrad = float2(dot(nTilt, camR), -dot(nTilt, camU));
		float transWindow = wet * (1.0 - smoothstep(0.05, 0.24, hOpt)) * saturate(hL * 18.0);
		float2 refrOff = clamp(lensGrad * (0.011 * transWindow), -SC0.xy * 9.0, SC0.xy * 9.0);
		float2 suvRefr = clamp(suv + refrOff, SC0.xy * 0.5, 1.0 - SC0.xy * 0.5);
		float3 fbRefr = transWindow > 0.005 ? ghmpb_toLinear(tex2Dlod(FB, float4(suvRefr, 0, 0)).rgb) : fb;

		// 2. Directional sun + flashlight meniscus caustics focused under curved translucent rims
		float rimT = saturate(max((1.0 - dot(N, Nb)) * GHMPB_RIMK, meniscusMask * 0.85));
		float caustMask = transWindow * rimT * (1.0 - 0.75 * cf);
		[branch] if (caustMask > 0.01)
		{
			float3 Lsun = normalize(SC11.xyz);
			float sunFocus = pow(saturate(dot(N, Lsun)) * (1.0 - saturate(dot(Nb, Lsun)) * 0.65), 1.5);
			float3 Lfl;
			float3 flRad = ghmpb_flashlight(P, N, V, 0.25, Lfl);
			float flFocus = saturate(dot(N, Lfl)) * 0.65;
			float Esh0 = max(ghmpb_luma(ghmpb_shIrradiance(Nb, SC15, SC16, SC17)), 1e-3);
			float kShadow = clamp(ghmpb_luma(E) / Esh0, 0.0, 4.0);
			float3 caustLight = SC12.rgb * (SC11.w * kShadow * sunFocus * 0.55) + flRad * (flFocus * 0.45);
			float3 rubyPass = exp(-float3(1.1, 9.5, 13.5) * max(hOpt, 0.015));
			fbRefr += min(fbRefr / max(E, 1e-3), 0.95) * caustLight * rubyPass * caustMask;
		}

		float relW = saturate(sd * 4.0) * (1.0 - wet) * (1.0 - fabric * 0.7);
		float relief = 1.0;
		[branch] if (relW > 0.0)
		{
			float3 EshB = ghmpb_shIrradiance(Nb, SC15, SC16, SC17);
			relief = clamp(ghmpb_luma(ghmpb_shIrradiance(N, SC15, SC16, SC17)) / max(ghmpb_luma(EshB), 1e-3), 0.65, 1.5);
		}
		float fresh = wet * (1.0 - cf) * smoothstep(0.08, 0.6, hL) * (1.0 - ghmpb_frostAt(w3s));
		float foam = f.froth * fresh * 0.14;

		// Physical capped Fresnel coat energy conservation (ZERO mvS 8x leak blob!)
		float NoV = saturate(dot(N, V));
		float4 m0 = ghmpb_mat(0.0, 0.0);
		float soakF = m0.x * ghmpb_matFresh(m0.w);
		float dryC = (1.0 - exp(-sL * 6.0)) * (1.0 - 0.75 * crack);
		float wetSpec = wet * (1.0 - 0.55 * fabric * saturate(1.0 - hL / 0.5));
		float drySpec = (1.0 - wet) * dryC * (1.0 - 0.88 * max(soakF, porosity));
		float specW = wetSpec + drySpec;
		float F0s = lerp(GHMPB_F0_DRY, GHMPB_F0_WETC, wet);
		float3 R = reflect(-V, N);
		float ho = saturate(1.0 + 1.1 * dot(R, Ng));
		float frW = wet * (1.0 - cf);
		float rSEnv = min(ghmpb_reflScale() * (1.0 + 0.30 * ghmpb_freshShine() * frW), 1.0);

		GHMPB_Spec sp;
		sp.col = float3(0, 0, 0);
		sp.Fr = min(ghmpb_envBRDFApprox(F0s.xxx, nrmRough, NoV) * specW * ho * ho * rSEnv, 0.35);
		sp.env = float3(0, 0, 0);
		sp.N = N;
		sp.V = V;
		sp.dmul = lerp(1.0, relief, relW) * (1.0 - (GHMPB_RIMDARK + 0.02) * rimT * wet * (1.0 - 0.6 * cf)) * (1.0 + 1.5 * foam);
		sp.hOpt = hOpt;
		sp.crack = crack;
		sp.foam = foam;

		float hideK = smoothstep(0.02, 0.3, hDisp);
		col = ghmpb_filmDiffuse(lerp(fbRefr, E * albedo, hideK), E, f, q, sp, SC18.w, 1.0);
#if GHMPB_ARMA
		float w2a = max(SC2.w, -col.g);
		w2a = w2a - 1024.0 * floor(w2a / 1024.0 + 1e-4);
		float pairA = ghmpb_pairCodeAt(max(SC1.y, -col.r));
		[branch] if (floor(frac(w2a / 32.0) * 8.0 + 0.01) < 0.5 && pairA < 0.5)
		{
			float nvT = sqrt(1.0 - (1.0 - NoV * NoV) / 1.82);
			float hw = hL * ((1.0 / max(nvT, 0.2) + 1.137) / 2.137);
			float lEA = ghmpb_luma(ghmpb_toLinear(tex2Dlod(ProbeT, float4(suv, 0, 0)).rgb)) / 0.36;
			float3 EA = E * (lEA / (1.0 + 0.35 * lEA) / max(ghmpb_luma(E), 1e-4));
			float oxyA = saturate(saturate(f.oxy) * (1.0 - 0.85 * cf) + (nv - 0.5) * 0.2 * fresh);
			float3 kap = lerp(float3(3.6, 48.0, 74.0), float3(2.2, 42.0, 68.0), oxyA);
			float deepDecay = 0.22 + 0.78 * exp(-0.48 * min(hw, 5.0));
			float3 Rinf = lerp(float3(0.080, 0.0024, 0.0026), float3(0.180, 0.0046, 0.0048), oxyA) * deepDecay * (1.0 - exp(-kap * hw));
			float3 Tr = exp(-kap * (hL * (1.0 + 1.0 / max(nvT, 0.2))));
			float opq = smoothstep(0.03, 0.20, hw);
			float3 colA = (1.0 - sp.Fr) * (EA * (Rinf + Tr * (0.28 * opq)) * lerp(1.0, min(sp.dmul, 1.0), 0.72) + Tr * ((1.0 - opq) * fbRefr));
			col = lerp(col, colA, wet);
		}
#endif

		float chr = ghmpb_char() * (1.0 - wet * 0.8);
		if (chr > 0.01) col *= lerp(1.0, 0.18, saturate(chr));

		col = lerp(fb, col, saturate(alive));
	}

	// Surface-dependent outward porous capillary soaking rim (brighter warm-crimson -> oxidized-amber translucent stain, matte!)
	if (soakVis > 0.002)
	{
		float pairS = ghmpb_pairCodeAt(max(SC1.y, -soakVis));
		float poreTex = 0.76 + 0.36 * ghmpb_vnoise(guv / tx * 0.65 + 4.2);
		float sAmt = saturate(soakVis * poreTex);
		float3 soakTint = lerp(float3(0.55, 0.12, 0.07), float3(0.46, 0.17, 0.08), dryP);
		if (pairS >= 0.5)
		{
			// Alien / non-red blood soaking tint matches its own spectral absorption
			float4 twS = ghmpb_mixW(pairS, altF);
			float4 mWetS = ghmpb_muaWet4WZ(twS, 0.65, ghmpb_otherWet4(ghmpb_otherTypeAt(pairS, altF)));
			soakTint = clamp(ghmpb_bands(exp(-0.22 * mWetS)), 0.08, 0.75);
		}
		float3 soaked = fb * lerp(1.0, soakTint * 1.32, saturate(sAmt * 0.78));
		col = lerp(col, soaked, saturate(sAmt * (1.0 - saturate(alive))));
	}

	if (haloW > 0.001)
	{
		float haloType = ghmpb_mat(1.0, 0.4).w;
		float3 tint = haloType > 1.5 ? float3(0.96, 0.84, 0.68) : (haloType > 0.5 ? float3(1.0, 0.5, 0.55) : float3(0.72, 0.70, 0.68));
		col = lerp(col, fb * tint, haloW * (1.0 - saturate(soakVis)));
	}
	return float4(ghmpb_toSRGB(col), 1.0);

#else
	// =========================================================================
	// PASS 2: DYNAMIC FLUID NORMALS (s.nrm), TRUE MENISCUS GLINTS & TAMED SSR
	// =========================================================================
	float fabric = ghmpb_fabric();
	float cf = q.cf, hL = q.hL, sL = q.sL;
	float3 Tt2 = normalize(cross(Ng, float3(0.57, 0.31, 0.76)));
	float3 Bt2 = cross(Ng, Tt2);
	float3 N = q.N0;
	float3 Nb = q.Nb;

#if GHMPB_CAZ
	N = normalize(N + normalize(Tw0) * cazSl.x + normalize(Bw0) * cazSl.y);
#endif

	// Dried non-porous crust crack normals
	float sd = sL * 0.3;
	float4 m1 = ghmpb_mat(1.0, 0.0);
	float crackW = smoothstep(0.03, 0.25, sd) * saturate(1.0 - hL / 0.15) * (1.0 - fabric) * (1.0 - porosity * 0.85) * m1.x;
	float crack = 0.0;
	[branch] if (crackW > 0.0)
	{
		float2 gc;
		float cc = ghmpb_crack(f.crackPos, gc);
		crack = (1.0 - smoothstep(0.02, 0.09, cc)) * crackW;
		N = normalize(N + (Tt2 * gc.x + Bt2 * gc.y) * 0.24 * crack);
	}

	float wv = max(ghmpb_poolLookAt(max(SC1.y, -hL)), 0.1);
	float wet = smoothstep(0.003, 0.03, hL * wv);
	float w3s = max(SC3.w, -wet);
	float distEye = length(gEye - P);

	// Boiling / acid blister normals only when actively heated / dissolved
	float microFoam = 0.0;
	float bubBoil = max(ghmpb_boilAt(w3s), ghmpb_fizzAt(w3s)) * smoothstep(0.02, 0.15, h) * (1.0 - ghmpb_frostAt(w3s));
	[branch] if (bubBoil > 0.01)
	{
		float boilFizz = step(ghmpb_boilAt(w3s), ghmpb_fizzAt(w3s));
		float2 bg;
		float boilMask = ghmpb_bubble(f.crackPos * lerp(0.4, 0.7, boilFizz), SC0.w * lerp(1.1, 2.6, boilFizz), bg);
		N = normalize(N - (Tt2 * bg.x + Bt2 * bg.y) * (0.14 * bubBoil));
		microFoam += boilMask * bubBoil * 0.45;
	}

	// Coagulating fibrin micro-webbing & gel skin wrinkles
	float fibrinBand = smoothstep(0.25, 0.65, cf) * (1.0 - smoothstep(0.82, 0.98, cf)) * wet;
	float gel = smoothstep(0.55, 0.95, cf);
	[branch] if ((gel > 0.0 || fibrinBand > 0.0) && hL > 0.035)
	{
		float2 wg = ghmpb_vnoise_grad(f.crackPos * 1.3) + 0.5 * ghmpb_vnoise_grad(f.crackPos * 2.9 + 7.0);
		float2 fg = ghmpb_vnoise_grad(float2(f.crackPos.x * 5.2, f.crackPos.y * 1.4) + 19.3);
		float lw = gel * smoothstep(0.12, 0.6, hL);
		float2 lg = ghmpb_vnoise_grad(f.crackPos * 0.45 + 3.3);
		float wa = 0.028 * gel * saturate(hL / 0.3);
		float fa = 0.018 * fibrinBand * saturate((220.0 - distEye) / 130.0);
		N = normalize(N - Tt2 * (wg.x * wa + lg.x * 0.045 * lw + fg.x * fa) - Bt2 * (wg.y * wa + lg.y * 0.045 * lw + fg.y * fa));
	}

	// Per-pixel lighting & physically calibrated roughness directly from s.nrm.a
	float3 fbS = ghmpb_toLinear(tex2Dlod(AccT, float4(suv, max(0.0, -N.x * 0.0), 0)).rgb);
	float3 E = ghmpb_irradiance(fbS, albedo);
	float envOcc = saturate(ghmpb_luma(fbS) * 6.0 + 0.05);

	float3 V = normalize(gEye - P);
	float NoV = saturate(dot(N, V));
	float Esh = ghmpb_luma(ghmpb_shIrradiance(Nb, SC15, SC16, SC17));
	// Cap k at 2.0 so bright adjacent surfaces in quarter-res FBBlur (e.g. white lab coats/walls) never amplify sun spec into a white blob
	float k = clamp(ghmpb_luma(E) / max(Esh, 1e-3), 0.0, 2.0);
	k /= 1.0 + 95.0 * q.nvar;

	float4 m0 = ghmpb_mat(0.0, 0.0);
	float soakF = m0.x * ghmpb_matFresh(m0.w);
	float dryC = (1.0 - exp(-sL * 6.0)) * (1.0 - 0.75 * crack);
	float wetSpec = wet * (1.0 - 0.55 * fabric * saturate(1.0 - hL / 0.5));
	// Porous surfaces suppress dried specular (matte!), non-porous keep satin-glossy crust sheen!
	float drySpec = (1.0 - wet) * dryC * (1.0 - 0.88 * max(soakF, porosity));
	float specW = wetSpec + drySpec;
	float F0s = lerp(GHMPB_F0_DRY, min(GHMPB_F0_WETC, 0.036), wet);

	// Base roughness comes straight from fluidnrm_ps30 (s.nrm.a), modulated by frost/char/foam + tight specular AA
	// (capped at 0.010 so leaking-pool normal curvature never inflates wet liquid roughness to 0.63 chalky white lobes!)
	float rough = nrmRough;
	float w3r = max(SC3.w, -NoV);
	rough = lerp(rough, 0.035, ghmpb_frostAt(w3r) * wet * 0.85);
	rough = lerp(rough, 0.78, ghmpb_char() * (1.0 - wet));
	rough = lerp(rough, 0.38, saturate(microFoam * 1.2));
	rough = saturate(rough);
	float3 dnn = abs(ddx(N)) + abs(ddy(N));
	float a2 = rough * rough * rough * rough + min(1.0 * q.nvar + 0.06 * dot(dnn, dnn), 0.010);
	rough = max(sqrt(sqrt(a2)), 0.036);
	float roughSubSheen = saturate(rough * 1.85 + 0.09);

	float3 Lf;
	float3 flash = ghmpb_flashlight(P, N, V, rough, Lf);
	float3 spec = (microFoam * 0.045 / max(specW, 0.05)) * float3(1.0, 0.62, 0.60) * E;

	// Direct GGX: Sun + Flashlight (tightly capped so leaking pools stay rich crimson with crisp wet highlights, ZERO white disc!)
	[loop] for (int li = 0; li < 2; li++)
	{
		float3 L = normalize(li == 0 ? SC11.xyz : Lf);
		float3 rad = li == 0 ? SC12.rgb * (SC11.w * k) : flash;
		float rl = li == 0 ? rough : saturate(rough + 0.07);
		float3 s1 = ghmpb_specGGX(N, V, L, rad, F0s.xxx, rl);
		float3 s2 = ghmpb_specGGX(N, V, L, rad, (F0s * 0.16).xxx, roughSubSheen) * (0.22 + 0.45 * fibrinBand);
		spec += min(s1 + s2, li == 0 ? 1.85 : 1.15);
	}

	// Direct GGX: up to 4 local map lamps / projected lights / dynamic lights
	[loop] for (int lt = 0; lt < 4; lt++)
	{
		float ly0 = 1.0 + lt;
		float4 lb = ghmpb_pt(385.0, ly0);
		float ltype = floor(lb.w * 255.0 + 0.5);
		[branch] if (ltype > 0.5)
		{
			float4 la = ghmpb_pt(384.0, ly0), lc = ghmpb_pt(386.0, ly0), ld = ghmpb_pt(387.0, ly0);
			float3 Ldv = ghmpb_ptPos(la, lb.xy) - P;
			float ldist = length(Ldv);
			float3 Ll = Ldv / max(ldist, 1e-3);
			float lwin = saturate(1.0 - ldist / max(floor(lb.z * 255.0 + 0.5) * 64.0, 1.0));
			float cosO = ld.w;
			float lspot = ltype > 1.5 ? smoothstep(cosO, cosO + (1.0 - cosO) * 0.3 + 1e-3, dot(-Ll, normalize(ld.xyz * 2.0 - 1.0))) : 1.0;
			float3 lrad = lc.rgb * (exp2(lc.w * 24.0 - 4.0) / max(ldist * ldist, 16.0) * lwin * lwin * lspot * (ltype > 2.5 ? 1.0 : k));
			float rl = ltype > 2.5 ? saturate(rough + 0.07) : rough;
			spec += min(ghmpb_specGGX(N, V, Ll, lrad, F0s.xxx, rl), 4.2);
		}
	}

	// Meniscus rim glints STRICTLY from s.nrm.b (true outer silhouette & raised footprint rims ONLY!)
	float nxyLen = length(nXY);
	float rimG = wet * meniscusMask * saturate(nxyLen * 6.0) * (1.0 - cf);
	[branch] if (rimG > 0.01)
	{
		float3 rimDir = (Tu * nXY.x + Bv * nXY.y) / max(nxyLen, 1e-4);
		float3 Nr = normalize(Nb * 0.62 + rimDir * 0.78);
		float3 Lr;
		float3 fr = ghmpb_flashlight(P, Nr, V, 0.11, Lr);
		float3 rimS = min(ghmpb_specGGX(Nr, V, Lr, fr, F0s.xxx, 0.11), 1.4);
		rimS += min(ghmpb_specGGX(Nr, V, normalize(SC11.xyz), SC12.rgb * (SC11.w * k), F0s.xxx, 0.11), 1.4);
		[loop] for (int lr = 0; lr < 4; lr++)
		{
			float4 rb = ghmpb_pt(385.0, 1.0 + lr);
			float rtype = floor(rb.w * 255.0 + 0.5);
			[branch] if (rtype > 0.5)
			{
				float4 ra = ghmpb_pt(384.0, 1.0 + lr), rc = ghmpb_pt(386.0, 1.0 + lr), rd4 = ghmpb_pt(387.0, 1.0 + lr);
				float3 Rdv = ghmpb_ptPos(ra, rb.xy) - P;
				float rdist = length(Rdv);
				float3 Rl = Rdv / max(rdist, 1e-3);
				float rwin = saturate(1.0 - rdist / max(floor(rb.z * 255.0 + 0.5) * 64.0, 1.0));
				float rspot = rtype > 1.5 ? smoothstep(rd4.w, rd4.w + (1.0 - rd4.w) * 0.3 + 1e-3, dot(-Rl, normalize(rd4.xyz * 2.0 - 1.0))) : 1.0;
				float3 rrad = rc.rgb * (exp2(rc.w * 24.0 - 4.0) / max(rdist * rdist, 16.0) * rwin * rwin * rspot * (rtype > 2.5 ? 1.0 : k));
				rimS += min(ghmpb_specGGX(Nr, V, Rl, rrad, F0s.xxx, 0.11), 1.4);
			}
		}
		spec += rimS * rimG * 0.85;
	}

	// Frost / ice facet glints
	float w3f = max(SC3.w, -spec.x);
	float spark = ghmpb_mat(1.0, 0.3).y;
	[branch] if (max(spark, ghmpb_frostAt(w3f)) > 0.0)
	{
		float2 gc = floor(f.crackPos * 2.5);
		float gh = ghmpb_hash12(gc);
		float cell = step(0.93, gh) * max(spark * saturate(1.0 - hL / 0.15), ghmpb_frostAt(w3f) * 0.8);
		float3 Nj = normalize(N + (float3(ghmpb_hash12(gc + 3.7), ghmpb_hash12(gc + 8.1), 0.5) - 0.5) * 0.9);
		bool sun = ghmpb_luma(SC12.rgb * SC11.w) > ghmpb_luma(SC3.rgb) * 0.5;
		float3 Ls = normalize(sun ? SC11.xyz : SC2.xyz);
		float gs = pow(saturate(dot(Nj, normalize(Ls + V))), sun ? 2400.0 : 900.0) * saturate(dot(Nj, Ls)) * 40.0;
		spec += min((sun ? SC12.rgb * SC11.w : SC3.rgb * 0.5) * (gs * k * cell), 2.0);
	}

	// White-leak-blob-free highlight & environment reflection scaling (ZERO mvS, physical shoulder compression!)
	float frW = wet * (1.0 - cf);
	float rSHi = min(ghmpb_reflScale() * (1.0 + 0.55 * ghmpb_freshShine() * frW), 1.15);
#if GHMPB_SHARP
	float rSh = min(ghmpb_sharpScale(frW), 1.20);
	rSHi = max(rSHi, rSh);
#endif
	spec = min(spec * specW * rSHi, 1.35);

	float rSEnv = min(ghmpb_reflScale() * (1.0 + 0.25 * ghmpb_freshShine() * frW), 0.72);
#if GHMPB_SHARP
	float kS = min(max(rSh / max(rSEnv, 1e-4), 1.0), 1.25);
#endif
	float3 R = reflect(-V, N);
	float3 envC = ghmpb_probeEnv(P, R, rough);
	envC *= ghmpb_pt(385.0, 0.0).w > 0.5 ? 1.0 : envOcc;
	envC = max(envC, ghmpb_shIrradiance(R, SC15, SC16, SC17) * k * GHMPB_INV_PI);
	// Clamp probe sky glare so looking down at a fresh pool outdoors stays rich crimson
	float envLum = ghmpb_luma(envC);
	envC *= min(1.0, 0.70 / max(envLum, 1e-4));

	float ho = saturate(1.0 + 1.1 * dot(R, Ng));
	float3 Fr = min(ghmpb_envBRDFApprox(F0s.xxx, rough, NoV) * specW * ho * ho * rSEnv, 0.14);

	float roughR = lerp(rough, 0.14, gel);
	float3 Rr = reflect(-V, normalize(Ng + (N - Ng) * 0.42));
	float reflConf;
	float3 reflIn = ssr6(i, P, Rr, roughR, reflConf);
	// Grazing-Fresnel SSR weight: looking straight down reflects cleanly at ~3% physical Fresnel instead of white veil!
	float grazingF = pow(1.0 - NoV, 3.0);
	reflConf *= saturate(1.0 - 1.75 * dot(Rr, Ng)) * lerp(0.06, 0.85, grazingF);
	reflConf *= ghmpb_pt(385.0, 0.0).w > 0.5 ? 0.35 : 1.0;

#if GHMPB_SHARP
	float3 coatSpec = spec + envC * Fr + Fr * (reflIn * kS - envC) * reflConf;
#else
	float3 coatSpec = spec + envC * Fr + Fr * (reflIn - envC) * reflConf;
#endif
	// Soft physical highlight shoulder: preserves razor-sharp wet glints without ever blowing a pool out to solid white!
	coatSpec = max(coatSpec, 0.0);
	coatSpec = coatSpec / (1.0 + coatSpec * 1.15);

	if (gDbg > 2.5 && gDbg < 3.5)
	{
		return float4(ghmpb_toSRGB(coatSpec), 1.0);
	}

	float3 col = ghmpb_toLinear(tex2Dlod(FB, float4(suv, 0.0, max(0.0, -coatSpec.x))).rgb);
	float aSat = saturate(alive);
	col = col + coatSpec * aSat;
	return float4(ghmpb_toSRGB(col), 1.0);
#endif
}
