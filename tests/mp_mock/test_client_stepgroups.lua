-- 1.26.13: the world squares step group by group. Squares joined by blood (and the squares next to them) form a group; a
-- group no new blood has reached for a while steps less often with a longer step (1 in 2 after 12 s, 1 in 3 after 30 s, 1 in 4
-- after a minute, 1 in 6 after two), never longer than 0.15 s; a group's squares share one step count (client, mocked GMod)
local M = dofile("gmod.lua")
_G.SERVER, _G.CLIENT = false, true
local fails = 0
local function check(cond, msg) if cond then print("ok   " .. msg) else fails = fails + 1 print("FAIL " .. msg) end end
M.Load({ "sh_shaderver.lua", "sh_config.lua", "sh_anatomy.lua" })
local G = GHMPB
function FrameNumber() return 1 end
function LocalPlayer() return NULL end
function GetConVarNumber() return 600 end
_G.render = { GetViewSetup = function() return { fov = 90 } end, PushRenderTarget = function() end, PopRenderTarget = function() end,
	SetRenderTargetEx = function() end, SetMaterial = function() end, Clear = function() end }
_G.mesh = { Position = function() end, TexCoord = function() end, AdvanceVertex = function() end, Begin = function() end, End = function() end }
function Matrix() return { SetUnpacked = function() end } end
_G.util.PointContents = function() return 0 end
local counted = {}
G.Prof = { Count = function(k, n) counted[k] = (counted[k] or 0) + (n or 1) end, Lap = function() return 0 end }
G.Budget = { PatchRes = function() return 256 end, AftRes = function() return 256 end, Caps = function() return { patches = 999, aft = 999 } end }
M.Load({ "cl_gpu.lua", "cl_lighting.lua", "cl_surfaces.lua" })
local S = G.Surfaces
local GPU = G.GPU
local calls = {}
GPU.SimParams = function(mat, sf, size, dt, mask, voidFlag, ox, oy, hf, parity) calls[#calls + 1] = { p = mat.p, dt = dt, parity = parity, mask = mask } end
GPU.SetC = function() end
GPU.FullQuad = function() end
G.SoakRamp = G.SoakRamp or function() return 1 end
S.PlaneGravity = function() return 0, 0, -600 end
local P = S.PATCH_UNITS
local N, U, V = Vector(0, 0, 1), Vector(1, 0, 0), Vector(0, 1, 0)
local plane = "0,0,40,0"
local function Make(i, j, touched, blood)
	local origin = U * (i * P) + V * (j * P)
	local p = { key = plane .. "|" .. i .. "|" .. j, plane = plane, i = i, j = j, N = N, U = U, V = V, origin = origin,
		center = origin + U * (P * 0.5) + V * (P * 0.5), cur = 1, impacts = {}, touched = touched, wetUntil = blood and 1e9 or 0,
		hasBlood = blood, oxy = 0.75, btype = 0, surfName = "concrete", surf = G.Surface.concrete, surfKind = "concrete" }
	local sim = {}
	for k = 1, 2 do sim[k] = { p = p, SetTexture = function() end } end
	p.slot = { res = 256, sim = sim, st = { {}, {} }, ac = { {}, {} }, aux = { {}, {} }, ex = { {}, {} } }
	S.patches[p.key] = p
	return p
end
M.now = 1000
-- group A: a fresh pool (touched now) and its empty neighbour; group B: an old pool 40 s quiet, far away (i = 10)
local a = Make(0, 0, M.now, true)
local an = Make(1, 0, M.now - 500, false)
local b = Make(10, 0, M.now - 40, true)
local b2 = Make(10, 1, M.now - 200, true)
local dt = 1 / 45
local stepped = { [a] = 0, [an] = 0, [b] = 0, [b2] = 0 }
local dts, par = { [a] = {}, [b] = {} }, { [b] = {}, [b2] = {} }
for k = 1, 30 do
	calls = {}
	S.StepAll(dt, M.now)
	for _, c in ipairs(calls) do
		stepped[c.p] = stepped[c.p] + 1
		if dts[c.p] then table.insert(dts[c.p], c.dt) end
		if par[c.p] then table.insert(par[c.p], c.parity) end
	end
	M.now = M.now + dt
end
check(stepped[a] == 30, "fresh pool: every step (" .. stepped[a] .. " of 30)")
check(stepped[an] == 30, "its empty neighbour steps with it (" .. stepped[an] .. ")")
check(stepped[b] == 10 and stepped[b2] == 10, "pool quiet for 40 s (and the square joined to it): 1 step in 3 (" .. stepped[b] .. ", " .. stepped[b2] .. ")")
check(math.abs(dts[a][1] - dt) < 1e-9, "fresh pool: the normal step")
check(math.abs(dts[b][1] - 3 * dt) < 1e-6, string.format("quiet pool: a 3x longer step (%.4f s)", dts[b][1]))
local same, alt = true, true
for k = 1, #par[b] do
	if par[b][k] ~= par[b2][k] then same = false end
	if k > 1 and par[b][k] == par[b][k - 1] then alt = false end
end
check(same, "a group's squares share the step parity")
check(alt, "the parity alternates from one of the group's steps to the next")
check(counted["world texels stepped (M)"] and counted["world texels stepped (M)"] > 0, "texels stepped are counted for the governor")
-- 3 minutes quiet: 1 in 6, but never longer than 0.15 s (with a long frame step of 0.05 s: 1 in 3)
b.touched, b2.touched = M.now - 180, M.now - 180
stepped[b] = 0
local maxDt = 0
for k = 1, 36 do
	calls = {}
	S.StepAll(dt, M.now)
	for _, c in ipairs(calls) do if c.p == b then stepped[b] = stepped[b] + 1 maxDt = math.max(maxDt, c.dt) end end
	M.now = M.now + dt
end
check(stepped[b] == 6, "3 min quiet: 1 step in 6 (" .. stepped[b] .. " of 36)")
calls = {}
local n3 = 0
for k = 1, 12 do
	calls = {}
	S.StepAll(0.05, M.now)
	for _, c in ipairs(calls) do if c.p == b then n3 = n3 + 1 maxDt = math.max(maxDt, c.dt) end end
	M.now = M.now + 0.05
end
check(n3 == 4 and maxDt <= 0.15 + 1e-9, string.format("long frame steps: at most 0.15 s a step (%d steps, longest %.3f s)", n3, maxDt))
-- new blood in the quiet pool: back to every step at once
b.touched = M.now
local nb = 0
for k = 1, 5 do
	calls = {}
	S.StepAll(dt, M.now)
	for _, c in ipairs(calls) do if c.p == b then nb = nb + 1 end end
	M.now = M.now + dt
end
check(nb == 5, "new blood: every step again (" .. nb .. " of 5)")
-- joining: a fresh square next to a quiet one makes the whole group step every time
local c = Make(10, -1, M.now, true)
b.touched, b2.touched = M.now - 100, M.now - 100
local nb2 = 0
for k = 1, 6 do
	calls = {}
	S.StepAll(dt, M.now)
	for _, cc in ipairs(calls) do if cc.p == b2 then nb2 = nb2 + 1 end end
	M.now = M.now + dt
end
check(nb2 == 6, "a quiet square joined to fresh blood steps every time (" .. nb2 .. " of 6)")
print(fails == 0 and "ALL PASSED" or (fails .. " FAILED"))
