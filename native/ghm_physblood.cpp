// =====================================================================================================
// GHM PhysBlood 2.0 (Arma-NextGen) - Native C++ Accelerator Module
// Module: gmcl_ghmpb_native_v6_win64.dll / gmcl_ghmpb_native_v6_win32.dll  ->  require("ghmpb_native_v6")
//
// Upgrades over v5:
//   1. Zero-allocation dense droplet solver: O(1) generation-checked slot handles + O(1) swap-and-pop
//      removal (eliminates per-frame std::unordered_map rebuilds in compact/reindex).
//   2. Zero-allocation flat spatial-hash coalescence (16384-bucket intrusive linked list + dirty-bucket
//      list, eliminating hundreds of per-frame std::unordered_map<CellKey, vector> heap allocations).
//   3. Optional C++-side frustum + distance culling inside RenderData() so off-screen drops never cross
//      the Lua-C boundary.
//   4. Native Wet-Surface Spatial Grid (WetAdd / WetAt / WetClear) - 16384-slot open-addressed table
//      replacing thousands of per-impact Lua tables.
//   5. Native Corpse Sphere-Segment Broadphase (CorpseSync / CorpseQuery) - eliminates up to 30,000
//      per-frame Lua Vector allocations & WorldSpaceCenter() engine calls during droplet tracing.
//   6. Native Fast Ballistic Sub-Stepper (FarStep) for far-field droplet trajectories.
//   7. Pure GarrysMod ILuaBase C API only - zero Source engine ABI dependencies (update-proof).
// =====================================================================================================
#include "GarrysMod/Lua/Interface.h"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>

using namespace GarrysMod::Lua;

namespace
{
	const char* kVersion = "ghm_physblood native 6.0.0";

	constexpr double kUnitsPerMM      = 1.0 / 19.05;
	constexpr double kMetersPerUnit   = 0.01905;
	constexpr double kRhoAirOverBlood = 1.2 / 1060.0;
	constexpr double kRhoAir          = 1.2;
	constexpr double kSigma           = 0.055;     // N/m, blood surface tension
	constexpr double kMuAir           = 1.8e-5;    // Pa*s
	constexpr double kLife            = 6.0;       // s
	constexpr size_t kMaxDrops        = 8192;
	constexpr uint32_t kSlotMask      = 0x3FFFu;   // 16384 handle slots
	constexpr uint32_t kSlotShift     = 14u;
	constexpr uint32_t kInvalidDense  = 0xFFFFFFFFu;

	constexpr uint32_t kCoalesceBins  = 16384u;
	constexpr uint32_t kCoalesceMask  = kCoalesceBins - 1u;

	constexpr uint32_t kWetBins       = 16384u;
	constexpr uint32_t kWetMask       = kWetBins - 1u;
	constexpr double   kWetCell       = 4.0;
	constexpr double   kWetArea       = (kWetCell * 19.05) * (kWetCell * 19.05);

	struct Vec { double x, y, z; };
	inline Vec operator+(Vec a, Vec b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	inline Vec operator-(Vec a, Vec b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	inline Vec operator*(Vec a, double s) { return { a.x * s, a.y * s, a.z * s }; }
	inline double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	inline double len(Vec a) { return std::sqrt(dot(a, a)); }

	struct Drop
	{
		uint32_t id;
		Vec pos, vel, traced;
		double r;          // mm
		double spin;       // rad/s
		double stretch;    // >= 1
		double age, grace;
		double oxy;
		int btype;
		int owner;
		int flags;         // 1 = expirated (air bubbles)
		bool broke;
		bool dead;
	};

	// Dense droplet storage + O(1) generation-checked handle slots (zero heap churn)
	std::vector<Drop> g_drops;
	std::vector<Drop> g_born;
	uint32_t g_slotToDense[kMaxDrops];
	uint32_t g_slotGen[kMaxDrops];
	uint32_t g_freeSlots[kMaxDrops];
	size_t   g_freeTop = 0;
	size_t   g_cursor  = 0;

	// Intrusive zero-allocation spatial hash for coalesce()
	int32_t  g_cellHead[kCoalesceBins];
	int32_t  g_dropNext[kMaxDrops];
	uint32_t g_usedBins[kMaxDrops];
	size_t   g_usedBinCount = 0;

	// Diagnostic counters
	uint64_t g_statCoalesced = 0;
	uint64_t g_statBroken    = 0;

	// Native wet-floor spatial hash (open-addressed, zero heap allocations)
	struct WetEntry
	{
		int64_t key;
		float   vol;
		float   t;
		uint8_t used;
	};
	WetEntry g_wet[kWetBins];
	size_t   g_wetCount = 0;

	// Native corpse bounding-sphere cache for ultra-fast droplet segment broadphase
	struct CorpseSphere
	{
		int    listIdx;
		double cx, cy, cz, r2;
	};
	std::vector<CorpseSphere> g_corpses;

	// Fast deterministic xorshift32 RNG
	uint32_t g_rng = 0x9E3779B9u;
	inline double rnd()
	{
		g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
		return (g_rng & 0xFFFFFFu) * (1.0 / 16777216.0);
	}
	inline double rndRange(double a, double b) { return a + (b - a) * rnd(); }
	inline Vec rndDir()
	{
		double z = rndRange(-1.0, 1.0);
		double t = rndRange(0.0, 6.283185307179586);
		double s = std::sqrt(std::max(0.0, 1.0 - z * z));
		return { s * std::cos(t), s * std::sin(t), z };
	}

	inline double volOf(double r) { return 4.188790204786391 * r * r * r; }
	inline double radiusOf(double v) { return std::cbrt(std::max(v, 1e-6) * (1.0 / 4.188790204786391)); }

	inline double dragCd(double speedMS, double dM)
	{
		double re = std::max(kRhoAir * speedMS * dM / kMuAir, 1e-3);
		double cd = (re < 1000.0) ? (24.0 / re) * (1.0 + 0.15 * std::pow(re, 0.687)) : 0.44;
		double weAir = kRhoAir * speedMS * speedMS * dM / kSigma;
		return cd * std::min(1.0 + 0.18 * weAir, 3.0);
	}

	void initAll()
	{
		g_drops.clear();
		g_drops.reserve(2048);
		g_born.clear();
		g_born.reserve(256);
		g_freeTop = kMaxDrops;
		for (size_t i = 0; i < kMaxDrops; i++)
		{
			g_slotToDense[i] = kInvalidDense;
			g_slotGen[i]     = 1u;
			g_freeSlots[i]   = (uint32_t)(kMaxDrops - 1 - i);
		}
		std::memset(g_cellHead, -1, sizeof(g_cellHead));
		g_usedBinCount = 0;
		std::memset(g_wet, 0, sizeof(g_wet));
		g_wetCount = 0;
		g_corpses.clear();
		g_corpses.reserve(64);
		g_cursor = 0;
		g_statCoalesced = 0;
		g_statBroken = 0;
	}

	inline uint32_t addDrop(const Drop& d0)
	{
		if (g_freeTop == 0 || g_drops.size() >= kMaxDrops) return 0u;
		uint32_t slot = g_freeSlots[--g_freeTop];
		uint32_t gen  = g_slotGen[slot];
		uint32_t id   = (gen << kSlotShift) | slot;
		Drop d = d0;
		d.id   = id;
		d.dead = false;
		g_slotToDense[slot] = (uint32_t)g_drops.size();
		g_drops.push_back(d);
		return id;
	}

	inline uint32_t lookupDense(uint32_t id)
	{
		uint32_t slot = id & kSlotMask;
		uint32_t gen  = id >> kSlotShift;
		if (slot >= kMaxDrops || gen == 0u || g_slotGen[slot] != gen) return kInvalidDense;
		uint32_t di = g_slotToDense[slot];
		if (di >= g_drops.size()) return kInvalidDense;
		return di;
	}

	inline void removeDense(size_t di)
	{
		uint32_t id   = g_drops[di].id;
		uint32_t slot = id & kSlotMask;
		g_slotToDense[slot] = kInvalidDense;
		uint32_t nextGen = (g_slotGen[slot] + 1u) & 0x3FFFFu;
		g_slotGen[slot] = nextGen ? nextGen : 1u;
		g_freeSlots[g_freeTop++] = slot;

		size_t last = g_drops.size() - 1;
		if (di != last)
		{
			g_drops[di] = g_drops[last];
			g_slotToDense[g_drops[di].id & kSlotMask] = (uint32_t)di;
		}
		g_drops.pop_back();
		if (g_cursor >= g_drops.size()) g_cursor = 0;
	}

	void sweepDead()
	{
		size_t i = 0;
		while (i < g_drops.size())
		{
			if (g_drops[i].dead) removeDense(i);
			else i++;
		}
	}

	inline uint32_t hashCell(int cx, int cy, int cz)
	{
		uint32_t h = (uint32_t)(cx * 73856093) ^ (uint32_t)(cy * 19349663) ^ (uint32_t)(cz * 83492791);
		h ^= h >> 15;
		return h & kCoalesceMask;
	}

	// Zero-allocation spatial-hash coalescence (exact Euclidean reach check rejects any hash collision)
	void coalesce()
	{
		const size_t n = g_drops.size();
		if (n < 2) return;
		const double invCell = 0.5;   // 2.0 unit cells
		g_usedBinCount = 0;

		for (size_t i = 0; i < n; i++)
		{
			const Drop& d = g_drops[i];
			if (d.dead || d.age < 0.08) continue;
			int cx = (int)std::floor(d.pos.x * invCell);
			int cy = (int)std::floor(d.pos.y * invCell);
			int cz = (int)std::floor(d.pos.z * invCell);
			uint32_t b = hashCell(cx, cy, cz);
			if (g_cellHead[b] == -1) g_usedBins[g_usedBinCount++] = b;
			g_dropNext[i] = g_cellHead[b];
			g_cellHead[b] = (int32_t)i;
		}

		for (size_t a = 0; a < n; a++)
		{
			Drop& A = g_drops[a];
			if (A.dead || A.age < 0.08) continue;
			int cx = (int)std::floor(A.pos.x * invCell);
			int cy = (int)std::floor(A.pos.y * invCell);
			int cz = (int)std::floor(A.pos.z * invCell);

			for (int dx = -1; dx <= 1; dx++)
			for (int dy = -1; dy <= 1; dy++)
			for (int dz = -1; dz <= 1; dz++)
			{
				uint32_t bin = hashCell(cx + dx, cy + dy, cz + dz);
				for (int32_t bi = g_cellHead[bin]; bi != -1; bi = g_dropNext[bi])
				{
					size_t b = (size_t)bi;
					if (b <= a) continue;
					Drop& B = g_drops[b];
					if (B.dead || A.dead) continue;
					double reach = (A.r + B.r) * kUnitsPerMM * std::max(1.0, 0.5 * (A.stretch + B.stretch));
					Vec dp = A.pos - B.pos;
					if (dot(dp, dp) > reach * reach) continue;
					Vec dv = A.vel - B.vel;
					if (dot(dv, dv) > 3600.0) continue;   // > 60 u/s bounce/shatter
					double va = volOf(A.r), vb = volOf(B.r), vs = va + vb;
					double invS = 1.0 / vs;
					A.pos     = (A.pos * va + B.pos * vb) * invS;
					A.vel     = (A.vel * va + B.vel * vb) * invS;
					A.traced  = (va >= vb) ? A.traced : B.traced;
					A.spin    = (A.spin * va + B.spin * vb) * invS;
					A.stretch = std::min(4.0, std::max(A.stretch, B.stretch) + 0.3);
					A.oxy     = (A.oxy * va + B.oxy * vb) * invS;
					A.r       = radiusOf(vs);
					A.grace   = std::max(A.grace, B.grace);
					A.age     = std::min(A.age, B.age);
					B.dead    = true;
					g_statCoalesced++;
				}
			}
		}

		for (size_t i = 0; i < g_usedBinCount; i++) g_cellHead[g_usedBins[i]] = -1;
		g_usedBinCount = 0;
	}

	// ---------------------------------------------------------------- Native Wet-Floor Spatial Grid
	inline int64_t makeWetKey(int ix, int iy, int iz)
	{
		return (int64_t)(ix + 8192) + (int64_t)(iy + 8192) * 16384LL + (int64_t)(iz + 8192) * 268435456LL;
	}
	inline uint32_t hashWetKey(int64_t k)
	{
		uint64_t x = (uint64_t)k;
		x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; x ^= x >> 33;
		return (uint32_t)x & kWetMask;
	}
	void wetPrune(double now, double tau)
	{
		// Rebuild compactly keeping only active cells with vol >= 5 mm^3
		static WetEntry tmp[kWetBins];
		size_t keep = 0;
		for (uint32_t i = 0; i < kWetBins; i++)
		{
			if (!g_wet[i].used) continue;
			double v = g_wet[i].vol * std::exp(-std::max(now - g_wet[i].t, 0.0) / tau);
			if (v >= 5.0)
			{
				tmp[keep] = g_wet[i];
				tmp[keep].vol = (float)v;
				tmp[keep].t = (float)now;
				keep++;
			}
		}
		std::memset(g_wet, 0, sizeof(g_wet));
		g_wetCount = 0;
		for (size_t i = 0; i < keep; i++)
		{
			uint32_t idx = hashWetKey(tmp[i].key);
			while (g_wet[idx].used) idx = (idx + 1u) & kWetMask;
			g_wet[idx] = tmp[i];
			g_wetCount++;
		}
	}
	void wetAddCell(int64_t key, double v, double now, double tau)
	{
		if (g_wetCount >= (kWetBins * 3) / 4) wetPrune(now, tau);
		if (g_wetCount >= kWetBins - 16) return;
		uint32_t idx = hashWetKey(key);
		for (uint32_t probe = 0; probe < 64; probe++)
		{
			WetEntry& e = g_wet[idx];
			if (!e.used)
			{
				e.key = key; e.vol = (float)v; e.t = (float)now; e.used = 1;
				g_wetCount++;
				return;
			}
			if (e.key == key)
			{
				double cur = e.vol * std::exp(-std::max(now - e.t, 0.0) / tau);
				e.vol = (float)(cur + v);
				e.t = (float)now;
				return;
			}
			idx = (idx + 1u) & kWetMask;
		}
	}
	double wetQuery(double x, double y, double z, double now, double tau)
	{
		if (g_wetCount == 0) return 0.0;
		int64_t key = makeWetKey((int)std::floor(x / kWetCell), (int)std::floor(y / kWetCell), (int)std::floor(z / kWetCell));
		uint32_t idx = hashWetKey(key);
		for (uint32_t probe = 0; probe < 64; probe++)
		{
			const WetEntry& e = g_wet[idx];
			if (!e.used) return 0.0;
			if (e.key == key)
			{
				double v = e.vol * std::exp(-std::max(now - e.t, 0.0) / tau);
				double hmm = v / kWetArea;
				double u = std::max(0.0, std::min(1.0, (hmm - 0.05) / 0.15));
				return u * u * (3.0 - 2.0 * u);
			}
			idx = (idx + 1u) & kWetMask;
		}
		return 0.0;
	}

	inline void setNum(ILuaBase* LUA, int idx, double v)
	{
		LUA->PushNumber((double)idx);
		LUA->PushNumber(v);
		LUA->SetTable(-3);
	}
}

// =====================================================================================================
// Lua C API bindings (v5 compatible + v6 next-gen accelerators)
// =====================================================================================================
LUA_FUNCTION(L_Version)
{
	LUA->PushString(kVersion);
	return 1;
}

LUA_FUNCTION(L_Spawn)
{
	Drop d{};
	d.pos     = { LUA->GetNumber(1), LUA->GetNumber(2), LUA->GetNumber(3) };
	d.vel     = { LUA->GetNumber(4), LUA->GetNumber(5), LUA->GetNumber(6) };
	d.traced  = d.pos;
	d.r       = std::max(0.03, LUA->GetNumber(7));
	d.spin    = LUA->GetNumber(8);
	d.stretch = std::max(1.0, LUA->GetNumber(9));
	d.owner   = (int)LUA->GetNumber(10);
	d.grace   = LUA->GetNumber(11);
	d.oxy     = LUA->GetNumber(12);
	d.btype   = (int)LUA->GetNumber(13);
	d.broke   = LUA->GetNumber(14) != 0.0;
	d.flags   = LUA->IsType(15, Type::Number) ? (int)LUA->GetNumber(15) : 0;
	d.age     = 0.0;
	LUA->PushNumber((double)addDrop(d));
	return 1;
}

LUA_FUNCTION(L_Step)
{
	double dt = LUA->GetNumber(1);
	Vec g = { LUA->GetNumber(2), LUA->GetNumber(3), LUA->GetNumber(4) };
	if (dt <= 0.0) return 0;
	dt = std::min(dt, 0.1);
	const double stretchK = std::exp(-dt / 0.09);
	const double spinK    = std::exp(-dt * 0.8);
	g_born.clear();

	const size_t n = g_drops.size();
	for (size_t i = 0; i < n; i++)
	{
		Drop& p = g_drops[i];
		if (p.dead) continue;
		p.age += dt;
		if (p.age > kLife) { p.dead = true; continue; }
		double sp = len(p.vel);
		double ru = p.r * kUnitsPerMM;
		double dM = 2.0 * p.r * 0.001;
		double cd = dragCd(sp * kMetersPerUnit, dM);
		double k  = 3.0 * kRhoAirOverBlood * cd / (8.0 * ru);
		double dk = std::exp(-k * sp * dt);
		p.vel.x = p.vel.x * dk + g.x * dt;
		p.vel.y = p.vel.y * dk + g.y * dt;
		p.vel.z = p.vel.z * dk + g.z * dt;
		p.pos.x += p.vel.x * dt;
		p.pos.y += p.vel.y * dt;
		p.pos.z += p.vel.z * dt;
		p.stretch = 1.0 + (p.stretch - 1.0) * stretchK;
		p.spin   *= spinK;

		if (!p.broke && p.r > 0.35)
		{
			double vm = sp * kMetersPerUnit;
			double We = kRhoAir * vm * vm * dM / kSigma;
			if (We > 12.0)
			{
				p.broke = true;
				int parts = (We > 40.0) ? (4 + (int)(rnd() * 3.0)) : ((rnd() < 0.5) ? 2 : 3);
				double left = volOf(p.r);
				for (int c = 0; c < parts - 1; c++)
				{
					double share = left * rndRange(0.25, 0.5);
					left -= share;
					Drop ch = p;
					Vec jd = rndDir();
					ch.vel = { p.vel.x + jd.x * sp * 0.08, p.vel.y + jd.y * sp * 0.08, p.vel.z + jd.z * sp * 0.08 };
					ch.r = radiusOf(share);
					ch.broke = true;
					ch.stretch = 1.8;
					ch.spin = p.spin + rndRange(-60.0, 60.0);
					ch.grace = std::max(0.0, p.grace - p.age);
					ch.age = 0.0;
					g_born.push_back(ch);
				}
				p.r = radiusOf(left);
				g_statBroken++;
			}
		}
	}
	for (const Drop& b : g_born) addDrop(b);
	coalesce();
	sweepDead();
	return 0;
}

LUA_FUNCTION(L_Segments)
{
	size_t maxN = (size_t)std::max(0.0, LUA->GetNumber(1));
	if (maxN == 0) maxN = g_drops.size();
	const bool inPlace = LUA->IsType(2, Type::Table);
	if (inPlace) LUA->Push(2); else LUA->CreateTable();
	size_t n = g_drops.size();
	if (n == 0)
	{
		if (inPlace) { LUA->PushNumber(0.0); return 1; }
		return 1;
	}
	size_t count = 0;
	int idx = 1;
	for (size_t c = 0; c < n && count < maxN; c++)
	{
		if (g_cursor >= n) g_cursor = 0;
		Drop& d = g_drops[g_cursor++];
		if (d.dead) continue;
		count++;
		setNum(LUA, idx++, (double)d.id);
		setNum(LUA, idx++, d.traced.x); setNum(LUA, idx++, d.traced.y); setNum(LUA, idx++, d.traced.z);
		setNum(LUA, idx++, d.pos.x);    setNum(LUA, idx++, d.pos.y);    setNum(LUA, idx++, d.pos.z);
		setNum(LUA, idx++, (double)d.owner);
		setNum(LUA, idx++, d.age);
		setNum(LUA, idx++, d.grace);
		d.traced = d.pos;
	}
	if (inPlace) LUA->PushNumber((double)(idx - 1));
	return 1;
}

LUA_FUNCTION(L_Hit)
{
	uint32_t id = (uint32_t)LUA->GetNumber(1);
	uint32_t di = lookupDense(id);
	if (di == kInvalidDense || g_drops[di].dead) return 0;
	Drop d = g_drops[di];
	removeDense(di);
	LUA->PushNumber(d.vel.x); LUA->PushNumber(d.vel.y); LUA->PushNumber(d.vel.z);
	LUA->PushNumber(d.r); LUA->PushNumber(d.spin); LUA->PushNumber(d.stretch);
	LUA->PushNumber(d.oxy); LUA->PushNumber((double)d.btype); LUA->PushNumber((double)d.owner);
	LUA->PushNumber((double)d.flags);
	return 10;
}

LUA_FUNCTION(L_Kill)
{
	uint32_t id = (uint32_t)LUA->GetNumber(1);
	uint32_t di = lookupDense(id);
	if (di != kInvalidDense) removeDense(di);
	return 0;
}

// RenderData([tbl], [ex, ey, ez, fx, fy, fz, cosHalfFov, maxDist])
LUA_FUNCTION(L_RenderData)
{
	const bool inPlace = LUA->IsType(1, Type::Table);
	const bool cull    = inPlace && LUA->IsType(2, Type::Number) && LUA->IsType(9, Type::Number);
	double ex = 0, ey = 0, ez = 0, fx = 0, fy = 0, fz = 1, cosLim = -1.0, maxD2 = 1e18;
	if (cull)
	{
		ex = LUA->GetNumber(2); ey = LUA->GetNumber(3); ez = LUA->GetNumber(4);
		fx = LUA->GetNumber(5); fy = LUA->GetNumber(6); fz = LUA->GetNumber(7);
		cosLim = LUA->GetNumber(8);
		double md = LUA->GetNumber(9);
		maxD2 = md * md;
	}
	if (inPlace) LUA->Push(1); else LUA->CreateTable();
	int idx = 1;
	for (const Drop& d : g_drops)
	{
		if (d.dead) continue;
		if (cull)
		{
			double dx = d.pos.x - ex, dy = d.pos.y - ey, dz = d.pos.z - ez;
			double d2 = dx * dx + dy * dy + dz * dz;
			if (d2 > maxD2) continue;
			if (d2 > 256.0)
			{
				double proj = dx * fx + dy * fy + dz * fz;
				if (proj < 0.0 && cosLim >= 0.0) continue;
				if (proj * proj < d2 * cosLim * cosLim && proj < 0.0) continue;
				if (cosLim > 0.0 && (proj <= 0.0 || proj * proj < d2 * cosLim * cosLim)) continue;
			}
		}
		setNum(LUA, idx++, d.pos.x); setNum(LUA, idx++, d.pos.y); setNum(LUA, idx++, d.pos.z);
		setNum(LUA, idx++, d.vel.x); setNum(LUA, idx++, d.vel.y); setNum(LUA, idx++, d.vel.z);
		setNum(LUA, idx++, d.r);
		double oxq = std::floor(std::max(0.0, std::min(1.0, d.oxy)) * 9.0 + 0.5);
		setNum(LUA, idx++, d.stretch + 100.0 * (double)std::max(0, std::min(d.btype, 7)) + 1000.0 * oxq);
	}
	if (inPlace) LUA->PushNumber((double)(idx - 1));
	return 1;
}

LUA_FUNCTION(L_Count)
{
	LUA->PushNumber((double)g_drops.size());
	return 1;
}

LUA_FUNCTION(L_Clear)
{
	initAll();
	return 0;
}

// ---------------------------------------------------------------- Native Wet-Floor API
// WetAdd(x, y, z, vol, radiusU, now, tau, nz)
LUA_FUNCTION(L_WetAdd)
{
	double x = LUA->GetNumber(1), y = LUA->GetNumber(2), z = LUA->GetNumber(3);
	double vol = LUA->GetNumber(4), radiusU = LUA->GetNumber(5);
	double now = LUA->GetNumber(6), tau = std::max(LUA->GetNumber(7), 1.0);
	double nz  = LUA->IsType(8, Type::Number) ? LUA->GetNumber(8) : 0.0;
	if (vol <= 0.0) return 0;

	double r = std::max(radiusU, std::sqrt(vol / (3.141592653589793 * 1.5)) * kUnitsPerMM);
	if (r <= kWetCell * 0.5 || nz < 0.7)
	{
		wetAddCell(makeWetKey((int)std::floor(x / kWetCell), (int)std::floor(y / kWetCell), (int)std::floor(z / kWetCell)), vol, now, tau);
		return 0;
	}
	r = std::min(r, kWetCell * 4.0);
	int n = (int)std::ceil(r / kWetCell);
	double lim2 = r * r + kWetCell * kWetCell * 0.5;
	int offsets[128][2];
	int cnt = 0;
	for (int i = -n; i <= n; i++)
	for (int j = -n; j <= n; j++)
	{
		if ((double)(i * i + j * j) * kWetCell * kWetCell <= lim2 && cnt < 128)
		{
			offsets[cnt][0] = i; offsets[cnt][1] = j; cnt++;
		}
	}
	if (cnt == 0) return 0;
	double share = vol / (double)cnt;
	int iz = (int)std::floor(z / kWetCell);
	for (int k = 0; k < cnt; k++)
	{
		int ix = (int)std::floor((x + offsets[k][0] * kWetCell) / kWetCell);
		int iy = (int)std::floor((y + offsets[k][1] * kWetCell) / kWetCell);
		wetAddCell(makeWetKey(ix, iy, iz), share, now, tau);
	}
	return 0;
}

// WetAt(x, y, z, now, tau) -> 0..1
LUA_FUNCTION(L_WetAt)
{
	double x = LUA->GetNumber(1), y = LUA->GetNumber(2), z = LUA->GetNumber(3);
	double now = LUA->GetNumber(4), tau = std::max(LUA->GetNumber(5), 1.0);
	LUA->PushNumber(wetQuery(x, y, z, now, tau));
	return 1;
}

LUA_FUNCTION(L_WetClear)
{
	std::memset(g_wet, 0, sizeof(g_wet));
	g_wetCount = 0;
	return 0;
}

// ---------------------------------------------------------------- Native Corpse Broadphase API
// CorpseSync(flatTable, countNums) where every 5 nums = listIdx, cx, cy, cz, r
LUA_FUNCTION(L_CorpseSync)
{
	g_corpses.clear();
	if (!LUA->IsType(1, Type::Table)) return 0;
	int nNums = (int)LUA->GetNumber(2);
	if (nNums < 5) return 0;
	g_corpses.reserve((size_t)(nNums / 5));
	for (int i = 1; i + 4 <= nNums; i += 5)
	{
		CorpseSphere cs;
		LUA->PushNumber(i);     LUA->GetTable(1); cs.listIdx = (int)LUA->GetNumber(-1); LUA->Pop();
		LUA->PushNumber(i + 1); LUA->GetTable(1); cs.cx      = LUA->GetNumber(-1);      LUA->Pop();
		LUA->PushNumber(i + 2); LUA->GetTable(1); cs.cy      = LUA->GetNumber(-1);      LUA->Pop();
		LUA->PushNumber(i + 3); LUA->GetTable(1); cs.cz      = LUA->GetNumber(-1);      LUA->Pop();
		LUA->PushNumber(i + 4); LUA->GetTable(1); double r   = LUA->GetNumber(-1);      LUA->Pop();
		cs.r2 = r * r;
		g_corpses.push_back(cs);
	}
	return 0;
}

// CorpseQuery(ax,ay,az, bx,by,bz, ignoreListIdx, outTbl) -> candidateCount
LUA_FUNCTION(L_CorpseQuery)
{
	const size_t nc = g_corpses.size();
	if (nc == 0) { LUA->PushNumber(0.0); return 1; }
	double ax = LUA->GetNumber(1), ay = LUA->GetNumber(2), az = LUA->GetNumber(3);
	double bx = LUA->GetNumber(4), by = LUA->GetNumber(5), bz = LUA->GetNumber(6);
	int ignoreIdx = (int)LUA->GetNumber(7);
	double dx = bx - ax, dy = by - ay, dz = bz - az;
	double len2 = dx * dx + dy * dy + dz * dz;
	if (len2 < 1e-6) { LUA->PushNumber(0.0); return 1; }
	double invLen2 = 1.0 / len2;

	int hits = 0;
	const bool hasOut = LUA->IsType(8, Type::Table);
	if (hasOut) LUA->Push(8);
	for (size_t i = 0; i < nc; i++)
	{
		const CorpseSphere& cs = g_corpses[i];
		if (cs.listIdx == ignoreIdx) continue;
		double t = ((cs.cx - ax) * dx + (cs.cy - ay) * dy + (cs.cz - az) * dz) * invLen2;
		if (t < 0.0) t = 0.0; else if (t > 1.0) t = 1.0;
		double px = ax + dx * t - cs.cx;
		double py = ay + dy * t - cs.cy;
		double pz = az + dz * t - cs.cz;
		if (px * px + py * py + pz * pz < cs.r2)
		{
			hits++;
			if (hasOut) setNum(LUA, hits, (double)cs.listIdx);
		}
	}
	if (hasOut) LUA->Pop();
	LUA->PushNumber((double)hits);
	return 1;
}

// ---------------------------------------------------------------- Native Fast Far-Drop Integrator
// FarStep(x,y,z, vx,vy,vz, r_mm, subDt, gz, steps) -> x,y,z, vx,vy,vz
LUA_FUNCTION(L_FarStep)
{
	double x = LUA->GetNumber(1), y = LUA->GetNumber(2), z = LUA->GetNumber(3);
	double vx = LUA->GetNumber(4), vy = LUA->GetNumber(5), vz = LUA->GetNumber(6);
	double r  = std::max(0.03, LUA->GetNumber(7));
	double dt = LUA->GetNumber(8);
	double gz = LUA->GetNumber(9);
	int steps = std::max(1, std::min(32, (int)LUA->GetNumber(10)));
	double ru = r * kUnitsPerMM;
	double dM = 2.0 * r * 0.001;
	double kb = 3.0 * kRhoAirOverBlood / (8.0 * ru);
	for (int s = 0; s < steps; s++)
	{
		double sp = std::sqrt(vx * vx + vy * vy + vz * vz);
		double k = std::exp(-kb * dragCd(sp * kMetersPerUnit, dM) * sp * dt);
		vx *= k; vy *= k; vz = vz * k + gz * dt;
		x += vx * dt; y += vy * dt; z += vz * dt;
	}
	LUA->PushNumber(x); LUA->PushNumber(y); LUA->PushNumber(z);
	LUA->PushNumber(vx); LUA->PushNumber(vy); LUA->PushNumber(vz);
	return 6;
}

// Stats() -> count, coalesced, broken, wetCells, corpses
LUA_FUNCTION(L_Stats)
{
	LUA->PushNumber((double)g_drops.size());
	LUA->PushNumber((double)g_statCoalesced);
	LUA->PushNumber((double)g_statBroken);
	LUA->PushNumber((double)g_wetCount);
	LUA->PushNumber((double)g_corpses.size());
	return 5;
}

GMOD_MODULE_OPEN()
{
	initAll();
	LUA->PushSpecial(SPECIAL_GLOB);
	LUA->CreateTable();
	LUA->PushCFunction(L_Version);     LUA->SetField(-2, "Version");
	LUA->PushCFunction(L_Spawn);       LUA->SetField(-2, "Spawn");
	LUA->PushCFunction(L_Step);        LUA->SetField(-2, "Step");
	LUA->PushCFunction(L_Segments);    LUA->SetField(-2, "Segments");
	LUA->PushCFunction(L_Hit);         LUA->SetField(-2, "Hit");
	LUA->PushCFunction(L_Kill);        LUA->SetField(-2, "Kill");
	LUA->PushCFunction(L_RenderData);  LUA->SetField(-2, "RenderData");
	LUA->PushCFunction(L_Count);       LUA->SetField(-2, "Count");
	LUA->PushCFunction(L_Clear);       LUA->SetField(-2, "Clear");
	LUA->PushCFunction(L_WetAdd);      LUA->SetField(-2, "WetAdd");
	LUA->PushCFunction(L_WetAt);       LUA->SetField(-2, "WetAt");
	LUA->PushCFunction(L_WetClear);    LUA->SetField(-2, "WetClear");
	LUA->PushCFunction(L_CorpseSync);  LUA->SetField(-2, "CorpseSync");
	LUA->PushCFunction(L_CorpseQuery); LUA->SetField(-2, "CorpseQuery");
	LUA->PushCFunction(L_FarStep);     LUA->SetField(-2, "FarStep");
	LUA->PushCFunction(L_Stats);       LUA->SetField(-2, "Stats");
	LUA->SetField(-2, "ghm_physblood");
	LUA->Pop();
	return 0;
}

GMOD_MODULE_CLOSE()
{
	g_drops.clear();
	g_born.clear();
	g_corpses.clear();
	return 0;
}
