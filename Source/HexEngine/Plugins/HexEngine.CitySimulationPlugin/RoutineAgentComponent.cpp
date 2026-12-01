#include "RoutineAgentComponent.hpp"
#include "PlaceOfWorkComponent.hpp"
#include "TrafficVehicleComponent.hpp"   // lane nodes for errands that drive
#include <HexEngine.Core/Utility/CRC32.hpp>
#include <cmath>
#include <HexEngine.Core/Entity/Component/NavigationComponent.hpp>
#include <HexEngine.Core/Entity/Component/Transform.hpp>
#include <HexEngine.Core/Entity/Entity.hpp>
#include <HexEngine.Core/GUI/Elements/Checkbox.hpp>
#include <HexEngine.Core/GUI/Elements/ComponentWidget.hpp>
#include <HexEngine.Core/GUI/Elements/EntitySearch.hpp>
#include <HexEngine.Core/GUI/Elements/LineEdit.hpp>
#include <HexEngine.Core/GUI/Elements/AssetSearch.hpp>
#include <HexEngine.Core/GUI/Elements/DragFloat.hpp>
#include <HexEngine.Core/GUI/Elements/DragInt.hpp>
#include <algorithm>
#include <sstream>

namespace
{
	std::string Trim(const std::string& text)
	{
		const auto begin = text.find_first_not_of(" \t\r\n");
		if (begin == std::string::npos)
			return {};
		const auto end = text.find_last_not_of(" \t\r\n");
		return text.substr(begin, end - begin + 1);
	}
}

RoutineAgentComponent::RoutineAgentComponent(HexEngine::Entity* entity) :
	UpdateComponent(entity)
{
	RebuildRoleTags();
	RebuildSchedule();
}

RoutineAgentComponent::RoutineAgentComponent(HexEngine::Entity* entity, RoutineAgentComponent* copy) :
	UpdateComponent(entity, copy)
{
	if (copy != nullptr)
	{
		_roleTagsCsv = copy->_roleTagsCsv;
		_homeEntityName = copy->_homeEntityName;
		_assignedWorkplaceEntityName = copy->_assignedWorkplaceEntityName;
		_preferredVehiclePrefabPath = copy->_preferredVehiclePrefabPath;
		_ownedVehicleEntityName = copy->_ownedVehicleEntityName;
		_isEmergencyEligible = copy->_isEmergencyEligible;
		_scheduleCsv = copy->_scheduleCsv;
		_travelPreference = copy->_travelPreference;
		_walkSpeed = copy->_walkSpeed;
		_scheduleJitterHours = copy->_scheduleJitterHours;
	}

	RebuildRoleTags();
	RebuildSchedule();
}

void RoutineAgentComponent::Serialize(json& data, HexEngine::JsonFile* file)
{
	file->Serialize(data, "_roleTagsCsv", _roleTagsCsv);
	file->Serialize(data, "_homeEntityName", _homeEntityName);
	file->Serialize(data, "_assignedWorkplaceEntityName", _assignedWorkplaceEntityName);
	file->Serialize(data, "_preferredVehiclePrefabPath", _preferredVehiclePrefabPath);
	file->Serialize(data, "_ownedVehicleEntityName", _ownedVehicleEntityName);
	file->Serialize(data, "_isEmergencyEligible", _isEmergencyEligible);
	file->Serialize(data, "_scheduleCsv", _scheduleCsv);
	file->Serialize(data, "_travelPreference", _travelPreference);
	file->Serialize(data, "_walkSpeed", _walkSpeed);
	file->Serialize(data, "_scheduleJitterHours", _scheduleJitterHours);
}

void RoutineAgentComponent::Deserialize(json& data, HexEngine::JsonFile* file, uint32_t mask)
{
	(void)mask;
	file->Deserialize(data, "_roleTagsCsv", _roleTagsCsv);
	file->Deserialize(data, "_homeEntityName", _homeEntityName);
	file->Deserialize(data, "_assignedWorkplaceEntityName", _assignedWorkplaceEntityName);
	file->Deserialize(data, "_preferredVehiclePrefabPath", _preferredVehiclePrefabPath);
	file->Deserialize(data, "_ownedVehicleEntityName", _ownedVehicleEntityName);
	file->Deserialize(data, "_isEmergencyEligible", _isEmergencyEligible);
	file->Deserialize(data, "_scheduleCsv", _scheduleCsv);
	file->Deserialize(data, "_travelPreference", _travelPreference);
	file->Deserialize(data, "_walkSpeed", _walkSpeed);
	file->Deserialize(data, "_scheduleJitterHours", _scheduleJitterHours);
	RebuildRoleTags();
	RebuildSchedule();
	_plannedBlockKey = ~0ull;
	_plannedTargetName.clear();
	_seedCooldown = 0.0f;

	_isBusy = false;
	_isOnShift = false;
	_currentVehicleEntityName.clear();
	_taskQueue.clear();
	_activeTask.reset();
	_suspendedTask.reset();
	_executionState = RoutineExecutionState::Idle;
	_stateTimer = 0.0f;
	_retryTimer = 0.0f;
	_navigationReachedFlag = false;
	_settledVenueName.clear();
	_heldAtVenue = false;
	_errandTarget.clear();
	_errandStatus = kErrandNone;
	SetConversationPaused(false);
}

void RoutineAgentComponent::SetConversationPaused(bool paused)
{
	_conversationPaused = paused;
	// Navigation steps itself every frame, independently of the routine system,
	// so it has to be frozen directly - skipping the routine tick alone would
	// leave the NPC walking off mid-sentence.
	if (auto* entity = GetEntity(); entity != nullptr)
	{
		if (auto* nav = entity->GetComponent<HexEngine::NavigationComponent>(); nav != nullptr)
			nav->SetPaused(paused);
	}
}

bool RoutineAgentComponent::CreateWidget(HexEngine::ComponentWidget* widget)
{
	auto* roleTags = new HexEngine::LineEdit(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Role Tags (CSV)");
	roleTags->SetValue(std::wstring(_roleTagsCsv.begin(), _roleTagsCsv.end()));
	roleTags->SetDoesCallbackWaitForReturn(false);
	roleTags->SetOnInputFn([this](HexEngine::LineEdit* edit, const std::wstring& value)
		{
			_roleTagsCsv = ws2s(value);
			RebuildRoleTags();
		});

	auto* home = new HexEngine::EntitySearch(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Home Entity");
	home->SetValue(std::wstring(_homeEntityName.begin(), _homeEntityName.end()));
	home->SetOnInputFn([this](HexEngine::EntitySearch* search, const std::wstring& value)
		{
			_homeEntityName = ws2s(value);
		});
	home->SetOnSelectFn([this](HexEngine::EntitySearch* search, const HexEngine::EntitySearchResult& result)
		{
			_homeEntityName = result.entityName;
		});

	auto* workplace = new HexEngine::EntitySearch(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Assigned Workplace");
	workplace->SetValue(std::wstring(_assignedWorkplaceEntityName.begin(), _assignedWorkplaceEntityName.end()));
	workplace->SetOnInputFn([this](HexEngine::EntitySearch* search, const std::wstring& value)
		{
			_assignedWorkplaceEntityName = ws2s(value);
		});
	workplace->SetOnSelectFn([this](HexEngine::EntitySearch* search, const HexEngine::EntitySearchResult& result)
		{
			_assignedWorkplaceEntityName = result.entityName;
		});

	auto* vehiclePrefab = new HexEngine::AssetSearch(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Preferred Vehicle Prefab", { HexEngine::ResourceType::Prefab },
		[this](HexEngine::AssetSearch* edit, const HexEngine::AssetSearchResult& result)
		{
			_preferredVehiclePrefabPath = result.assetPath.string();
		});
	vehiclePrefab->SetValue(std::wstring(_preferredVehiclePrefabPath.begin(), _preferredVehiclePrefabPath.end()));

	auto* ownedVehicle = new HexEngine::EntitySearch(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Owned Vehicle");
	ownedVehicle->SetValue(std::wstring(_ownedVehicleEntityName.begin(), _ownedVehicleEntityName.end()));
	ownedVehicle->SetOnInputFn([this](HexEngine::EntitySearch* search, const std::wstring& value)
		{
			_ownedVehicleEntityName = ws2s(value);
		});
	ownedVehicle->SetOnSelectFn([this](HexEngine::EntitySearch* search, const HexEngine::EntitySearchResult& result)
		{
			_ownedVehicleEntityName = result.entityName;
		});
	ownedVehicle->SetPrefabOverrideBinding(GetComponentName(), "/_ownedVehicleEntityName");


	auto* emergencyEligible = new HexEngine::Checkbox(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Emergency Eligible", &_isEmergencyEligible);

	auto* schedule = new HexEngine::LineEdit(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Schedule (start-end:Activity, ...)");
	schedule->SetValue(std::wstring(_scheduleCsv.begin(), _scheduleCsv.end()));
	schedule->SetDoesCallbackWaitForReturn(false);
	schedule->SetOnInputFn([this](HexEngine::LineEdit* edit, const std::wstring& value)
		{
			_scheduleCsv = ws2s(value);
			RebuildSchedule();
		});
	auto* travel = new HexEngine::DragInt(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Travel (0 auto, 1 walk, 2 drive)", &_travelPreference, 0, 2, 1);
	auto* walkSpeed = new HexEngine::DragFloat(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Walk Speed", &_walkSpeed, 0.2f, 10.0f, 0.05f, 2);
	auto* jitter = new HexEngine::DragFloat(widget, widget->GetNextPos(), HexEngine::Point(widget->GetSize().x - 20, 18), L"Schedule Jitter (h)", &_scheduleJitterHours, 0.0f, 4.0f, 0.05f, 2);

	roleTags->SetPrefabOverrideBinding(GetComponentName(), "/_roleTagsCsv");
	home->SetPrefabOverrideBinding(GetComponentName(), "/_homeEntityName");
	workplace->SetPrefabOverrideBinding(GetComponentName(), "/_assignedWorkplaceEntityName");
	vehiclePrefab->SetPrefabOverrideBinding(GetComponentName(), "/_preferredVehiclePrefabPath");
	emergencyEligible->SetPrefabOverrideBinding(GetComponentName(), "/_isEmergencyEligible");
	schedule->SetPrefabOverrideBinding(GetComponentName(), "/_scheduleCsv");
	travel->SetPrefabOverrideBinding(GetComponentName(), "/_travelPreference");
	walkSpeed->SetPrefabOverrideBinding(GetComponentName(), "/_walkSpeed");
	jitter->SetPrefabOverrideBinding(GetComponentName(), "/_scheduleJitterHours");

	return true;
}

void RoutineAgentComponent::OnMessage(HexEngine::Message* message, MessageListener* sender)
{
	UpdateComponent::OnMessage(message, sender);

	if (message == nullptr)
		return;

	if (message->_id == HexEngine::MessageId::NavigationTargetReached)
	{
		_navigationReachedFlag = true;
	}
}

void RoutineAgentComponent::EnqueueTask(const RoutineTaskSpec& task)
{
	// Keep queue priority-ordered so higher-priority tasks can preempt deterministicly.
	const auto insertIt = std::find_if(_taskQueue.begin(), _taskQueue.end(),
		[&task](const RoutineTaskSpec& existing)
		{
			if (task.priority != existing.priority)
				return task.priority > existing.priority;
			if (task.preemptive != existing.preemptive)
				return task.preemptive && !existing.preemptive;
			return false;
		});
	_taskQueue.insert(insertIt, task);
}

bool RoutineAgentComponent::PeekTask(RoutineTaskSpec& outTask) const
{
	if (_taskQueue.empty())
		return false;

	outTask = _taskQueue.front();
	return true;
}

bool RoutineAgentComponent::TryPopTask(RoutineTaskSpec& outTask)
{
	if (_taskQueue.empty())
		return false;

	outTask = _taskQueue.front();
	_taskQueue.pop_front();
	return true;
}

void RoutineAgentComponent::ClearQueuedTasks()
{
	_taskQueue.clear();
}

void RoutineAgentComponent::SuspendCurrentTask()
{
	if (_activeTask.has_value())
	{
		_suspendedTask = _activeTask;
		_activeTask.reset();
		_executionState = RoutineExecutionState::Idle;
	}
}

bool RoutineAgentComponent::RestoreSuspendedTask()
{
	if (!_suspendedTask.has_value())
		return false;

	_activeTask = _suspendedTask;
	_suspendedTask.reset();
	_isBusy = true;
	_executionState = RoutineExecutionState::Idle;
	_stateTimer = 0.0f;
	_retryTimer = 0.0f;
	return true;
}

bool RoutineAgentComponent::ConsumeNavigationReached()
{
	const bool reached = _navigationReachedFlag;
	_navigationReachedFlag = false;
	return reached;
}

void RoutineAgentComponent::RebuildRoleTags()
{
	_roleTags.clear();
	std::stringstream stream(_roleTagsCsv);
	std::string token;
	while (std::getline(stream, token, ','))
	{
		token = Trim(token);
		if (!token.empty())
			_roleTags.push_back(token);
	}
}

void RoutineAgentComponent::RebuildSchedule()
{
	_schedule.clear();
	std::string normalised = _scheduleCsv;
	std::replace(normalised.begin(), normalised.end(), ';', ',');
	std::stringstream stream(normalised);
	std::string token;
	while (std::getline(stream, token, ','))
	{
		token = Trim(token);
		const auto colon = token.find(':');
		const auto dash = token.find('-');
		if (token.empty() || colon == std::string::npos || dash == std::string::npos || dash > colon)
			continue;

		try
		{
			RoutineScheduleBlock block;
			block.start = std::stof(Trim(token.substr(0, dash)));
			block.end = std::stof(Trim(token.substr(dash + 1, colon - dash - 1)));
			block.activity = Trim(token.substr(colon + 1));
			if (block.activity.empty())
				continue;
			block.start = std::clamp(block.start, 0.0f, 24.0f);
			block.end = std::clamp(block.end, 0.0f, 24.0f);
			_schedule.push_back(block);
		}
		catch (...)
		{
		}
	}

	_plannedBlockKey = ~0ull;
	_plannedTargetName.clear();
}

bool RoutineAgentComponent::IsScheduledAtPost(float hour) const
{
	auto* self = GetEntity();
	auto* scene = self != nullptr ? self->GetScene() : nullptr;
	if (scene == nullptr)
		return false;
	PlaceOfWorkComponent* workplace = nullptr;
	if (!_assignedWorkplaceEntityName.empty())
		if (auto* work = scene->GetEntityByName(_assignedWorkplaceEntityName); work != nullptr)
			workplace = work->GetComponent<PlaceOfWorkComponent>();

	// Mirrors CityRoutineSystemComponent's activity choice for an hour.
	std::string activity = "Home";
	if (_schedule.empty())
	{
		if (workplace != nullptr && workplace->IsHourInAnyShift(hour))
			activity = "Work";
	}
	else
	{
		const uint32_t h = HexEngine::CRC32::HashString((self->GetName() + "#0").c_str());
		const float offset = ((float)(h & 0xFFFFFF) / (float)0x1000000 - 0.5f) * _scheduleJitterHours;
		const float t = std::fmod(hour - offset + 48.0f, 24.0f);
		for (const auto& block : _schedule)
		{
			const bool in = block.start <= block.end ? (t >= block.start && t < block.end) : (t >= block.start || t < block.end);
			if (in)
			{
				activity = block.activity;
				break;
			}
		}
	}
	if (_stricmp(activity.c_str(), "Work") == 0 && workplace == nullptr)
		activity = "Home";

	// The post is the workplace, or home for agents without one.
	return workplace != nullptr ? _stricmp(activity.c_str(), "Work") == 0 : _stricmp(activity.c_str(), "Home") == 0;
}

// ---------------------------------------------------------------- errands

void RoutineAgentComponent::SetActiveTask(const std::optional<RoutineTaskSpec>& task)
{
	const bool wasErrand = _activeTask.has_value() && IsErrandTask(*_activeTask);
	const bool isErrand = task.has_value() && IsErrandTask(*task);
	_activeTask = task;
	if (isErrand && (_errandStatus == kErrandQueued || _errandStatus == kErrandUnderway))
		_errandStatus = kErrandUnderway;
	else if (wasErrand && !isErrand && _errandStatus == kErrandUnderway)
	{
		// The errand ended. FinishTask settles the agent at the target right after
		// this on success (SetSettledVenueName); until then it counts as failed.
		// A preempted errand (SuspendCurrentTask) doesn't come through here.
		_errandStatus = kErrandFailed;
	}
}

void RoutineAgentComponent::SetSettledVenueName(const std::string& venue)
{
	_settledVenueName = venue;
	if (_errandStatus == kErrandFailed && !venue.empty() && venue == _errandTarget)
		_errandStatus = kErrandArrived;
}

bool RoutineAgentComponent::RequestErrand(const std::string& targetEntityName, bool drive)
{
	auto* self = GetEntity();
	auto* scene = self != nullptr ? self->GetScene() : nullptr;
	auto* target = (scene != nullptr && !targetEntityName.empty()) ? scene->GetEntityByName(targetEntityName) : nullptr;
	if (target == nullptr || target->IsPendingDeletion())
		return false;

	// One errand at a time: a queued one is replaced (one underway carries on,
	// unreported - see ClearErrand).
	ClearErrand();

	RoutineTaskSpec task;
	task.type = RoutineTaskType::CustomTravel;
	task.reason = kErrandReason;
	task.targetEntityName = targetEntityName;
	task.targetEntryWaypointName = targetEntityName;   // walk to the nearest navmesh point to it
	task.priority = 1;
	task.maxRetries = 1;
	task.travelMode = RoutineTravelMode::WalkOnly;
	if (drive)
	{
		// Driving needs a lane node to fetch the vehicle from. The routine system's
		// "quiet node" pick is private to it: take the nearest plain mid-street
		// node (one lane in, one out, not a bus stop) to each end here. If no
		// vehicle can be had the system finishes the trip on foot by itself.
		std::vector<TrafficVehicleComponent::LaneNodeInfo> nodes;
		TrafficVehicleComponent::GatherLaneNodes(scene, nodes);
		auto nearest = [&](const math::Vector3& at) -> std::string {
			float best = 1e30f;
			const std::string* name = nullptr;
			for (const auto& n : nodes)
			{
				if (n.inCount != 1 || n.outCount != 1 || n.name.rfind("BusStop", 0) == 0)
					continue;
				const float d = (n.position - at).LengthSquared();
				if (d < best)
				{
					best = d;
					name = &n.name;
				}
			}
			return name != nullptr ? *name : std::string();
		};
		task.sourceParkingWaypointName = nearest(self->GetWorldTM().Translation());
		task.targetParkingWaypointName = nearest(target->GetWorldTM().Translation());
		if (!task.sourceParkingWaypointName.empty() && !task.targetParkingWaypointName.empty() &&
			task.sourceParkingWaypointName != task.targetParkingWaypointName)
			task.travelMode = RoutineTravelMode::DriveFirst;
		else
		{
			task.sourceParkingWaypointName.clear();
			task.targetParkingWaypointName.clear();
		}
	}

	_errandTarget = targetEntityName;
	_errandStatus = kErrandQueued;
	EnqueueTask(task);
	LOG_INFO("RoutineAgent: '%s' errand to %s (%s)", self->GetName().c_str(), targetEntityName.c_str(),
		task.travelMode == RoutineTravelMode::DriveFirst ? "drive" : "walk");
	return true;
}

HexEngine::IRoutineAgentState::ErrandStatus RoutineAgentComponent::GetErrandStatus() const
{
	return _errandStatus;
}

void RoutineAgentComponent::ClearErrand()
{
	if (!_errandTarget.empty())
	{
		const std::string target = _errandTarget;
		_taskQueue.erase(std::remove_if(_taskQueue.begin(), _taskQueue.end(),
			[&](const RoutineTaskSpec& t) { return t.reason == kErrandReason && t.targetEntityName == target; }), _taskQueue.end());
	}
	_errandTarget.clear();
	_errandStatus = kErrandNone;
}

bool RoutineAgentComponent::WorkplaceOffersService(const std::string& tag) const
{
	auto* self = GetEntity();
	auto* scene = self != nullptr ? self->GetScene() : nullptr;
	if (scene == nullptr || _assignedWorkplaceEntityName.empty())
		return false;
	auto* work = scene->GetEntityByName(_assignedWorkplaceEntityName);
	auto* place = work != nullptr ? work->GetComponent<PlaceOfWorkComponent>() : nullptr;
	return place != nullptr && place->OffersService(tag);
}
