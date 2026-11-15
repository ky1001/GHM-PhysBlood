-- (1.26.12) thick pools (ghmpb_thick_pools): world patches get 1.8x the pinning thickness, bodies do not; the relief is 1.5x
local M = dofile("gmod.lua")
_G.SERVER, _G.CLIENT = false, true
local fails = 0
local function check(cond, msg) if cond then print("ok   " .. msg) else fails = fails + 1 print("FAIL " .. msg) end end
M.Load({ "sh_shaderver.lua", "sh_config.lua", "sh_anatomy.lua" })
local G = GHMPB
function Matrix() return { SetUnpacked = function() end } end
_G.mesh = { Begin = function() end, End = function() end, Position = function() end, TexCoord = function() end, AdvanceVertex = function() end }
_G.cam = { Start2D = function() end, End2D = function() end }
_G.render = { PushRenderTarget = function() end, PopRenderTarget = function() end, SetMaterial = function() end }
function Vector(x, y, z) return { x = x or 0, y = y or 0, z = z or 0, SetUnpacked = function() end } end
G.GPU = {}
M.Load({ "cl_gpu.lua" })
local GPU = G.GPU
G.DryMult = function() return 1 end
G.DryTime = function() return 240 end
G.SoakMult = function() return 1 end
G.CoagTime = function() return 180 end
local seen = {}
GPU.SetC = function(mat, n, a, b, c, d) seen["c" .. n] = { a, b, c, d } end
GPU.SetRowsN = function(mat, name, ...) seen[name] = { ... } end
local sf = { mu = 1, pin = 0.5, hret = 0.05, hdry = 0.003, lift = 0.45, liftk = 3, kabs = 0.03, cap = 1, pressPin = 1.5 }
local function run(hf) seen = {} GPU.SimParams({}, sf, 128, 0.02, 0, nil, 0, 0, hf, 0, nil, nil, 1, 0) return seen["$viewprojmat"][8] + 1, seen.c2[1] end
check(G.cv.thickpools ~= nil and G.cv.thickpools:GetBool() == false, "ghmpb_thick_pools exists, off by default")
local t0, l0 = run({ 1, 0, 0, 0 })
check(math.abs(t0 - 1.6) < 1e-6, "off: world thickness = the setting (" .. t0 .. ")")
RunConsoleCommand("ghmpb_thick_pools", "1")
local t1, l1 = run({ 1, 0, 0, 0 })
check(math.abs(t1 - 1.6 * 1.8) < 1e-6, "on: world thickness 1.8x (" .. t1 .. ")")
check(l1 > l0, "on: lift follows (sqrt of the thickness)")
local tb = run({ 2, 0, 0, 0 })
check(math.abs(tb - 1.6) < 1e-6, "on: body thickness unchanged (" .. tb .. ")")
RunConsoleCommand("ghmpb_thickness", "4")
local t2 = run({ 1, 0, 0, 0 })
check(math.abs(t2 - 4.5) < 1e-6, "on: capped at 4.5 (" .. t2 .. ")")
check(G.ThickPools() == true and G.THICK_POOLS_RELIEF == 1.5, "relief factor 1.5 when on")
print(fails == 0 and "ALL PASSED" or (fails .. " FAILED"))
