// Occupied homes: while a resident is in, the home's outside doors are locked.
// Using one knocks or rings the bell instead of opening it; a resident who is in
// walks to the door, opens it and stands in the doorway (where the player can
// talk to them), then shuts it and goes back once the player leaves.

#include "CityRoutineSystemComponent.hpp"
#include "ResidenceComponent.hpp"
#include "RoutineAgentComponent.hpp"
#include <HexEngine.Core/Entity/Component/DoorComponent.hpp>
#include <HexEngine.Core/Entity/Component/NavigationComponent.hpp>
#include <HexEngine.Core/Entity/Component/StaticMeshComponent.hpp>
#include <HexEngine.Core/Entity/Component/Camera.hpp>
#include <HexEngine.Core/Entity/Component/Transform.hpp>
#include <HexEngine.Core/Entity/Entity.hpp>
#include <HexEngine.Core/Scene/Scene.hpp>
#include <HexEngine.Core/Scene/Mesh.hpp>
#include <HexEngine.Core/Audio/AudioManager.hpp>
#include <HexEngine.Core/Audio/SoundEffect.hpp>
#include <HexEngine.Core/Environment/IEnvironment.hpp>
#include <HexEngine.Core/Environment/LogFile.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>

namespace
{
	std::string Lower(std::string s)
	{
		for (auto& c : s)
			c = (char)std::tolower((unsigned char)c);
		return s;
	}

	bool HasAny(const std::string& lowerText, std::initializer_list<const char*> words)
	{
		for (const char* w : words)
			if (lowerText.find(w) != std::string::npos)
				return true;
		return false;
	}

	float DoorRand01(uint32_t& s)
	{
		s ^= s << 13; s ^= s >> 17; s ^= s << 5;
		return (s & 0xFFFFFF) / (float)0x1000000;
	}

	float FlatDist(const math::Vector3& a, const math::Vector3& b)
	{
		const float dx = a.x - b.x, dz = a.z - b.z;
		return std::sqrt(dx * dx + dz * dz);
	}

	float StableHash01(const std::string& text)
	{
		uint32_t h = 2166136261u;
		for (char c : text) { h ^= (uint8_t)c; h *= 16777619u; }
		return (h & 0xFFFFFF) / (float)0x1000000;
	}

	void CollectDoors(HexEngine::Entity* e, std::vector<HexEngine::DoorComponent*>& out)
	{
		for (HexEngine::Entity* child : e->GetChildren())
		{
			if (child == nullptr || child->IsPendingDeletion())
				continue;
			if (auto* door = child->GetComponent<HexEngine::DoorComponent>())
				out.push_back(door);
			CollectDoors(child, out);
		}
	}

	bool PlayerPosition(HexEngine::Scene* scene, math::Vector3& out)
	{
		auto* cam = scene != nullptr ? scene->GetMainCamera() : nullptr;
		if (cam == nullptr || cam->GetEntity() == nullptr)
			return false;
		out = cam->GetEntity()->GetWorldTM().Translation();
		return true;
	}

	bool IsNight(float hour) { return hour >= 23.0f || hour < 7.0f; }

	// "Press E to open" -> "Press E to knock". Keeps whatever key the prompt names.
	std::string LockedPrompt(const std::string& authored, bool bell)
	{
		const char* verb = bell ? "ring the doorbell" : "knock";
		const size_t to = authored.find(" to ");
		if (to != std::string::npos)
			return authored.substr(0, to + 4) + verb;
		return std::string("Press E to ") + verb;
	}
}

void CityRoutineSystemComponent::BuildHomeDoors(HexEngine::Scene* scene)
{
	_homeDoors.clear();
	++_homeDoorBuildAttempts;
	const bool finalAttempt = _homeDoorBuildAttempts >= 10;

	std::vector<ResidenceComponent*> residences;
	scene->GetComponents<ResidenceComponent>(residences);
	for (auto* res : residences)
	{
		auto* home = res != nullptr ? res->GetEntity() : nullptr;
		if (home == nullptr || home->IsPendingDeletion())
			continue;

		math::Vector3 entry;
		if (!ResolveAnchorPosition(res->ResolveEntryWaypointName(), entry))
			continue;	// no way to tell inside from outside

		std::vector<HexEngine::DoorComponent*> doors;
		CollectDoors(home, doors);
		if (doors.empty())
			continue;

		struct Leaf { HexEngine::DoorComponent* door; math::Vector3 centre; math::Vector3 thin; std::string lname; };
		std::vector<Leaf> leaves;
		for (auto* door : doors)
		{
			auto* e = door->GetEntity();
			const math::Matrix world = e->GetWorldTM();
			Leaf leaf{ door, world.Translation(), math::Vector3::Zero, Lower(door->GetInteractableName()) };
			auto* smc = e->GetComponent<HexEngine::StaticMeshComponent>();
			auto mesh = smc != nullptr ? smc->GetMesh() : nullptr;
			if (mesh == nullptr && smc != nullptr && !finalAttempt)
				return;	// meshes still streaming in: try the whole build again shortly
			if (mesh != nullptr)
			{
				const auto& box = mesh->GetAABB();
				leaf.centre = math::Vector3::Transform(math::Vector3(box.Center.x, box.Center.y, box.Center.z), world);
				// The leaf's thin horizontal axis is the doorway's normal.
				const math::Vector3 axis = box.Extents.x < box.Extents.z ? math::Vector3(1.0f, 0.0f, 0.0f) : math::Vector3(0.0f, 0.0f, 1.0f);
				leaf.thin = math::Vector3::TransformNormal(axis, world);
			}
			leaves.push_back(std::move(leaf));
		}

		// The home's outside doors: named like one, or the door nearest the entry
		// point (and its partner leaf, for double doors).
		size_t nearest = 0;
		for (size_t i = 1; i < leaves.size(); ++i)
			if (FlatDist(leaves[i].centre, entry) < FlatDist(leaves[nearest].centre, entry))
				nearest = i;
		for (size_t i = 0; i < leaves.size(); ++i)
		{
			const Leaf& leaf = leaves[i];
			const bool interior = HasAny(leaf.lname, { "bed", "bath", "shower", "study", "flat", "wc", "toilet", "closet", "wardrobe", "cupboard", "utility" });
			const bool outside = HasAny(leaf.lname, { "front", "back", "garden", "lobby", "entrance", "main", "garage", "patio", "side" });
			const bool nearEntry = i == nearest || FlatDist(leaf.centre, leaves[nearest].centre) < 2.5f;
			if (interior || (!outside && !nearEntry))
				continue;

			HomeDoor hd;
			hd.residence = home->GetName();
			hd.door = leaf.door->GetEntity()->GetName();
			hd.centre = leaf.centre;
			hd.floorY = entry.y;

			math::Vector3 n = leaf.thin;
			n.y = 0.0f;
			math::Vector3 toEntry = entry - leaf.centre;
			toEntry.y = 0.0f;
			if (n.LengthSquared() < 1e-6f || std::fabs(n.Dot(toEntry)) < 0.2f * toEntry.Length())
				n = toEntry;	// no mesh, or the entry point sits in the doorway's plane
			if (n.LengthSquared() < 1e-6f)
				continue;
			n.Normalize();
			if (n.Dot(toEntry) < 0.0f)
				n = -n;
			hd.inward = n;

			// Back and garden doors get a knock; front doors and lobbies a bell in
			// most homes (stable per home, so the same house always rings).
			const bool backish = HasAny(leaf.lname, { "back", "garden", "patio", "garage", "side" });
			hd.bell = !backish && StableHash01(hd.residence) < _doorBellShare;
			_homeDoors.push_back(std::move(hd));
		}
	}
	_homeDoorsBuilt = true;
	LOG_INFO("CityRoutineSystem: %d home doors lock while their residents are in", (int32_t)_homeDoors.size());
}

void CityRoutineSystemComponent::ClearHomeDoorLocks()
{
	auto* scene = GetEntity() != nullptr ? GetEntity()->GetScene() : nullptr;
	if (scene != nullptr)
	{
		for (const auto& name : _lockedDoors)
			if (auto* e = scene->GetEntityByName(name))
				if (auto* door = e->GetComponent<HexEngine::DoorComponent>())
					door->ClearLock();
	}
	_lockedDoors.clear();
}

void CityRoutineSystemComponent::PlayDoorCue(const std::string& paths, const math::Vector3& at, float volume)
{
	if (paths.empty() || HexEngine::g_pEnv == nullptr || HexEngine::g_pEnv->_audioManager == nullptr)
		return;
	std::vector<std::string> takes;
	size_t start = 0;
	while (start <= paths.size())
	{
		size_t end = paths.find(',', start);
		if (end == std::string::npos)
			end = paths.size();
		std::string t = paths.substr(start, end - start);
		t.erase(0, t.find_first_not_of(" \t"));
		t.erase(t.find_last_not_of(" \t") + 1);
		if (!t.empty())
			takes.push_back(std::move(t));
		start = end + 1;
	}
	if (takes.empty())
		return;

	_doorCueVoices.erase(std::remove_if(_doorCueVoices.begin(), _doorCueVoices.end(),
		[](const std::shared_ptr<HexEngine::SoundEffect>& s) { return s == nullptr || !s->IsPlaying(); }), _doorCueVoices.end());

	const size_t pick = std::min(takes.size() - 1, (size_t)(DoorRand01(_doorRng) * (float)takes.size()));
	auto source = HexEngine::SoundEffect::Create(takes[pick]);
	if (source == nullptr)
		return;
	auto voice = source->CreatePlaybackClone();
	if (voice == nullptr)
		return;
	voice->SetVolume(volume);
	voice->SetPitch((DoorRand01(_doorRng) - 0.5f) * 0.06f);
	voice->SetRadius(18.0f);
	HexEngine::g_pEnv->_audioManager->Play(voice, at);
	_doorCueVoices.push_back(std::move(voice));
}

void CityRoutineSystemComponent::OnHomeDoorKnock(const std::string& doorName, float simulationHour)
{
	auto* scene = GetEntity() != nullptr ? GetEntity()->GetScene() : nullptr;
	if (scene == nullptr)
		return;
	size_t index = _homeDoors.size();
	for (size_t i = 0; i < _homeDoors.size(); ++i)
		if (_homeDoors[i].door == doorName)
		{
			index = i;
			break;
		}
	if (index == _homeDoors.size())
		return;
	const HomeDoor& hd = _homeDoors[index];

	PlayDoorCue(hd.bell ? _doorBellSounds : _doorKnockSounds, hd.centre, _doorCueVolume);

	// Someone is already on their way (knocking again only hurries nobody).
	if (_doorAnswers.count(doorName) != 0)
		return;

	// The resident nearest the door who is free to come.
	auto occ = _homeOccupants.find(hd.residence);
	if (occ == _homeOccupants.end())
		return;
	RoutineAgentComponent* best = nullptr;
	float bestDist = 1e9f;
	for (const auto& name : occ->second)
	{
		auto* e = scene->GetEntityByName(name);
		auto* agent = e != nullptr ? e->GetComponent<RoutineAgentComponent>() : nullptr;
		if (agent == nullptr || agent->IsConversationPaused() || IsSitting(agent))
			continue;
		bool busy = false;
		for (const auto& kv : _doorAnswers)
			if (kv.second.agent == name)
				busy = true;
		if (busy)
			continue;
		const float d = FlatDist(e->GetWorldTM().Translation(), hd.centre);
		if (d < bestDist)
		{
			bestDist = d;
			best = agent;
		}
	}
	if (best == nullptr)
		return;

	DoorAnswer answer;
	answer.homeDoor = index;
	answer.agent = best->GetEntity()->GetName();
	answer.delay = _answerDelayMin + DoorRand01(_doorRng) * std::max(0.0f, _answerDelayMax - _answerDelayMin);
	if (IsNight(simulationHour))
		answer.delay += _answerNightExtra * (0.6f + 0.4f * DoorRand01(_doorRng));
	answer.spot = hd.centre + hd.inward * 0.95f;
	answer.spot.y = hd.floorY;
	answer.returnSpot = best->GetEntity()->GetWorldTM().Translation();
	_doorAnswers[doorName] = answer;
}

void CityRoutineSystemComponent::EndDoorAnswer(DoorAnswer& answer, bool walkBack)
{
	auto* scene = GetEntity() != nullptr ? GetEntity()->GetScene() : nullptr;
	auto* e = scene != nullptr ? scene->GetEntityByName(answer.agent) : nullptr;
	auto* agent = e != nullptr ? e->GetComponent<RoutineAgentComponent>() : nullptr;
	if (agent != nullptr && walkBack && !agent->GetActiveTask().has_value() &&
		FlatDist(e->GetWorldTM().Translation(), answer.returnSpot) > 1.0f &&
		(agent->ConsumeNavigationReached(), BeginWalkToPosition(agent, answer.returnSpot)))
	{
		answer.phase = DoorAnswer::Phase::Returning;
		answer.timer = 0.0f;
		return;
	}
	if (agent != nullptr)
		if (auto* nav = e->GetComponent<HexEngine::NavigationComponent>(); nav != nullptr && !agent->GetActiveTask().has_value())
			nav->ClearPath();
	answer.agent.clear();	// marks the answer for removal
}

void CityRoutineSystemComponent::UpdateHomeDoors(float frameTime, float simulationHour)
{
	auto* scene = GetEntity() != nullptr ? GetEntity()->GetScene() : nullptr;
	if (scene == nullptr)
		return;
	_lastHour = simulationHour;

	if (!_lockOccupiedHomes)
	{
		if (!_lockedDoors.empty())
			ClearHomeDoorLocks();
		_doorAnswers.clear();
		return;
	}
	if (!_homeDoorsBuilt)
	{
		_homeDoorTimer -= frameTime;
		if (_homeDoorTimer > 0.0f)
			return;
		_homeDoorTimer = 2.0f;
		BuildHomeDoors(scene);
		if (!_homeDoorsBuilt)
			return;
	}

	math::Vector3 player;
	const bool hasPlayer = PlayerPosition(scene, player);

	auto resolveDoor = [&](const std::string& name) -> HexEngine::DoorComponent*
	{
		auto* e = scene->GetEntityByName(name);
		return (e != nullptr && !e->IsPendingDeletion()) ? e->GetComponent<HexEngine::DoorComponent>() : nullptr;
	};

	// ---- Who is in, and which doors are locked (a few times a second) ----
	_homeDoorTimer -= frameTime;
	if (_homeDoorTimer <= 0.0f)
	{
		_homeDoorTimer = 0.25f;
		_homeOccupants.clear();
		std::vector<RoutineAgentComponent*> agents;
		scene->GetComponents<RoutineAgentComponent>(agents);
		for (auto* agent : agents)
		{
			auto* e = agent != nullptr ? agent->GetEntity() : nullptr;
			if (e == nullptr || e->IsPendingDeletion() || e->HasFlag(HexEngine::EntityFlags::DoNotRender))
				continue;
			const auto& home = agent->GetHomeEntityName();
			if (home.empty() || agent->GetSettledVenueName() != home || agent->GetActiveTask().has_value())
				continue;
			_homeOccupants[home].push_back(e->GetName());
		}

		for (const HomeDoor& hd : _homeDoors)
		{
			auto* door = resolveDoor(hd.door);
			if (door == nullptr)
				continue;
			// Locked while someone is in - but never against a player who is
			// already inside (or standing in the doorway), and not while it is
			// being answered.
			const bool occupied = _homeOccupants.count(hd.residence) != 0;
			const bool playerInside = hasPlayer && (player - hd.centre).Dot(hd.inward) > -0.1f;
			auto answer = _doorAnswers.find(hd.door);
			const bool answering = answer != _doorAnswers.end() &&
				(answer->second.phase == DoorAnswer::Phase::Open || door->IsDoorOpen());
			const bool lock = occupied && !playerInside && !answering;

			const bool ours = _lockedDoors.count(hd.door) != 0;
			if (lock && !ours)
			{
				const std::string doorName = hd.door;
				door->SetLock(LockedPrompt(door->GetPrompt(), hd.bell),
					[this, doorName](HexEngine::DoorComponent*) { OnHomeDoorKnock(doorName, _lastHour); });
				_lockedDoors.insert(hd.door);
			}
			else if (!lock && ours)
			{
				door->ClearLock();
				_lockedDoors.erase(hd.door);
			}
		}
	}

	// ---- Answers in progress ----
	if (_homeDoors.empty())
		_doorAnswers.clear();
	for (auto it = _doorAnswers.begin(); it != _doorAnswers.end();)
	{
		DoorAnswer& answer = it->second;
		const HomeDoor& hd = _homeDoors[std::min(answer.homeDoor, _homeDoors.size() - 1)];
		auto* door = resolveDoor(hd.door);
		auto* e = answer.agent.empty() ? nullptr : scene->GetEntityByName(answer.agent);
		auto* agent = e != nullptr ? e->GetComponent<RoutineAgentComponent>() : nullptr;
		auto* nav = e != nullptr ? e->GetComponent<HexEngine::NavigationComponent>() : nullptr;
		answer.timer += frameTime;

		// Gone, left the house (a new schedule block) or busy elsewhere: drop it.
		// A door they had opened is shut behind them.
		const bool stillHome = agent != nullptr && !agent->GetActiveTask().has_value() &&
			agent->GetSettledVenueName() == hd.residence && !e->HasFlag(HexEngine::EntityFlags::DoNotRender);
		if (door == nullptr || !stillHome)
		{
			if (door != nullptr && answer.phase == DoorAnswer::Phase::Open && door->IsDoorOpen())
				door->Close();
			it = _doorAnswers.erase(it);
			continue;
		}
		// Talking to the player: everything waits.
		if (agent->IsConversationPaused())
		{
			answer.playerAway = 0.0f;
			++it;
			continue;
		}

		switch (answer.phase)
		{
		case DoorAnswer::Phase::Waiting:
			if (answer.timer >= answer.delay)
			{
				answer.timer = 0.0f;
				agent->ConsumeNavigationReached();
				if (FlatDist(e->GetWorldTM().Translation(), answer.spot) > 0.6f && BeginWalkToPosition(agent, answer.spot))
					answer.phase = DoorAnswer::Phase::Walking;
				else if (FlatDist(e->GetWorldTM().Translation(), hd.centre) < 3.5f)
					answer.phase = DoorAnswer::Phase::Walking;	// already by the door: open straight away
				else
				{
					answer.agent.clear();	// can't get there (navmesh pocket): nobody comes
					break;
				}
			}
			break;

		case DoorAnswer::Phase::Walking:
		{
			const math::Vector3 pos = e->GetWorldTM().Translation();
			const bool arrived = FlatDist(pos, answer.spot) < 0.6f || agent->ConsumeNavigationReached() ||
				nav == nullptr || !nav->HasPath();
			if (!arrived && answer.timer < 20.0f)
				break;
			if (FlatDist(pos, hd.centre) > 3.5f)
			{
				answer.agent.clear();	// never made it to the door
				break;
			}
			if (nav != nullptr)
				nav->ClearPath();
			// Face out of the door, then open it.
			const math::Vector3 out = -hd.inward;
			e->ForceRotation(math::Quaternion::CreateFromYawPitchRoll(std::atan2(out.x, out.z), 0.0f, 0.0f));
			door->ClearLock();
			_lockedDoors.erase(hd.door);
			door->Open();
			answer.phase = DoorAnswer::Phase::Open;
			answer.timer = 0.0f;
			answer.playerAway = 0.0f;
			break;
		}

		case DoorAnswer::Phase::Open:
		{
			// The player shut it: back inside.
			if (!door->IsDoorOpen())
			{
				EndDoorAnswer(answer, true);
				break;
			}
			const float playerDist = hasPlayer ? FlatDist(player, hd.centre) : 1e9f;
			answer.playerAway = playerDist > 5.0f ? answer.playerAway + frameTime : 0.0f;
			if (answer.playerAway < 3.0f && answer.timer < _answerHoldSeconds)
				break;
			// Don't shut it on someone standing in the doorway.
			if (playerDist < 1.2f)
				break;
			door->Close();
			EndDoorAnswer(answer, true);
			break;
		}

		case DoorAnswer::Phase::Returning:
		{
			const bool back = FlatDist(e->GetWorldTM().Translation(), answer.returnSpot) < 0.8f ||
				agent->ConsumeNavigationReached() || nav == nullptr || !nav->HasPath() || answer.timer > 20.0f;
			if (back)
				EndDoorAnswer(answer, false);
			break;
		}
		}

		if (answer.agent.empty())
			it = _doorAnswers.erase(it);
		else
			++it;
	}
}
