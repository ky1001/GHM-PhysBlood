local G = GHMPB
G.Flesh = G.Flesh or {}
local FL = G.Flesh
local A = G.Anatomy
local U = G.U

FL.gibs = FL.gibs or {}
FL.vessels = FL.vessels or {}
FL.airways = FL.airways or {}
FL.craterWell = FL.craterWell or setmetatable({}, { __mode = "k" })
FL.stats = FL.stats or { severs = 0, stumps = 0, limbs = 0, clones = 0, vessels = 0, airways = 0, craters = 0 }

local REGION = { head = A.NECK, l_upperarm = A.UPPERARM, r_upperarm = A.UPPERARM, l_forearm = A.FOREARM, r_forearm = A.FOREARM,
	l_hand = A.HAND, r_hand = A.HAND, l_thigh = A.THIGH, r_thigh = A.THIGH, l_calf = A.CALF, r_calf = A.CALF,
	l_foot = A.FOOT, r_foot = A.FOOT }
local STRENGTH = { head = 1.6, l_upperarm = 1.3, r_upperarm = 1.3, l_forearm = 1.0, r_forearm = 1.0, l_hand = 0.6, r_hand = 0.6,
	l_thigh = 1.6, r_thigh = 1.6, l_calf = 1.1, r_calf = 1.1, l_foot = 0.7, r_foot = 0.7 }

function FL.Active() return GHMFL ~= nil end

local function Chain(ent, key)
	if GHMFL and GHMFL.Anatomy and GHMFL.Anatomy.Get then
		local ok, sk = pcall(GHMFL.Anatomy.Get, ent)
		if ok and sk and sk.chain and sk.chain[key] and #sk.chain[key] > 0 then return sk.chain[key] end
	end
	local region = REGION[key]
	if key == "head" then region = A.HEAD end
	local side = string.sub(key, 1, 2) == "l_" and -1 or (string.sub(key, 1, 2) == "r_" and 1 or 0)
	local sk = A.GetSkeleton(ent)
	if not sk or not region or not sk.regions[region] then return nil end
	local best, bestDepth
	for _, b in ipairs(sk.regions[region]) do
		if sk.bones[b].side == side then
			local dpt, p = 0, ent:GetBoneParent(b)
			while p and p >= 0 and dpt < 64 do dpt = dpt + 1 p = ent:GetBoneParent(p) end
			if not bestDepth or dpt < bestDepth then best, bestDepth = b, dpt end
		end
	end
	if not best then return nil end
	local out = { best }
	local function kids(b)
		for c = 0, (ent:GetBoneCount() or 0) - 1 do
			if ent:GetBoneParent(c) == b then out[#out + 1] = c kids(c) end
		end
	end
	kids(best)
	return out
end

local function OnSever(ent, key, gib)
	if not IsValid(ent) or not G.cv.enable:GetBool() or not G.cv.flesh:GetBool() then return end
	if G.BloodTypeOf(ent) == nil then return end
	FL.stats.severs = FL.stats.severs + 1
	local chain = Chain(ent, key)
	if not chain then return end
	local root = chain[1]
	local rm = ent:GetBoneMatrix(root)
	if not rm then return end
	local joint = rm:GetTranslation()
	local parent = ent:GetBoneParent(root)
	local pm = parent and parent >= 0 and ent:GetBoneMatrix(parent)
	local out
	if pm then out = joint - pm:GetTranslation() end
	if not out or out:LengthSqr() < 0.01 then
		local cm = chain[2] and ent:GetBoneMatrix(chain[2])
		out = cm and (cm:GetTranslation() - joint) or Vector(0, 0, 1)
	end
	out:Normalize()
	local S = (STRENGTH[key] or 1) * G.cv.fleshbleed:GetFloat()
	local region = REGION[key] or A.OTHER
	if pm and S > 0 then
		G.Wounds.Stump(ent, parent, joint, out, region, S, false)
		FL.stats.stumps = FL.stats.stumps + 1
	end
	if not IsValid(gib) then return end
	local t = G.BloodTypeOf(ent)
	gib.ghmpbType = t == nil and false or t
	FL.gibs[gib] = true
	if G.Entities.domains[ent] and G.Entities.Clone(ent, gib) then FL.stats.clones = FL.stats.clones + 1 end
	if G.Wounds.MoveEmitters then G.Wounds.MoveEmitters(ent, gib, chain) end
	if S > 0 then
		timer.Simple(0.05, function()
			if not IsValid(gib) then return end
			if not gib:GetBoneMatrix(root) then gib:SetupBones() end
			local gm = gib:GetBoneMatrix(root)
			if not gm then return end
			G.Wounds.Stump(gib, root, gm:GetTranslation(), -out, region, S * 0.6, true)
			FL.stats.limbs = FL.stats.limbs + 1
		end)
	end
	if G.Smear and G.Smear.state then G.Smear.state[gib] = nil end
	if U and U.RefreshCorpses then U.RefreshCorpses() end
end

hook.Add("GHMFL_ClientSever", "ghmpb_flesh", function(ent, key, gib)
	local ok, err = pcall(OnSever, ent, key, gib)
	if not ok then ErrorNoHalt("[GHMPB] GHM FLESH sever: " .. tostring(err) .. "\n") end
end)

function FL.IsGib(e) return IsValid(e) and (e.ghmflGib == true or FL.gibs[e] == true) end

-- (1.26.11) Visceral physiology & deep crater bridge to GHM FLESH 1.19+:
--   * Named severed arteries/veins (carotid, subclavian, brachial, aorta, femoral, vena cava) spawn pressure-coupled
--     PhysBlood arterial emitters + 3D streams modulated in real time by GHMFL's Windkessel pulse & tachycardia BPM.
--   * Punctured lungs & cut airways emit frothy oxygenated (oxy = 1.0) cough sprays that seed bubble rafts on floor pools.
--   * Deep cavernous craters well dark visceral blood from their lowest rim onto the body and floor below.
local function OnVesselHit(ev)
	if not ev or not IsValid(ev.ent) or not G.cv.enable:GetBool() or not G.cv.flesh:GetBool() then return false end
	local ent = ev.ent
	local bt = G.BloodTypeOf(ent)
	if bt == nil then return false end
	local W = G.Wounds
	if not W or not W.Body or not W.AddEmitter then return false end
	local b = W.Body(ent)
	if not b then return false end

	local bone = ev.bone or 0
	local wpos = ev.worldPos or ent:WorldSpaceCenter()
	local jdir = ev.jetDir or Vector(0, 0, 1)
	local lp, ln
	if U and U.BoneToLocal then lp, ln = U.BoneToLocal(ent, bone, wpos, jdir) end
	lp = lp or (ev.localPos or Vector(0, 0, 0))
	ln = ln or (ev.localDir or Vector(0, 0, 1))

	local now = CurTime()
	local scale = G.cv.fleshbleed:GetFloat() * (G.cv.bleed and G.cv.bleed:GetFloat() or 1)
	local artMul = math.max(G.cv.sArtery and G.cv.sArtery:GetFloat() or 1, 0.25)
	local mult = math.Clamp((ev.mult or 5.0) / 5.0, 0.5, 2.4)
	local bpm = 85
	if GHMFL and GHMFL.Physio and GHMFL.Physio.VitalsOf then
		local vb = GHMFL.Physio.VitalsOf(ent)
		if vb and vb > 10 then bpm = vb end
	end

	local isArt = ev.arterial ~= false
	local oxy = ev.aerated and 1.0 or (isArt and 0.98 or 0.48)
	local baseRate = (isArt and 3.8 or 1.9) * mult * scale * (isArt and artMul or 1)
	local baseJet = isArt and (U.RandRange(175, 310) * math.min(math.sqrt(artMul * mult), 1.65)) or nil

	local em = W.AddEmitter(b, {
		kind = isArt and "artery" or "weep",
		name = ev.id or "artery",
		bone = bone,
		lpos = lp,
		lnrm = ln,
		rate = baseRate,
		reservoir = (isArt and 95 or 48) * mult * scale,
		stop = now + (isArt and 36 or 22),
		surface = isArt and 0.18 or 0.52,
		radius = math.Clamp((ev.radiusCm or 0.38) * 0.95, 0.28, 0.65),
		pulseHz = bpm / 60,
		art = artMul,
		jet = baseJet,
		oxy = oxy,
	})

	FL.vessels[#FL.vessels + 1] = {
		ent = ent, btype = bt, bone = bone, lpos = lp, lnrm = ln,
		em = em, baseRate = baseRate, baseJet = baseJet,
		arterial = isArt, oxy = oxy, mult = mult,
		t0 = now, stop = now + (isArt and 24 or 12),
		streamKey = "ghmfl_v_" .. ent:EntIndex() .. "_" .. tostring(ev.idx or math.random(1, 99)),
	}
	if #FL.vessels > 32 then table.remove(FL.vessels, 1) end
	FL.stats.vessels = FL.stats.vessels + 1
	return true
end

local function OnAirwayHit(ev)
	if not ev or not IsValid(ev.ent) or not G.cv.enable:GetBool() or not G.cv.flesh:GetBool() then return end
	local ent = ev.ent
	local bt = G.BloodTypeOf(ent)
	if bt == nil then return end
	local pos = ev.worldPos or ent:WorldSpaceCenter()
	local dir = ev.dir or Vector(0, 0, 1)
	local bone = ev.bone or 0
	local lp, ln
	if U and U.BoneToLocal then lp, ln = U.BoneToLocal(ent, bone, pos, dir) end
	if G.Wounds and G.Wounds.Spray then
		G.Wounds.Spray({
			pos = pos + dir * 1.0, dir = (dir + Vector(0, 0, 0.22)):GetNormalized(),
			cone = 0.72, count = ev.cervical and 14 or 9, speedMin = 65, speedMax = 195,
			r0 = 0.58, spread = 0.9, owner = ent, oxy = 1.0, btype = bt, stretch = 1.35, spin = 12, mist = 0.9,
		}, 1.0)
	end
	FL.airways[#FL.airways + 1] = {
		ent = ent, btype = bt, bone = bone,
		lpos = lp or Vector(0, 0, 0), lnrm = ln or Vector(0, 0, 1),
		cervical = ev.cervical and true or false,
		nextCough = CurTime() + U.RandRange(0.7, 1.5),
		stop = CurTime() + 18,
	}
	if #FL.airways > 20 then table.remove(FL.airways, 1) end
	FL.stats.airways = FL.stats.airways + 1
end

local physioSubbed = false
local function EnsurePhysioBridge()
	if physioSubbed then return end
	local P = GHMFL and GHMFL.Physio
	if not P or not P.SubscribeVessel or not P.SubscribeAirway then return end
	physioSubbed = true
	P.SubscribeVessel("ghmpb_flesh", OnVesselHit)
	P.SubscribeAirway("ghmpb_flesh", OnAirwayHit)
end

-- Live anatomical bridge from GHM FLESH wounds (GHMFL_ClientWound / GHMFL_ClientBisect):
-- Drives pressurized arterial jets, 3D liquid streams, airway blood coughs, and deep-crater seepage.
local VESSEL_PARTS = {
	neck       = { id = "carotid",    arterial = true,  mult = 8.5, radiusCm = 0.45, chance = 0.72, airway = true, cervical = true },
	chest      = { id = "aorta",      arterial = true,  mult = 7.0, radiusCm = 0.42, chance = 0.48, airway = true, cervical = false },
	l_thigh    = { id = "femoral_l",  arterial = true,  mult = 7.2, radiusCm = 0.40, chance = 0.52 },
	r_thigh    = { id = "femoral_r",  arterial = true,  mult = 7.2, radiusCm = 0.40, chance = 0.52 },
	l_upperarm = { id = "brachial_l", arterial = true,  mult = 4.8, radiusCm = 0.34, chance = 0.38 },
	r_upperarm = { id = "brachial_r", arterial = true,  mult = 4.8, radiusCm = 0.34, chance = 0.38 },
	head       = { id = "temporal",   arterial = true,  mult = 5.5, radiusCm = 0.36, chance = 0.42 },
	abdomen    = { id = "mesenteric", arterial = false, mult = 6.2, radiusCm = 0.42, chance = 0.50 },
	pelvis     = { id = "iliac",      arterial = true,  mult = 5.6, radiusCm = 0.38, chance = 0.36 },
}

local function DownRimVec(nrm)
	local n = nrm or Vector(0, 0, 1)
	local d = Vector(0, 0, -1) - n * (-n.z)
	if d:LengthSqr() > 1e-4 then d:Normalize() return d end
	return Vector(0, 0, -1)
end

local function OnFleshWound(ent, wpos, wnrm, dir, bone, hitPart, kind, s, fatal, amount)
	if not IsValid(ent) or not G.cv.enable:GetBool() or not G.cv.flesh:GetBool() then return end
	if G.BloodTypeOf(ent) == nil then return end
	local K = GHMFL and GHMFL.K
	if not K then return end
	local pen = (kind == K.BULLET or kind == K.SLASH or kind == K.STAB or kind == K.BLAST)
	if not pen then return end
	local sev = math.Clamp((s or 1) * (fatal and 1.35 or 1.0), 0.4, 2.6)
	local rimPos = wpos + DownRimVec(wnrm or -dir) * (0.75 + 0.35 * sev)
	local vdef = hitPart and VESSEL_PARTS[hitPart]
	if vdef then
		local pChance = math.min(1.0, vdef.chance * (0.65 + 0.45 * sev) * (kind == K.SLASH and 1.35 or 1.0))
		if math.random() < pChance then
			local jdir = ((wnrm or -dir) * 0.72 + Vector(0, 0, 0.28) - (dir or vector_origin) * 0.18):GetNormalized()
			OnVesselHit({
				ent = ent,
				bone = bone or 0,
				worldPos = rimPos,
				jetDir = jdir,
				id = vdef.id,
				arterial = vdef.arterial,
				aerated = vdef.airway and math.random() < 0.45 or false,
				mult = vdef.mult * math.Clamp(0.65 + 0.35 * sev, 0.7, 1.8),
				radiusCm = vdef.radiusCm,
				idx = math.random(1, 999),
			})
		end
		if vdef.airway and not ent:IsRagdoll() and math.random() < (vdef.cervical and 0.65 or 0.38) * math.min(sev, 1.5) then
			OnAirwayHit({
				ent = ent,
				bone = bone or 0,
				worldPos = wpos,
				dir = wnrm or -dir,
				cervical = vdef.cervical,
			})
		end
	end
	-- Always anchor a subtle rim-adhering trickle to GHM FLESH's lower wound lip so blood streaks down from the wound edge
	local W = G.Wounds
	if W and W.Body and W.AddEmitter and U and U.BoneToLocal then
		local b = W.Body(ent)
		if b then
			local lp, ln = U.BoneToLocal(ent, bone or 0, rimPos, wnrm or -dir)
			if lp and ln then
				local scale = G.cv.fleshbleed:GetFloat() * (G.cv.bleed and G.cv.bleed:GetFloat() or 1)
				W.AddEmitter(b, {
					kind = "weep", bone = bone or 0, lpos = lp, lnrm = ln,
					rate = 0.85 * sev * scale, reservoir = 26 * sev * scale, stop = CurTime() + 42,
					surface = 0.72, radius = 0.26, oxy = 0.82,
				})
			end
		end
	end
end

hook.Add("GHMFL_ClientWound", "ghmpb_flesh_wound", function(ent, wpos, wnrm, dir, bone, hitPart, kind, s, fatal, amount)
	local ok, err = pcall(OnFleshWound, ent, wpos, wnrm, dir, bone, hitPart, kind, s, fatal, amount)
	if not ok then ErrorNoHalt("[GHMPB] GHM FLESH wound bridge: " .. tostring(err) .. "\n") end
end)

hook.Add("GHMFL_ClientBisect", "ghmpb_flesh_bisect", function(ent, gib, cWorld, nWorld, boneId)
	if not G.cv.enable:GetBool() or not G.cv.flesh:GetBool() then return end
	local ok, err = pcall(function()
		local n = (nWorld or Vector(0, 0, 1)):GetNormalized()
		if IsValid(ent) and G.BloodTypeOf(ent) ~= nil then
			G.Wounds.Stump(ent, boneId or 0, cWorld, -n, A.ABDOMEN, 1.8 * G.cv.fleshbleed:GetFloat(), false)
		end
		if IsValid(gib) and G.BloodTypeOf(ent) ~= nil then
			gib.ghmpbType = G.BloodTypeOf(ent)
			FL.gibs[gib] = true
			timer.Simple(0.04, function()
				if IsValid(gib) then
					G.Wounds.Stump(gib, boneId or 0, cWorld, n, A.PELVIS, 1.2 * G.cv.fleshbleed:GetFloat(), true)
				end
			end)
		end
	end)
	if not ok then ErrorNoHalt("[GHMPB] GHM FLESH bisect bridge: " .. tostring(err) .. "\n") end
end)

local wellTr = { mask = MASK_SOLID_BRUSHONLY, output = {} }
local nextWellScan = 0

function FL.Update()
	for e in pairs(FL.gibs) do if not IsValid(e) then FL.gibs[e] = nil end end
	if not FL.Active() or not G.cv.enable:GetBool() or not G.cv.flesh:GetBool() then return end
	EnsurePhysioBridge()

	local now = CurTime()
	local P = GHMFL and GHMFL.Physio

	-- 1. Modulate severed vessel emitters & 3D streams with live heart-rate / bleed severity (works natively with GHMFL NW2 bleed)
	for i = #FL.vessels, 1, -1 do
		local v = FL.vessels[i]
		local e = v.ent
		if not IsValid(e) and e and e.ghmflRagdoll and IsValid(e.ghmflRagdoll) then e = e.ghmflRagdoll v.ent = e end
		if not IsValid(e) or now > v.stop then
			table.remove(FL.vessels, i)
		else
			local age = now - v.t0
			local dead = e:IsRagdoll() and not G.LivingRagdoll(e)
			local press, bpm = 1.0, 96
			if P and P.VitalsOf then
				local vb, vp, vbf = P.VitalsOf(e)
				press = math.Clamp((vp or 1) * (0.45 + 0.55 * (vbf or 1)), 0.05, 1.2)
				if vb and vb > 5 then bpm = vb elseif vb and vb <= 0 then press = press * 0.12 end
			else
				local nwBleed = e.GetNW2Float and e:GetNW2Float("ghmfl_bleed", 0) or 0
				if dead then
					-- Post-mortem pressure decay: 6-9s of fading systolic spurts -> venous ooze
					press = math.Clamp(math.exp(-age / 4.2), 0.08, 1.0)
					bpm = math.max(30, 90 - age * 8)
				else
					local hpFrac = (e.Health and e.GetMaxHealth and e:GetMaxHealth() > 0) and math.Clamp(e:Health() / e:GetMaxHealth(), 0.05, 1) or 0.7
					-- Tachycardia rises as wounded NPC loses health / bleeds heavily
					bpm = math.Clamp(88 + (1 - hpFrac) * 65 + nwBleed * 10, 82, 165)
					press = math.Clamp((0.55 + 0.45 * hpFrac) * math.exp(-age / 24), 0.18, 1.15)
				end
			end
			if v.em then
				v.em.pulseHz = math.max(bpm, 25) / 60
				v.em.rate = v.baseRate * press
				if v.baseJet then v.em.jet = v.baseJet * (0.35 + 0.65 * press) end
			end
			if v.arterial and press > 0.20 and G.Streams and G.Streams.Feed and U and U.LocalToWorld then
				local pulse = (P and P.PulseOf) and P.PulseOf(e, now) or (math.max(0, math.sin(now * bpm / 60 * 6.283)) ^ 1.6)
				if pulse > 0.45 then
					G.Streams.Feed(v.streamKey, function()
						if not IsValid(e) then return nil end
						local wp, wn = U.LocalToWorld(e, v.bone, v.lpos, v.lnrm)
						if not wp or not wn then return nil end
						local sp = (110 + 185 * pulse) * press * math.min(v.mult, 1.8)
						return wp + wn * 0.4, wn * sp + e:GetVelocity()
					end, v.btype, e, math.Clamp(0.68 * v.mult * press, 0.38, 1.45), 0.10)
				end
			end
		end
	end

	-- 2. Frothy oxygenated cough bursts from punctured lungs / cut airways
	for i = #FL.airways, 1, -1 do
		local a = FL.airways[i]
		local e = a.ent
		if not IsValid(e) or now > a.stop then
			table.remove(FL.airways, i)
		elseif now >= a.nextCough then
			local alive = not (e:IsRagdoll() and not G.LivingRagdoll(e))
			if P and P.VitalsOf then
				local vb = P.VitalsOf(e)
				if vb and vb <= 0 then alive = false end
			end
			if not alive then
				table.remove(FL.airways, i)
			else
				a.nextCough = now + U.RandRange(0.9, 2.0)
				if U and U.LocalToWorld and G.Wounds and G.Wounds.Spray then
					local wp, wn = U.LocalToWorld(e, a.bone, a.lpos, a.lnrm)
					if wp and wn then
						G.Wounds.Spray({
							pos = wp + wn * 0.8, dir = (wn + Vector(0, 0, 0.18)):GetNormalized(),
							cone = 0.68, count = a.cervical and 9 or 6, speedMin = 50, speedMax = 155,
							r0 = 0.54, spread = 0.85, owner = e, oxy = 1.0, btype = a.btype, stretch = 1.25, spin = 10, mist = 0.7,
						}, 0.9)
					end
				end
			end
		end
	end

	-- 3. Deep cavernous GHMFL craters (fb.cr.patches) well rich visceral blood down the body & onto the floor
	if now >= nextWellScan and GHMFL and GHMFL.Bodies then
		nextWellScan = now + 0.25
		local eye = EyePos()
		for ent, fb in pairs(GHMFL.Bodies) do
			local patches = fb and fb.cr and fb.cr.patches
			if IsValid(ent) and fb.ent == ent and patches and #patches > 0 and ent:GetPos():DistToSqr(eye) < 1100 * 1100 then
				local bt = G.BloodTypeOf(ent)
				if bt ~= nil then
					local vel = ent:GetVelocity()
					local moving = vel:Length2DSqr() > 256
					for pi = 1, math.min(#patches, 8) do
						local p = patches[pi]
						if p and p.built and not p.dead and ((p.holes or 0) > 0 or #(p.wounds or {}) >= 1) then
							local nextT = FL.craterWell[p] or 0
							local age = now - (p.bakedAt or fb.touched or now)
							if age < 35 and now >= nextT then
								FL.craterWell[p] = now + U.RandRange(0.35, 0.85)
								local bm = p.ref and ent:GetBoneMatrix(p.ref)
								local wp = (bm and p.centre) and (bm * p.centre) or ent:WorldSpaceCenter()
								local wn = (wp - ent:WorldSpaceCenter())
								if wn:LengthSqr() > 1e-4 then wn:Normalize() else wn = Vector(0, 0, 1) end
								local dn = DownRimVec(wn)
								local rimLow = wp + dn * math.Clamp((p.r or 3) * 0.82, 1.4, 3.8)
								local isHole = (p.holes or 0) > 0
								if G.Entities and G.Entities.Impact then
									G.Entities.Impact(ent, rimLow, wn, dn * 50 + Vector(0, 0, -25), isHole and 0.42 or 0.30,
										isHole and 22 or 12, 1, 0, 1.85, 0.2, p.ref, { btype = bt, oxy = isHole and 0.56 or 0.72 })
								end
								if moving and G.Particles and G.Particles.Spawn then
									-- Wounded moving NPC sheds velocity-inheriting drips from every open crater
									G.Particles.Spawn({
										pos = rimLow, vel = vel * 0.85 + VectorRand() * 14 + Vector(0, 0, -25),
										r = U.RandRange(1.2, 2.0), owner = ent, oxy = 0.65, btype = bt,
										stretch = 1.45, spin = 6, ownerGrace = 0.15,
									})
								else
									wellTr.start = rimLow + Vector(0, 0, 2)
									wellTr.endpos = rimLow - Vector(0, 0, 48)
									util.TraceLine(wellTr)
									local r = wellTr.output
									if r and r.Hit and not r.StartSolid and G.Surfaces and G.Surfaces.Impact then
										G.Surfaces.Impact(r.HitPos, r.HitNormal, Vector(0, 0, -50), isHole and 0.9 or 0.65,
											isHole and 26 or 14, 1, 0, 1.05, 0.1, r, isHole and 0.54 or 0.68, bt)
										if G.Surfaces.WellWave then G.Surfaces.WellWave(r.HitPos, 0.35) end
										FL.stats.craters = FL.stats.craters + 1
									end
								end
							end
						end
					end
				end
			end
		end
	end
end

function FL.Clear()
	FL.gibs = {}
	FL.vessels = {}
	FL.airways = {}
end
