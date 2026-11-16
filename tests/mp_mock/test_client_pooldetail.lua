-- (1.26.12) Pool detail (Cazanu's blood-surface map, drawn the Arma way) and Glossy blood, Lua side: the material table in
-- the 2048 x 2048 detail atlas, the detail fill, the gloss bit's conditions
local M = dofile("gmod.lua")
_G.SERVER, _G.CLIENT = false, true
local fails = 0
local function check(cond, msg) if cond then print("ok   " .. msg) else fails = fails + 1 print("FAIL " .. msg) end end
M.Load({ "sh_shaderver.lua", "sh_config.lua", "sh_anatomy.lua" })
local G = GHMPB
function Matrix() return { SetUnpacked = function() end } end
local quads, cleared, copied = {}, 0, nil
_G.mesh = { Begin = function() end, End = function() end, Position = function() end, TexCoord = function() end, AdvanceVertex = function() end }
_G.cam = { Start2D = function() end, End2D = function() end }
_G.render = { PushRenderTarget = function() end, PopRenderTarget = function() end, SetMaterial = function() end }
function Vector(x, y, z) return { x = x or 0, y = y or 0, z = z or 0, SetUnpacked = function() end } end
local rtMade = {}
function GetRenderTargetEx(name, w, h, sm, dm, tf, rf, fmt) rtMade[#rtMade + 1] = { name = name, w = w, h = h, rf = rf } return { GetName = function() return name end, Width = function() return w end, Height = function() return h end } end
_G.RealTime = function() return M.now or 0 end
file.Exists = function(p) return p == "materials/ghm_physblood/cazanu/pool_detail.vtf" end
G.SurfaceMatValue = G.SurfaceMatValue or function() return 0 end
G.GPU = {}
M.Load({ "cl_gpu.lua" })
local GPU = G.GPU
GPU.Quads = function(W, H, list) quads[#quads + 1] = { W = W, H = H, list = list } end
GPU.ClearTo = function(rt, a, b, c, d) cleared = cleared + 1 end
GPU.Copy = function(dst, src) copied = src end
GPU.Blit = function() return {} end
check(G.cv.pooldetail ~= nil and G.cv.pooldetail:GetBool(), "ghmpb_pool_detail exists, on by default")
check(G.cv.glossy ~= nil and G.cv.glossy:GetBool(), "ghmpb_glossy exists, on by default")
-- shaders older than 1.26.12: the 64 x 8 table, no gloss
G.NewShaders = function() return false end
GPU.MatTable()
check(not GPU.atlasOn and rtMade[1].w == 64 and rtMade[1].h == 8, "old shader pack: the 64 x 8 table")
check(G.Glossy() == false, "old shader pack: no Glossy blood")
GPU.rtMatTable = nil
-- 1.26.12 shaders
G.NewShaders = function() return true end
GPU.MatTable()
local a = rtMade[#rtMade]
check(GPU.atlasOn and a.w == 2048 and a.h == 2048 and a.rf == (CREATERENDERTARGETFLAGS_AUTOMIPMAP or 2), "1.26.12: the 2048 x 2048 atlas, auto mip-mapped")
check(GPU.matTableT == 0, "filled in the frame it is made")
GPU.UploadMatTable()
check(copied == "ghm_physblood/cazanu/pool_detail", "Cazanu's map copied in")
local q = quads[#quads]
check(q.W == 2048 and q.H == 2048, "table drawn into the atlas")
local first, last = q.list[1], q.list[#q.list]
check(first[1] == 0 and first[2] == 0 and first[3] == 2 and first[4] == 2, "table at (0, 0), 2 x 2 blocks")
check(last[3] == 64 and last[4] == 8, "table ends at (64, 8)")
RunConsoleCommand("ghmpb_pool_detail", "0")
copied = nil
GPU.UploadMatTable(true)
check(copied == nil and cleared == 1, "Pool detail off: neutral detail")
check(G.Glossy() == true, "Glossy blood on with the 1.26.12 shaders")
RunConsoleCommand("ghmpb_glossy", "0")
check(G.Glossy() == false, "Glossy blood off")
RunConsoleCommand("ghmpb_glossy", "1")
GPU.isDX11 = true
check(G.Glossy() == false, "never on DirectX 11")
print(fails == 0 and "ALL PASSED" or (fails .. " FAILED"))
