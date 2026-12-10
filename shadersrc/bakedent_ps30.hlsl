// =====================================================================================
// GHM PhysBlood 2.1.0: Bakes frozen live s.dent (RGBA16F) into compact aftermath aftDent (RGBA8).
// Preserves frozen coagulated footprints, directional smudges, and porous capillary soaking rims!
//   R = dentH * 0.5 + 0.5    (0.5 = flat, 0 = -1mm lug dent, 1 = +1mm displaced rim)
//   G = smudgeX * 0.5 + 0.5
//   B = smudgeY * 0.5 + 0.5
//   A = soakWick             (0..1 porous outward soaking halo)
//
// s0 = live Dent (RGBA16F)
// s1 = Old aftDent copy (RGBA8, when merging into an existing aftermath patch)
// C0 = (hasOld, 0, 0, 0)
// =====================================================================================
sampler Dent    : register(s0);
sampler OldDent : register(s1);
float4 C0 : register(c0);

struct PS_INPUT
{
	float4 t0 : TEXCOORD0;
};

float4 main(PS_INPUT i) : COLOR
{
	float2 uv = i.t0.xy;
	float4 dn = tex2Dlod(Dent, float4(uv, 0, 0));
	float dentH = clamp(dn.r, -1.0, 1.0);
	float2 sm = clamp(dn.gb, -1.0, 1.0);
	float soak = saturate(dn.a);

	if (C0.x > 0.5)
	{
		float4 o = tex2Dlod(OldDent, float4(uv, 0, 0));
		float oDent = o.r * 2.0 - 1.0;
		float2 oSm = o.gb * 2.0 - 1.0;
		dentH = clamp(oDent + dentH, -1.0, 1.0);
		sm = clamp(oSm + sm, -1.0, 1.0);
		soak = max(o.a, soak);
	}

	return float4(saturate(dentH * 0.5 + 0.5), saturate(sm.x * 0.5 + 0.5), saturate(sm.y * 0.5 + 0.5), soak);
}
