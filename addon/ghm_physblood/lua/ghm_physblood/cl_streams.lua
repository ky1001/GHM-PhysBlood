GHMPB = GHMPB or {}
local G = GHMPB
local St = {}
G.Streams = St

local cvOn = CreateClientConVar("ghmpb_streams", "1", true, false, "GHM PhysBlood: draw arterial jets, gunshot spurts and pouring wounds as continuous 3D streams (the drops still fly)", 0, 1)
St.cvOn = cvOn

local MAX_STREAMS = 14
local MAX_SAMPLES = 26
local SIDES = 6
local SAMPLE_DT = 1 / 90
-- (1.26.8) what the streams may cost (players: "laggy since the update, fighting loads of NPCs, even on low"): the
-- number of streams and the faces drawn a frame follow the quality setting, the frame rate and the size of the fight
-- (cl_governor.lua V.Detail); only streams in view and within reach are drawn, nearest first; near ones (up to 350 u) as
-- full tubes, the others as a half tube turned to the camera (2 faces round instead of 6), every second ring past 900 u;
-- quads instead of triangles (4 vertices a face instead of 6). 1.26.7 drew up to 14 streams x 25 rings x 6 sides as
-- triangles every frame, about 12 600 vertices built in Lua; now at most 700 faces (2 800 vertices) on Ultra.
local QUAD_BUDGET = 700
local DRAW_DIST = 2500
local TUBE_DIST = 350
local function Detail()
	if G.Gov and G.Gov.Detail then return G.Gov.Detail() end
	return 1, 0
end
St.QUAD_BUDGET, St.DRAW_DIST = QUAD_BUDGET, DRAW_DIST
St.list = St.list or {}       -- emitter table -> stream
St.stats = St.stats or { streams = 0, samples = 0, drawn = 0, tris = 0, fed = 0 }

local function now() return CurTime() end

function St.On()
	return cvOn:GetBool() and G.cv.enable:GetBool() and G.VAT ~= nil and G.VAT.Mat ~= nil
end

local function Count()
	local c = 0
	for _ in pairs(St.list) do c = c + 1 end
	return c
end

local pointPool = {}
local function recycle(pts, count)
	if count == 0 then return end
	local n = #pts
	for i = 1, count do pointPool[#pointPool+1] = pts[i] end
	for i = count+1, n do pts[i-count] = pts[i] end
	for i = n-count+1, n do pts[i] = nil end
end

local function take(pts)
	local i = #pointPool
	local p = pointPool[i]
	if p then pointPool[i] = nil else p = {} end
	pts[#pts+1] = p
	return p
end

local function reset(p, t, x,y,z, vx,vy,vz, first)
	p.t, p.first, p.loose = t, first, false
	p.x, p.y, p.z, p.vx, p.vy, p.vz = x,y,z, vx,vy,vz
	p.ox, p.oy, p.oz, p.dx, p.dy, p.dz = x,y,z, vx,vy,vz
	p.sp = math.sqrt(vx*vx+vy*vy+vz*vz)
end

-- Keep the source on the animated bone, with the trail sampled on its own clock.
local function lay(s, t, x,y,z, vx,vy,vz, attached)
	local pts = s.pts
	local head = pts[#pts]
	local fresh = not attached or not head or head.loose
	if not fresh then
		local dx,dy,dz = head.ox-x, head.oy-y, head.oz-z
		fresh = t < head.t or t-head.t > .25 or dx*dx+dy*dy+dz*dz > 64*64
	end
	if fresh then
		if head then head.loose = true end
		head = take(pts)
		reset(head,t,x,y,z,vx,vy,vz,true)
		s.nextT = t
	else
		local at = head.t
		local ax,ay,az,u,v,w = head.ox,head.oy,head.oz,head.dx,head.dy,head.dz
		local first = head.first
		while s.nextT < t-.00001 and t > at do
			local f = math.Clamp((s.nextT-at)/(t-at),0,1)
			reset(head,s.nextT,ax+(x-ax)*f,ay+(y-ay)*f,az+(z-az)*f,
				u+(vx-u)*f,v+(vy-v)*f,w+(vz-w)*f,first)
			s.nextT = s.nextT + SAMPLE_DT
			first = false
			head = take(pts)
		end
		reset(head,t,x,y,z,vx,vy,vz,first)
	end
	if #pts > MAX_SAMPLES then recycle(pts,#pts-MAX_SAMPLES) end
end

local function release(s)
	local pts = s.pts
	local p = pts[#pts]
	if p and not p.loose then
		if p.t < s.feedUntil then
			lay(s,s.feedUntil,p.ox,p.oy,p.oz,p.dx,p.dy,p.dz,true)
		end
		pts[#pts].loose = true
	end
	s.src = nil
end

function St.Feed(key, src, btype, ent, k, hold)
	if not St.On() or not key or not src then return end
	local t = now()
	local s = St.list[key]
	local pos, vel = src()
	if not pos or not vel then return end
	if not s then
		-- (1.26.8) no new stream out of reach or out of view, and fewer of them with less detail
		local p0 = pos
		local eye = EyePos and EyePos()
		if p0 and eye then
			local d2 = p0:DistToSqr(eye)
			if d2 > DRAW_DIST * DRAW_DIST then return end
			if d2 > 160 * 160 and G.U and G.U.InViewPos and not G.U.InViewPos(p0, 80) then return end
		end
		local cap = math.max(3, math.floor(MAX_STREAMS * Detail() + 0.5))
		if Count() >= cap then
			-- the oldest loose stream goes first
			local worst, wt = nil, math.huge
			for kk, ss in pairs(St.list) do
				if ss.feedUntil < wt then worst, wt = kk, ss.feedUntil end
			end
			if worst and wt < t then
				local old = St.list[worst].pts
				recycle(old,#old)
				St.list[worst] = nil
			else return end
		end
		s = { pts = {}, btype = btype or 0, ent = ent, k = k or 1, feedUntil = 0, phase = math.random() * 6.283 }
		St.list[key] = s
	end
	local attached = s.src and t <= s.feedUntil
	if s.src and not attached then release(s) end
	s.coupled = type(key) == "table" and key.volumetric or type(key) == "string" and key:sub(1,8) == "ghmfl_v_"
	s.btype, s.ent, s.k, s.src = btype or s.btype, ent, k or s.k, src
	s.feedUntil = math.max(s.feedUntil, t + math.Clamp(hold or 0.06, 0.02, 0.4))
	St.stats.fed = St.stats.fed + 1
	lay(s,t,pos.x,pos.y,pos.z,vel.x,vel.y,vel.z,attached)
end

local tr = { mask = MASK_SOLID_BRUSHONLY, output = {} }
local function BreakAge(sp, k)
	-- a fast thin jet holds together for a shorter time than a slow thick pour
	return math.Clamp(0.05 + 9 / math.max(sp, 20) * (0.6 + 0.4 * k), 0.07, 0.24)
end

-- A heavy falling drop pulls out a brief filament from its original hang site.
-- Reserve slots for jets and let only the actual drop carry liquid to the floor.
function St.Pull(site,offset,velocity,r)
	if r<1.4 or not St.On() or velocity:LengthSqr()>85*85 then return end
	if St.list[site] or Count()>=math.max(3,math.floor(MAX_STREAMS*Detail()+.5))-3 then return end
	local function source()
		if not site.world or (site.ent and not IsValid(site.ent)) then return end
		return site.world-offset,velocity
	end
	St.Feed(site,source,site.btype,site.ent,math.Clamp(r*.29,.38,.84),math.Clamp(.046+r*.036,.08,.15))
	local stream = St.list[site]
	if stream then stream.coupled,stream.thread,stream.t0=true,true,now() end
end

local traceStart,traceEnd=Vector(),Vector()
function St.Update(dt)
	if dt <= 0 then return end
	local t = now()
	local g = -(GetConVarNumber and GetConVarNumber("sv_gravity") or 600)
	local nS, nP = 0, 0
	for key, s in pairs(St.list) do
		local pts = s.pts
		local attached = t <= s.feedUntil and s.src ~= nil
		if attached then
			local ok, pos, vel = pcall(s.src)
			if ok and pos and vel then
				lay(s,t,pos.x,pos.y,pos.z,vel.x,vel.y,vel.z,true)
			else
				s.feedUntil = t
				attached = false
				release(s)
			end
		elseif s.src then
			release(s)
		end
		-- Evaluate each parcel at its actual age, including fractional frames.
		local cut = 0
		for i = #pts, 1, -1 do
			local p = pts[i]
			local age = t-p.t
			if age > BreakAge(p.sp,s.k) then cut=i break end
			if s.thread and i>1 and not p.first then
				local neck = s.t0+.61*(s.feedUntil-s.t0)
				if t>=s.feedUntil and p.t>=neck and pts[i-1].t<neck then p.first=true end
			end
			p.px,p.py,p.pz=p.x,p.y,p.z
			if age > 0 then
				local drag = math.exp(-.35*age)
				local u = (1-drag)/.35
				p.vx,p.vy,p.vz = p.dx*drag,p.dy*drag,p.dz*drag+g*u
				p.x,p.y,p.z = p.ox+p.dx*u,p.oy+p.dy*u,p.oz+p.dz*u+g*(age-u)/.35
			end
		end
		recycle(pts,cut)
		-- the front of the stream stops where it reaches the floor, a wall or another solid prop, feeding live pools & ripples
		local orphaned = 0
		while pts[orphaned+2] and pts[orphaned+2].first do orphaned=orphaned+1 end
		recycle(pts,orphaned)
		local f = pts[1]
		if f and #pts >= 2 and util and util.TraceLine then
			local nx = pts[2]
			tr.mask = MASK_SOLID
			tr.filter = s.ent
			-- At low FPS the front can advance by several sample intervals.
			local dx,dy,dz = f.x-f.px,f.y-f.py,f.z-f.pz
			local ax,ay,az = f.x-nx.x,f.y-nx.y,f.z-nx.z
			if dx*dx+dy*dy+dz*dz > ax*ax+ay*ay+az*az then
				traceStart:SetUnpacked(f.px,f.py,f.pz)
			else
				traceStart:SetUnpacked(nx.x,nx.y,nx.z)
			end
			tr.start=traceStart
			traceEnd:SetUnpacked(f.x,f.y,f.z)
			tr.endpos=traceEnd
			local r = util.TraceLine(tr)
			if r and r.Hit and not r.StartSolid then
				if not r.HitSky and G.Surfaces and G.Surfaces.Impact then
					local vx, vy, vz = f.vx or 0, f.vy or 0, f.vz or -120
					local vn = r.HitNormal
					if r.Entity and IsValid(r.Entity) and (r.Entity:IsNPC() or r.Entity:IsPlayer() or r.Entity:IsRagdoll()) then
						if not s.coupled and G.Entities and G.Entities.Impact and t >= (s.entImpT or 0) then
							s.entImpT = t + 0.08
							G.Entities.Impact(r.Entity, r.HitPos, vn, Vector(vx, vy, vz), 0.36 * (s.k or 1), 9 * (s.k or 1),
								0, 0, 1.25, 0.15, nil, { btype = s.btype or 0, oxy = 0.95 })
						end
					elseif (not r.Entity or r.Entity:IsWorld()) and t >= (s.surfImpT or 0) then
						s.surfImpT = t + 0.065
						if not s.coupled then
							local vVec = Vector(vx, vy, vz)
							local tang = vVec - vn * vVec:Dot(vn)
							local impVel = tang:LengthSqr() > 4 and tang or vVec
							local vol = math.Clamp(11*s.k,4,28)
							G.Surfaces.Impact(r.HitPos,vn,impVel*.55,math.Clamp(.55*s.k,.3,1.1),vol,1,0,1.15,.08,r,.95,s.btype)
						end
						if vn.z > 0.7 and G.Surfaces.WellWave and t >= (s.waveT or 0) then
							s.waveT = t + 0.085
							G.Surfaces.WellWave(r.HitPos, math.Clamp(0.42 * (s.k or 1), 0.2, 1.0))
						end
					end
				end
				local remove = 1
				local hit,n = r.HitPos,r.HitNormal
				while remove<#pts-1 and not pts[remove+1].first do
					local q=pts[remove+1]
					if (q.x-hit.x)*n.x+(q.y-hit.y)*n.y+(q.z-hit.z)*n.z>=0 then break end
					remove=remove+1
				end
				recycle(pts,remove)
			end
		end
		if #pts == 0 or (not attached and t - s.feedUntil > 0.5) then
			recycle(pts,#pts)
			St.list[key] = nil
		else
			nS, nP = nS + 1, nP + #pts
		end
	end
	St.stats.streams, St.stats.samples = nS, nP
end

-- drawing: a tube of SIDES faces through the samples
local vp, vn, vt, vb = Vector(), Vector(), Vector(), Vector()
local cosT, sinT = {}, {}
for i = 0, SIDES do cosT[i] = math.cos(i / SIDES * 2 * math.pi) sinT[i] = math.sin(i / SIDES * 2 * math.pi) end

-- (1.26.8) the rings' tables are kept and used again every frame (a new table for every ring of every stream, every
-- frame, was about 100 KB of garbage a frame with a few bodies bleeding)
local ringPool, ringUsed = {}, 0
local function NewRing()
	ringUsed = ringUsed + 1
	local R = ringPool[ringUsed]
	if not R then R = {} ringPool[ringUsed] = R end
	return R
end

-- the tube's rings, newest (at the wound) first; a stream that came loose and started again is two pieces
local sequences, seqUsed, pieces = {}, 0, {}
local function sequence()
	seqUsed = seqUsed+1
	local a = sequences[seqUsed]
	if not a then a = {} sequences[seqUsed] = a
	else for i=#a,1,-1 do a[i]=nil end end
	return a
end

local function Rings(s, base, t, eye)
	local pts = s.pts
	local n = #pts
	for i=#pieces,1,-1 do pieces[i]=nil end
	if n < 2 then return pieces end
	local k = s.k or 1
	local rings
	local ux, uy, uz            -- a side vector carried along the tube (parallel transport)
	local lo = n                -- the newest sample of the current piece
	for i = n, 1, -1 do
		local p = pts[i]
		if not rings then rings, ux, lo = sequence(), nil, i end
		-- direction along the flow (from the wound outwards), from the piece's own neighbours (not across a break)
		local older = (i > 1 and not p.first) and pts[i - 1] or p
		local newer = (i < lo) and pts[i + 1] or p
		local tx, ty, tz = older.x - newer.x, older.y - newer.y, older.z - newer.z
		local tl = math.sqrt(tx * tx + ty * ty + tz * tz)
		if tl < 1e-5 then tx, ty, tz, tl = p.vx, p.vy, p.vz, math.sqrt(p.vx * p.vx + p.vy * p.vy + p.vz * p.vz) end
		if tl < 1e-5 then tx, ty, tz, tl = 0, 0, -1, 1 end
		tx, ty, tz = tx / tl, ty / tl, tz / tl
		if not ux then
			-- first side vector: across the stream, facing the camera
			local cx, cy, cz = eye.x - p.x, eye.y - p.y, eye.z - p.z
			ux, uy, uz = ty * cz - tz * cy, tz * cx - tx * cz, tx * cy - ty * cx
		else
			local d = ux * tx + uy * ty + uz * tz
			ux, uy, uz = ux - tx * d, uy - ty * d, uz - tz * d
		end
		local ul = math.sqrt(ux * ux + uy * uy + uz * uz)
		if ul < 1e-5 then
			if math.abs(tz) < 0.9 then ux, uy, uz = -ty, tx, 0 else ux, uy, uz = 1, 0, 0 end
			ul = math.sqrt(ux * ux + uy * uy + uz * uz)
		end
		ux, uy, uz = ux / ul, uy / ul, uz / ul
		local wx, wy, wz = ty * uz - tz * uy, tz * ux - tx * uz, tx * uy - ty * ux
		-- The same volume fills less cross-section where two parcels pull apart.
		local age = math.max(0,t-p.t)
		local f = math.Clamp(age/BreakAge(p.sp,k),0,1)
		local span = math.max(.001,newer.t-older.t)
		local rest = math.max(p.sp,12)*span
		local stretch = math.sqrt(math.Clamp(rest/math.max(.01,tl),.16,2.25))
		local wave = .5+.5*math.sin(s.phase+p.t*99+.34*math.sin(p.t*71)+age*18)
		local bead = 1+f*f*(1.15*wave*wave-.47)
		local r = base*math.min(k,1.22)*stretch*(1-.46*f)*bead
		if s.thread then
			local v = math.Clamp((p.t-s.t0)/math.max(.02,s.feedUntil-s.t0),0,1)
			local pinch = math.exp(-((v-.61)^2)*37)
			local progress = math.Clamp((t-s.t0)/.145,0,1)
			r = r*(1+.52*math.exp(-v*v*24)-.88*progress*pinch)
		end
		if i==lo and p.loose then r=r*.47 end
		local endOfPiece = i==1 or p.first
		if endOfPiece then r=r*.41 end
		local R = NewRing()
		R.x, R.y, R.z, R.ux, R.uy, R.uz, R.wx, R.wy, R.wz, R.tx, R.ty, R.tz, R.r, R.v = p.x, p.y, p.z, ux, uy, uz, wx, wy, wz, tx, ty, tz, r, age * 6
		rings[#rings + 1] = R
		if endOfPiece then
			if #rings >= 2 then pieces[#pieces + 1] = rings end
			rings = nil
		end
	end
	return pieces
end

-- the rings of a piece with every second one left out (the first and the last stay)
local function Decimate(rings, step)
	if step <= 1 or #rings <= 3 then return rings end
	local out = sequence()
	for i = 1, #rings, step do out[#out + 1] = rings[i] end
	if out[#out] ~= rings[#rings] then out[#out + 1] = rings[#rings] end
	return out
end

-- the side directions of a ring: a full tube (SIDES round) or a half tube facing the camera (3 directions: one side,
-- towards the camera, the other side - the normals round it so it still reads as a round stream)
local HALF_C, HALF_S = { [0] = 1, 0, -1 }, { [0] = 0, 1, 0 }
local function RingDirs(R, half, eye)
	if not half then return cosT, sinT, SIDES end
	-- turn the ring's frame so its w axis faces the camera
	local cx, cy, cz = eye.x - R.x, eye.y - R.y, eye.z - R.z
	local d = cx * R.tx + cy * R.ty + cz * R.tz
	cx, cy, cz = cx - R.tx * d, cy - R.ty * d, cz - R.tz * d
	local l = math.sqrt(cx * cx + cy * cy + cz * cz)
	if l > 1e-5 then
		cx, cy, cz = cx / l, cy / l, cz / l
		R.wx, R.wy, R.wz = cx, cy, cz
		R.ux, R.uy, R.uz = R.ty * cz - R.tz * cy, R.tz * cx - R.tx * cz, R.tx * cy - R.ty * cx
	end
	return HALF_C, HALF_S, 2
end

local headPos=Vector()
local function closer(a,b) return a.d2 < b.d2 end
local order, byType, piecePool = {}, {}, {}
local function batchPiece(bt,rings,half,index)
	local list = byType[bt]
	if not list then list = {} byType[bt] = list end
	local p = piecePool[index]
	if not p then p = {} piecePool[index] = p end
	p.rings,p.half = rings,half
	list[#list+1] = p
end
function St.Draw()
	if not St.On() or next(St.list) == nil then return end
	local V = G.VAT
	local eye = EyePos()
	local t = now()
	local size = (G.VAT.cvSize and G.VAT.cvSize:GetFloat()) or 1
	local base = 0.086 * size
	-- (1.26.8, second pass) steeper with less detail: 700 faces on Ultra, 60 in a big fight (175 before; ghmpb_prof: the
	-- streams' drawing 0.55-1.2 ms a frame with a few bodies bleeding, about 11 engine calls a vertex)
	local det = Detail()
	local budget = math.max(60, math.floor(QUAD_BUDGET * det * det))
	ringUsed,seqUsed = 0,0
	-- the streams in view, nearest first
	for i=#order,1,-1 do order[i]=nil end
	local InV = G.U and G.U.InViewPos
	for _, s in pairs(St.list) do
		local h = s.pts[#s.pts]
		if h and #s.pts >= 2 then
			local dx, dy, dz = h.x - eye.x, h.y - eye.y, h.z - eye.z
			local d2 = dx * dx + dy * dy + dz * dz
			headPos:SetUnpacked(h.x,h.y,h.z)
			if d2 < DRAW_DIST * DRAW_DIST and (d2 < 120 * 120 or not InV or InV(headPos, 60)) then
				s.d2 = d2
				order[#order+1] = s
			end
		end
	end
	if #order == 0 then return end
	table.sort(order, closer)
	for _,batch in pairs(byType) do
		for i=#batch,1,-1 do batch[i]=nil end
	end
	local quads,pieceCount = 0,0
	local predicted = 0
	for _,o in ipairs(order) do
		local count = #o.pts-1
		if o.d2>900*900 then count = math.ceil(count*.5) end
		predicted = predicted+count*(o.d2>TUBE_DIST*TUBE_DIST and 2 or SIDES)
	end
	for index, o in ipairs(order) do
		if quads >= budget then break end
		local d = math.sqrt(o.d2)
		local half = d > TUBE_DIST
		local step = d > 900 and 2 or 1
		local sides = half and 2 or SIDES
		for _, rings in ipairs(Rings(o, base, t, eye)) do
			local faces = math.floor((budget-quads)/sides)
			local keep = predicted<=budget and faces or math.min(faces,math.max(6,math.floor(faces/(#order-index+1))))
			local stride = math.max(step,math.ceil((#rings-1)/math.max(keep,1)))
			rings = Decimate(rings,stride)
			local q = (#rings - 1) * sides
			if q > 0 and quads + q <= budget then
				pieceCount = pieceCount+1
				batchPiece(o.btype or 0,rings,half,pieceCount)
				quads = quads + q
			end
		end
	end
	for i=#order,1,-1 do order[i]=nil end
	if quads == 0 then return end
	local mPos, mNrm, mTC, mAdv = mesh.Position, mesh.Normal, mesh.TexCoord, mesh.AdvanceVertex
	local mTS, mTT, mUD = mesh.TangentS, mesh.TangentT, mesh.UserData
	render.SuppressEngineLighting(true)
	local drawn = 0
	local ok, err = pcall(function()
		for bt, list in pairs(byType) do
			if #list>0 then
				local r0 = list[1].rings[1]
				if V.ApplyLight then V.ApplyLight("streams", Vector(r0.x, r0.y, r0.z)) end
				-- (1.26.10c: a stream is thick blood - the colour of a 5 mm chord of it)
				render.SetMaterial(V.Mat(bt, 5.0))
				local nq, strips = 0,0
				for _, piece in ipairs(list) do
					local sides = piece.half and 2 or SIDES
					nq, strips = nq+(#piece.rings-1)*sides, strips+sides
				end
				local nv = 2*nq+4*strips-2
				local strip = MATERIAL_TRIANGLE_STRIP and nv < 4*nq and not (G.Lite and G.Lite.remix)
				mesh.Begin(strip and MATERIAL_TRIANGLE_STRIP or MATERIAL_QUADS, strip and nv-2 or nq)
				local function vert(R, C, S, j, uCoord)
					local c, sn = C[j], S[j]
					local nx, ny, nz = R.ux * c + R.wx * sn, R.uy * c + R.wy * sn, R.uz * c + R.wz * sn
					vp:SetUnpacked(R.x + nx * R.r, R.y + ny * R.r, R.z + nz * R.r)
					vn:SetUnpacked(nx, ny, nz)
					mPos(vp) mNrm(vn) mTC(0, uCoord, R.v)
					if mTS then
						vt:SetUnpacked(R.tx, R.ty, R.tz)
						vb:SetUnpacked(ny * R.tz - nz * R.ty, nz * R.tx - nx * R.tz, nx * R.ty - ny * R.tx)
						mTS(vt) mTT(vb)
					end
					if mUD then mUD(R.tx, R.ty, R.tz, 1) end
					mAdv()
				end
				if strip then
					-- Repeat both endpoints across each seam to keep triangle parity.
					local tail, tailC, tailS, tailJ, tailU
					for _,piece in ipairs(list) do
						local rings,half = piece.rings,piece.half
						local C,S,sides = RingDirs(rings[1],half,eye)
						if half then
							for i=2,#rings do RingDirs(rings[i],true,eye) end
						end
						for j=0,sides-1 do
							local u0,u1 = j/sides,(j+1)/sides
							if tail then
								vert(tail,tailC,tailS,tailJ,tailU)
								vert(rings[1],C,S,j+1,u1)
							end
							for i=1,#rings do
								local ring = rings[i]
								vert(ring,C,S,j+1,u1)
								vert(ring,C,S,j,u0)
							end
							tail,tailC,tailS,tailJ,tailU = rings[#rings],C,S,j,u0
						end
						drawn = drawn+1
					end
				else
					for _, piece in ipairs(list) do
						local rings, half = piece.rings, piece.half
						local sides = half and 2 or SIDES
						local CA, SA = RingDirs(rings[1], half, eye)
						for i = 1, #rings - 1 do
							local A, B = rings[i], rings[i + 1]
							local CB, SB = RingDirs(B, half, eye)
							for j = 0, sides - 1 do
								local u0, u1 = j / sides, (j + 1) / sides
								vert(A, CA, SA, j, u0) vert(B, CB, SB, j, u0) vert(B, CB, SB, j + 1, u1) vert(A, CA, SA, j + 1, u1)
							end
							CA, SA = CB, SB
						end
						drawn = drawn + 1
					end
				end
				mesh.End()
			end
		end
	end)
	render.SetLocalModelLights()
	render.SuppressEngineLighting(false)
	St.stats.drawn, St.stats.tris = drawn, quads * 2
	if not ok then ErrorNoHalt("[GHMPB] streams: " .. tostring(err) .. "\n") end
end

function St.Clear()
	for key,s in pairs(St.list) do
		recycle(s.pts,#s.pts)
		St.list[key]=nil
	end
	for i=#order,1,-1 do order[i]=nil end
	St.stats.samples,St.stats.streams,St.stats.drawn,St.stats.tris = 0,0,0,0
end

hook.Add("Think", "ghmpb_streams", function()
	if next(St.list) == nil then return end
	local t = SysTime()
	St.Update(FrameTime and FrameTime() or 0.016)
	-- (1.26.8) counted in PhysBlood's own time, so the adaptive quality sees what the streams cost
	if G.Prof and G.Prof.Lap then G.Prof.Lap("streams", t) end
end)

hook.Add("PostDrawOpaqueRenderables", "ghmpb_streams", function(depth, sky, sky3d)
	if next(St.list) == nil then return end
	if G.ScenePass and not G.ScenePass(depth, sky, sky3d) then return end
	if render.GetRenderTarget() ~= nil then return end
	local t = SysTime()
	St.Draw()
	if G.Prof and G.Prof.Lap then G.Prof.Lap("draw:streams", t) end
end)

cvars.AddChangeCallback("ghmpb_streams", function(_, _, new)
	if tonumber(new) == 0 then St.Clear() end
end, "ghmpb_streams")
