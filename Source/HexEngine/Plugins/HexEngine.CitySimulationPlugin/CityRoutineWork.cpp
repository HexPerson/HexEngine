// Work stations: what people do at a venue between arriving and leaving.
//
// Staff go to the places a job happens - the till, the counter, the cooker, a
// desk, a conveyor or rack, a shelf to stock - and stay there a while, facing
// it; now and then they take a break at a water cooler. Visitors browse
// shelves, fridges and displays. Stations are found from the venue's own
// furniture meshes (by name) the first time somebody arrives, so no authoring
// is needed; each stand point is checked against the navmesh on first use.

#include "CityRoutineSystemComponent.hpp"
#include "PlaceOfWorkComponent.hpp"
#include "RoutineAgentComponent.hpp"
#include <HexEngine.Core/Entity/Component/NavigationComponent.hpp>
#include <HexEngine.Core/Entity/Component/StaticMeshComponent.hpp>
#include <HexEngine.Core/Entity/Component/Transform.hpp>
#include <HexEngine.Core/Entity/Entity.hpp>
#include <HexEngine.Core/Scene/Scene.hpp>
#include <HexEngine.Core/Scene/Mesh.hpp>
#include <HexEngine.Core/Environment/LogFile.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <functional>

namespace
{
	float WorkRand01(uint32_t& s)
	{
		s ^= s << 13; s ^= s >> 17; s ^= s << 5;
		return (s & 0xFFFFFF) / (float)0x1000000;
	}

	float FlatDistance2(const math::Vector3& a, const math::Vector3& b)
	{
		const float dx = a.x - b.x, dz = a.z - b.z;
		return dx * dx + dz * dz;
	}

	bool Has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }

	enum StationKind : uint32_t { kNone = 0, kStaff = 1, kVisitor = 2, kBreak = 4 };

	// What a furniture mesh is for, from its file name (Synty / kit naming).
	uint32_t Classify(const std::string& lowerName)
	{
		// Never stations: building shells, seating (the sit system has those),
		// lights, plants and dressing.
		static const char* kSkip[] = { "sm_bldg", "rise_", "chair", "stool", "sofa", "bench", "booth", "seat", "light",
			"plant", "rug", "picture", "wall", "floor", "ceiling", "window", "door", "sign", "pipe", "rangehood",
			"items_plate", "fittingroom", "attachment", "character" };
		for (const char* w : kSkip)
			if (Has(lowerName, w))
				return kNone;

		if (Has(lowerName, "waterdispenser") || Has(lowerName, "watercooler") || Has(lowerName, "vending"))
			return kBreak;

		uint32_t kind = kNone;
		static const char* kStaffWords[] = { "counter", "cashregister", "checkout", "kitchen_range", "grill", "kitchen_sink",
			"coffeemachine", "table_staff", "desk", "laptop", "computer", "conveyor", "toolbox", "autorepair", "workbench",
			"machine", "office_file", "printer", "carton_box", "pallet", "warehouse_rack", "locker" };
		for (const char* w : kStaffWords)
			if (Has(lowerName, w))
				kind |= kStaff;

		static const char* kVisitorWords[] = { "display", "shelves", "shelf", "fridge", "freezer", "clothes", "magazine",
			"book", "arcade", "atm" };
		for (const char* w : kVisitorWords)
			if (Has(lowerName, w))
				kind |= kVisitor | kStaff;	// staff stock / tidy them too

		// Cars in a showroom or a garage: mechanics work on them, buyers look.
		if (Has(lowerName, "sm_vehicle_land"))
			kind |= kStaff | kVisitor;
		return kind;
	}

	struct Furniture
	{
		uint32_t kind = kNone;
		math::Vector3 centre;
		math::Vector3 thin, wide;	// horizontal unit axes (thin = the faces people stand at)
		float halfThin = 0.0f, halfWide = 0.0f;
		float minY = 0.0f;
	};

	void CollectFurniture(HexEngine::Entity* e, const math::Vector3& entry, float radius, std::vector<Furniture>& out, int32_t& unloaded)
	{
		for (HexEngine::Entity* child : e->GetChildren())
		{
			if (child == nullptr || child->IsPendingDeletion())
				continue;
			CollectFurniture(child, entry, radius, out, unloaded);
			if (child->HasFlag(HexEngine::EntityFlags::DoNotRender))
				continue;
			auto* smc = child->GetComponent<HexEngine::StaticMeshComponent>();
			if (smc == nullptr)
				continue;
			auto mesh = smc->GetMesh();
			if (mesh == nullptr)
			{
				++unloaded;
				continue;
			}
			std::string name = mesh->GetFileSystemPath().filename().string();
			for (auto& c : name)
				c = (char)std::tolower((unsigned char)c);
			const uint32_t kind = Classify(name);
			if (kind == kNone)
				continue;

			const math::Matrix world = child->GetWorldTM();
			const auto& box = mesh->GetAABB();
			Furniture f;
			f.kind = kind;
			f.centre = math::Vector3::Transform(math::Vector3(box.Center.x, box.Center.y, box.Center.z), world);
			if (FlatDistance2(f.centre, entry) > radius * radius || std::fabs(f.centre.y - entry.y) > 25.0f)
				continue;

			// World-space half sizes along the mesh's own horizontal axes.
			math::Vector3 ax = math::Vector3::TransformNormal(math::Vector3(1.0f, 0.0f, 0.0f), world);
			math::Vector3 az = math::Vector3::TransformNormal(math::Vector3(0.0f, 0.0f, 1.0f), world);
			ax.y = 0.0f;
			az.y = 0.0f;
			const float hx = box.Extents.x * ax.Length();
			const float hz = box.Extents.z * az.Length();
			if (ax.LengthSquared() < 1e-8f || az.LengthSquared() < 1e-8f)
				continue;
			ax.Normalize();
			az.Normalize();
			if (hx < hz) { f.thin = ax; f.halfThin = hx; f.wide = az; f.halfWide = hz; }
			else         { f.thin = az; f.halfThin = hz; f.wide = ax; f.halfWide = hx; }
			if (f.halfWide > 6.0f)
				continue;	// a whole room's worth of mesh: not a place to stand at

			// Lowest point: the mesh's bounds corners through the world matrix.
			dx::XMFLOAT3 corners[dx::BoundingBox::CORNER_COUNT];
			box.GetCorners(corners);
			f.minY = 1e9f;
			for (const auto& c : corners)
				f.minY = std::min(f.minY, math::Vector3::Transform(math::Vector3(c.x, c.y, c.z), world).y);
			out.push_back(f);
		}
	}
}

bool CityRoutineSystemComponent::BuildVenueStations(RoutineAgentComponent* agent, HexEngine::Entity* venue, VenueStations& out, bool finalAttempt)
{
	(void)agent;
	auto* pow = venue->GetComponent<PlaceOfWorkComponent>();
	math::Vector3 entry = venue->GetWorldTM().Translation();
	if (pow != nullptr)
		ResolveAnchorPosition(pow->ResolveEntryWaypointName(), entry);

	std::vector<Furniture> furniture;
	int32_t unloaded = 0;
	CollectFurniture(venue, entry, _stationSearchRadius, furniture, unloaded);
	if (unloaded > 0 && !finalAttempt)
		return false;	// meshes still streaming in: try again shortly

	// Spread the picks over the venue (a supermarket has 130 displays): shuffle,
	// then keep stand points apart and cap each kind.
	uint32_t rng = 0x2545F491u ^ (uint32_t)std::hash<std::string>{}(venue->GetName());
	for (size_t i = furniture.size(); i > 1; --i)
		std::swap(furniture[i - 1], furniture[(size_t)(WorkRand01(rng) * (float)i) % i]);
	// Staff stations first, so the cap never squeezes them out.
	std::stable_sort(furniture.begin(), furniture.end(), [](const Furniture& a, const Furniture& b)
	{
		return (a.kind & kVisitor) == 0 && (b.kind & kVisitor) != 0;
	});

	constexpr int32_t kMaxStaff = 24, kMaxVisitor = 24, kMaxBreak = 3;
	int32_t staffCount = 0, visitorCount = 0, breakCount = 0;
	out.stations.clear();
	for (const Furniture& f : furniture)
	{
		const bool isBreak = (f.kind & kBreak) != 0;
		const bool isVisitor = (f.kind & kVisitor) != 0;
		if (isBreak ? breakCount >= kMaxBreak : (isVisitor ? visitorCount >= kMaxVisitor : staffCount >= kMaxStaff))
			continue;

		// Things standing on a counter (a till, a coffee machine): the person stands
		// on the floor below, not at the counter top.
		float floorY = f.minY;
		if (floorY - entry.y > 0.3f && floorY - entry.y < 1.6f)
			floorY = entry.y;

		// Stand at one of the long faces: staff behind (the face away from the
		// entrance), visitors in front. The other face is the fallback.
		const float off = f.halfThin + 0.55f;
		math::Vector3 a = f.centre + f.thin * off;
		math::Vector3 b = f.centre - f.thin * off;
		a.y = floorY;
		b.y = floorY;
		const bool aFarther = FlatDistance2(a, entry) > FlatDistance2(b, entry);
		const bool staffSide = (f.kind & kStaff) != 0 && !isVisitor;
		WorkStation st;
		st.stand = (staffSide == aFarther) ? a : b;
		st.alt = (staffSide == aFarther) ? b : a;
		st.hasAlt = true;
		st.target = f.centre;
		st.staff = (f.kind & (kStaff | kBreak)) != 0;
		st.visitor = isVisitor;
		st.breakSpot = isBreak;

		bool crowded = false;
		for (const auto& other : out.stations)
			if (FlatDistance2(other.stand, st.stand) < 1.2f * 1.2f && std::fabs(other.stand.y - st.stand.y) < 1.0f)
			{
				crowded = true;
				break;
			}
		if (crowded)
			continue;
		out.stations.push_back(st);
		if (isBreak) ++breakCount;
		else if (isVisitor) ++visitorCount;
		else ++staffCount;
	}
	if (_stationDebugLog)
		LOG_INFO("CityRoutineSystem: venue '%s': %d staff, %d visitor, %d break stations (%d furniture meshes, %d unloaded)",
			venue->GetName().c_str(), staffCount, visitorCount, breakCount, (int32_t)furniture.size(), unloaded);
	return true;
}

CityRoutineSystemComponent::VenueStations* CityRoutineSystemComponent::GetVenueStations(RoutineAgentComponent* agent, const std::string& venueName, float frameTime)
{
	if (!_workStations || venueName.empty())
		return nullptr;
	auto& vs = _venueStations[venueName];
	if (vs.built)
		return &vs;
	vs.retryTimer -= frameTime;
	if (vs.retryTimer > 0.0f)
		return nullptr;
	vs.retryTimer = 3.0f;
	auto* scene = agent->GetEntity()->GetScene();
	auto* venue = scene != nullptr ? scene->GetEntityByName(venueName) : nullptr;
	if (venue == nullptr)
		return nullptr;
	++vs.scanAttempts;
	vs.built = BuildVenueStations(agent, venue, vs, vs.scanAttempts >= 5);
	return vs.built ? &vs : nullptr;
}

void CityRoutineSystemComponent::ReleaseStation(const std::string& agentName, OnSiteState& state)
{
	if (state.station >= 0)
	{
		auto it = _venueStations.find(state.venue);
		if (it != _venueStations.end() && state.station < (int32_t)it->second.stations.size())
		{
			auto& st = it->second.stations[state.station];
			if (st.claimedBy == agentName)
				st.claimedBy.clear();
		}
	}
	state.station = -1;
	state.atStation = false;
	state.turnTimer = 0.0f;
}

bool CityRoutineSystemComponent::BeginStationVisit(RoutineAgentComponent* agent, OnSiteState& state)
{
	auto* entity = agent->GetEntity();
	auto* scene = entity->GetScene();
	auto* nav = entity->GetComponent<HexEngine::NavigationComponent>();
	if (scene == nullptr || nav == nullptr)
		return false;
	VenueStations* vs = GetVenueStations(agent, state.venue, 0.0f);
	if (vs == nullptr || vs->stations.empty())
		return false;

	const std::string& me = entity->GetName();
	const math::Vector3 from = entity->GetWorldTM().Translation();
	// Held for a job (someone is coming to collect / deliver): stay near the
	// entrance on the ground floor, where the player will look for them.
	const bool held = agent->IsHeldAtVenue();
	const bool takeBreak = state.staff && WorkRand01(_stationRng) < _stationBreakChance;
	// Staff mostly work at the staff-only stations (till, cooker, desk), sometimes
	// at the shelves.
	const bool staffOnlyFirst = state.staff && WorkRand01(_stationRng) < 0.7f;

	auto isFree = [&](const WorkStation& st, int32_t index)
	{
		if (st.claimedBy.empty() || st.claimedBy == me)
			return true;
		// A claim whose holder left the venue / moved on is stale.
		auto other = _onSiteStates.find(st.claimedBy);
		return other == _onSiteStates.end() || other->second.venue != state.venue || other->second.station != index;
	};

	std::vector<std::pair<float, int32_t>> candidates;
	for (int pass = 0; pass < 2 && candidates.empty(); ++pass)
	{
		for (int32_t i = 0; i < (int32_t)vs->stations.size(); ++i)
		{
			const WorkStation& st = vs->stations[i];
			if (st.bad || i == state.station || !isFree(st, i))
				continue;
			if (st.breakSpot != takeBreak && pass == 0)
				continue;
			if (st.breakSpot && !state.staff)
				continue;
			if (state.staff)
			{
				if (!st.staff)
					continue;
				if (pass == 0 && staffOnlyFirst && st.visitor && !st.breakSpot)
					continue;
			}
			else if (!st.visitor)
				continue;
			if (held && (FlatDistance2(st.stand, state.anchor) > 15.0f * 15.0f || std::fabs(st.stand.y - state.anchor.y) > 1.5f))
				continue;
			candidates.push_back({ FlatDistance2(st.stand, from) + std::fabs(st.stand.y - from.y) * 40.0f, i });
		}
	}
	if (candidates.empty())
		return false;
	std::sort(candidates.begin(), candidates.end());

	// A random one of the nearest few, then check it can be walked to (both faces).
	for (int32_t attempt = 0; attempt < 3 && !candidates.empty(); ++attempt)
	{
		const size_t window = std::min<size_t>(candidates.size(), 6);
		const size_t k = std::min(window - 1, (size_t)(WorkRand01(_stationRng) * (float)window));
		const int32_t index = candidates[k].second;
		candidates.erase(candidates.begin() + k);
		WorkStation& st = vs->stations[index];

		for (int side = 0; side < (st.hasAlt ? 2 : 1); ++side)
		{
			const math::Vector3 to = side == 0 ? st.stand : st.alt;
			nav->ClearPath();
			nav->FindPath(scene->GetNavMeshId(), from, to, 5.0f);
			if (!nav->HasPath() || nav->IsPathPartial())
				continue;
			const auto& pts = nav->GetPathPoints();
			if (pts.empty())
				continue;
			const math::Vector3 end = pts.back();
			float length = 0.0f;
			math::Vector3 prev = from;
			for (const auto& p : pts) { length += (p - prev).Length(); prev = p; }
			if (FlatDistance2(end, to) > 0.6f * 0.6f || std::fabs(end.y - to.y) > 0.9f || length > 90.0f)
				continue;

			// This face works: it is the stand point from now on.
			st.stand = end;
			st.hasAlt = false;
			st.claimedBy = me;
			ReleaseStation(me, state);
			state.station = index;
			state.atStation = false;
			state.walking = true;
			state.walkSeconds = 0.0f;
			state.pickFailures = 0;
			if (agent->GetWalkSpeed() > 0.0f)
				nav->SetMovementSpeed(agent->GetWalkSpeed() * 0.85f);
			agent->ConsumeNavigationReached();
			return true;
		}
		nav->ClearPath();
		st.bad = true;	// neither face can be reached: skip it from now on
		if (_stationDebugLog)
			LOG_INFO("CityRoutineSystem: station %d at '%s' unreachable for '%s'", index, state.venue.c_str(), me.c_str());
	}
	return false;
}
