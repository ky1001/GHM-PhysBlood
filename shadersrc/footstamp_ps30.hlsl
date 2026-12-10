// =====================================================================================
// GHM PhysBlood 2.1.0: Procedural foot-sole, creature-paw & ragdoll-drag dent/smudge stamper (footstamp_ps30).
// Reads s0 = State, s1 = DentPrev, s2 = Aux and writes updated s.dent (ping-ponged).
//   - Inside shoe sole / boot lugs: negative dentH (sunken tread relief proportional to blood thickness)
//   - Outer perimeter ring (1.0 < d/R < 1.32): positive dentH (+0.30..+0.36 raised displaced fluid ridge)
//   - Sliding / pivoting / dragging: directional (smudgeX, smudgeY) shear aligned with slide velocity
//   - Ragdoll limb drag (C3.y > 0.5): smooth sunken furrow + raised side banks + directional smear vector
//
// Vertex shader: clip_vs30 (t0 = patch uv, t1 = worldPos, t2 = patchNormal)
// Constants:
//   C0 = (stampPos.xyz, radiusU)
//   C1 = (dir.xyz, sideOrShape)    [-1/+1 human L/R boot, +-4..+-7 creature shapes 0..3, 0 drag]
//   C2 = (slideVel.xyz, weight)    [slideVel in u/s (or drag segment for isDrag=1), weight 0.6..1.5]
//   C3 = (seed, isDrag, 0, 0)
// =====================================================================================
#include "ghmpb_common.h"

sampler State    : register(s0);
sampler DentPrev : register(s1);
sampler Aux      : register(s2);

float4 C0 : register(c0);
float4 C1 : register(c1);
float4 C2 : register(c2);
float4 C3 : register(c3);

struct PS_INPUT
{
	float4 uv   : TEXCOORD0;
	float4 wpos : TEXCOORD1;
	float4 wnrm : TEXCOORD2;
};

float sq(float x) { return x * x; }

float2 toPatchDir(float3 v, float3 T, float3 B)
{
	float3 Tn = normalize(T + 1e-7);
	float3 Bn = normalize(B + 1e-7);
	float2 d = float2(dot(v, Tn), dot(v, Bn));
	float l = length(d);
	return l > 1e-4 ? d / l : float2(0, 0);
}

float sdTaper(float2 p, float r1, float r2, float h)
{
	p.x = abs(p.x);
	float b = (r1 - r2) / h;
	float a = sqrt(saturate(1.0 - b * b));
	float k = dot(p, float2(-b, a));
	if (k < 0.0) return length(p) - r1;
	if (k > a * h) return length(p - float2(0.0, h)) - r2;
	return dot(p, float2(a, b)) - r1;
}

float4 main(PS_INPUT i) : COLOR
{
	float4 prev = tex2Dlod(DentPrev, float4(i.uv.xy, 0, 0));

	float3 P = i.wpos.xyz;
	float3 n = normalize(i.wnrm.xyz + 1e-6);
	float3 T = ddx(P);
	float3 B = ddy(P);

	float3 ip = C0.xyz;
	float R = max(C0.w, 0.15);
	float isDrag = C3.y;
	float3 slideW = C2.xyz;
	float weight = clamp(C2.w, 0.2, 1.8);
	float seed = C3.x;

	float3 d = P - ip;
	float z = dot(d, n);
	float3 dq = d - z * n;
	float reach = isDrag > 0.5 ? (R * 1.65 + length(slideW) + 0.5) : (R * 1.6 + 0.5);
	if (abs(z) > max(R * 1.5, 4.0) || dot(dq, dq) > reach * reach)
	{
		return prev;
	}

	float4 st = tex2Dlod(State, float4(i.uv.xy, 0, 0));
	float4 ax = tex2Dlod(Aux, float4(i.uv.xy, 0, 0));
	float h = max(st.x, 0.0);
	float s = max(st.y, 0.0);
	float cf = h > 1e-4 ? saturate(ax.x / h) : 1.0;

	// Only dent where wet or soft tacky blood actually exists on the patch
	float wetF = smoothstep(0.025, 0.28, h);
	if (wetF < 0.01) return prev;
	// Thick pools deform deeply and raise rims; thin wet films dent gently
	float thickF = smoothstep(0.14, 0.55, h);
	// Very stiff fully-clotted gel resists full indentation slightly less deeply
	float softF = lerp(1.0, 0.78, cf);

	float dentDelta = 0.0;
	float2 smDir = float2(0, 0);
	float smAmt = 0.0;

	if (isDrag > 0.5)
	{
		// Smooth ragdoll limb drag furrow + raised displaced side banks + directional smudge
		float3 segT = slideW - dot(slideW, n) * n;
		float L = length(segT);
		float3 sdir = L > 1e-3 ? segT / L : normalize(cross(n, float3(0.31, 0.57, 0.76)));
		float al = clamp(dot(dq, sdir), 0.0, L);
		float3 perp = dq - al * sdir;
		float dist = length(perp);
		float rn = dist / R;
		float3 side = normalize(cross(n, sdir + float3(1e-4, 2e-4, 3e-4)));
		float lat = dot(dq, side);

		float inMask = saturate(1.0 - rn * rn);
		float stri = 0.78 + 0.22 * sin(lat / R * 13.0 + seed * 11.0);
		dentDelta -= 0.68 * inMask * stri * weight * wetF * softF;

		// Raised displaced ridges pushed up along both sides of the dragged limb
		float rimBand = exp(-sq((rn - 1.08) / 0.16)) * smoothstep(0.75, 1.0, rn);
		dentDelta += 0.34 * rimBand * weight * thickF * softF;

		smDir = toPatchDir(-sdir, T, B);
		smAmt = inMask * saturate(weight) * wetF * 0.92;
	}
	else
	{
		// Shoe sole / boot lug / creature paw imprint + annular displaced rim + slide/pivot smudge
		float sideCode = C1.w;
		float variant = abs(sideCode);
		float3 fw = C1.xyz - dot(C1.xyz, n) * n;
		float fwL = length(fw);
		fw = fwL > 1e-4 ? fw / fwL : normalize(cross(n, float3(0.31, 0.57, 0.76)));
		float3 sd = cross(n, fw);
		float x = dot(dq, fw) / R;
		float y = dot(dq, sd) / R * (sideCode < 0.0 ? -1.0 : 1.0);

		float soleMask = 0.0;
		float lugDepth = 1.0;
		float rimDist = 2.0;

		if (variant > 3.5)
		{
			// Creature tracks: 0 pad, 1 claw stab, 2 three toes, 3 paw
			float shape = floor(variant - 4.0 + 0.5);
			float en = 1.0 + 0.10 * (ghmpb_vnoise(float2(x, y) * 5.0 + seed * 13.0) - 0.5);
			if (shape > 2.5)
			{
				float hw = 0.5 - 0.12 * (x + 0.3);
				float dMain = length(float2((x + 0.3) / 0.42, y / hw)) * en;
				float shp = 1.0 - smoothstep(0.84, 1.0, dMain);
				rimDist = dMain;
				[unroll] for (int t = 0; t < 4; t++)
				{
					float ang = (t - 1.5) * 0.55;
					float rr = (t == 1 || t == 2) ? 0.66 : 0.5;
					float2 tc = float2(0.1 + rr * cos(ang), rr * sin(ang) * 1.15);
					float dt2 = length(float2((x - tc.x) / 0.17, (y - tc.y) / 0.13)) * en;
					shp = max(shp, 1.0 - smoothstep(0.78, 1.0, dt2));
					rimDist = min(rimDist, dt2);
				}
				soleMask = shp;
			}
			else if (shape > 1.5)
			{
				float shp = 1.0 - smoothstep(0.14, 0.24, length(float2(x, y)) * en);
				rimDist = length(float2(x, y)) / 0.24 * en;
				[unroll] for (int t = 0; t < 4; t++)
				{
					float ang = (t == 0) ? 0.0 : ((t == 1) ? 0.62 : ((t == 2) ? -0.62 : 3.14159));
					float len = (t == 0) ? 0.9 : ((t == 3) ? 0.45 : 0.72);
					float2 td = float2(cos(ang), sin(ang));
					float tt = clamp(dot(float2(x, y), td), 0.0, len + 0.08);
					float dist = length(float2(x, y) - td * tt);
					float wdt = (tt > len ? 0.07 : 0.16 * (1.0 - 0.35 * tt / len)) * en;
					shp = max(shp, 1.0 - smoothstep(wdt * 0.6, wdt, dist));
					rimDist = min(rimDist, dist / max(wdt, 0.02));
				}
				soleMask = shp;
			}
			else if (shape > 0.5)
			{
				float sdC = sdTaper(float2(y, x + 0.15), 0.3, 0.03, 1.1) / en;
				soleMask = 1.0 - smoothstep(-0.04, 0.04, sdC);
				rimDist = 1.0 + sdC * 3.0;
			}
			else
			{
				float rr = length(float2(x, y)) * en;
				soleMask = 1.0 - smoothstep(0.80, 1.0, rr);
				rimDist = rr;
			}
			lugDepth = 0.85;
		}
		else
		{
			// Human boot / shoe sole SDF (matching stamp_ps30 kind=5)
			float en = 1.0 + 0.07 * (ghmpb_vnoise(float2(x, y) * 7.0 + seed * 13.0) - 0.5);
			float eF = length(float2((x - 0.36) / 0.62, (y - 0.03) / 0.37)) * en;
			float eH = length(float2((x + 0.66) / 0.32, (y + 0.01) / 0.255)) * en;
			float shank = saturate(1.0 - abs(x + 0.28) / 0.34) * saturate(1.0 - abs(y + 0.20) / 0.13);
			float soleF = 1.0 - smoothstep(0.84, 1.0, eF);
			float soleH = 1.0 - smoothstep(0.82, 1.0, eH);
			soleMask = max(max(soleF, soleH), smoothstep(0.0, 0.35, shank) * 0.75);
			rimDist = min(eF, eH);

			// Crisp boot lug tread relief: lugs press down deeply, grooves stay raised slightly
			float xs = x * R, ys = y * R;
			float chev = smoothstep(-0.25, 0.35, sin(xs * 5.2 + abs(ys) * 2.6 + seed * 6.0));
			float blocks = smoothstep(-0.30, 0.40, sin(xs * 6.0) * sin(ys * 6.0 + 1.3));
			float tread = lerp(chev, blocks, saturate((-0.25 - x) / 0.20));
			lugDepth = 0.34 + 0.66 * tread;
		}

		// Sunken boot/paw depression inside sole
		dentDelta -= lugDepth * soleMask * weight * wetF * softF * 0.82;

		// Raised displaced annular liquid rim pushed up around the perimeter (1.0 < dist/R < 1.32)
		float rimRing = exp(-sq((rimDist - 1.13) / 0.115)) * (1.0 - soleMask) * smoothstep(0.92, 1.05, rimDist);
		dentDelta += 0.34 * rimRing * weight * thickF * softF;

		// Directional shear/smudge vector when sliding, running, or pivoting in blood
		float3 slideT = slideW - dot(slideW, n) * n;
		float slideSp = length(slideT);
		if (slideSp > 6.0)
		{
			smDir = toPatchDir(slideT, T, B);
			smAmt = saturate((slideSp - 4.0) / 110.0) * max(soleMask, rimRing * 0.5) * wetF * 0.90;
		}
	}

	float dentOut = clamp(prev.r + dentDelta, -1.0, 1.0);
	float2 smOut = prev.gb * (1.0 - smAmt * 0.65) + smDir * smAmt;
	float sl = length(smOut);
	if (sl > 1.0) smOut /= sl;

	return float4(dentOut, smOut.x, smOut.y, prev.a);
}
