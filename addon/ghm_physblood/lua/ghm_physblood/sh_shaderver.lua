GHMPB = GHMPB or {}
GHMPB.ShaderPrefix = "ghmpbc02_"

-- GHM PhysBlood 2.0.1 (Arma-NextGen) shader manifest: verified byte sizes for cl_shadercheck.lua & G.NewShaders().
GHMPB.ShaderPack = {
	version = "2.0.1",
	notes = "PhysBlood 2.0.1: 512px reflection probe atlas fix, slope-safe pool levelling (no ramp seams), deep crimson-oxblood optics, indoor wet key specular, wall-run gravity & clean grout normals",
	url = "https://github.com/ky1001/GHM-PhysBlood/releases/latest",
	source = "https://github.com/ky1001/GHM-PhysBlood",
	page = "https://steamcommunity.com/profiles/76561198050670994/myworkshopfiles/?appid=4000",
	files = {
		bake_ps30 = 618, blit_ps30 = 178, bodyfilm_ps30 = 12036, bodystatic_ps30 = 11523,
		clip_vs30 = 243, copy_ps30 = 237, drop_ps30 = 2222, drop_vs30 = 661,
		dustaft_ps30 = 829, dustbody_ps30 = 3332, dustworld_ps30 = 3499, elem_ps30 = 1471,
		fbblur_ps30 = 746, force_ps30 = 1102, hole_ps30 = 2894, model_vs30 = 400,
		modeldust_vs30 = 400, peek_ps30 = 278, pforce_ps30 = 3965, probeblur_ps30 = 1019,
		probeenv_ps30 = 407, reduce_ps30 = 692, screen_ps30 = 3458, sim_ps30 = 9772,
		simbody_ps30 = 7923, simfloor_ps30 = 10113, stamp_ps30 = 9876, surface_ps30 = 14551,
		surfbase_ps30 = 10951, surfcoat_ps30 = 11656, surfstatic_ps30 = 14065, unwrap_vs30 = 323,
		world_vs30 = 419, worlddust_vs30 = 419,
	},
}
