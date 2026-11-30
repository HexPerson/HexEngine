#pragma once

#include <HexEngine.Core/HexEngine.hpp>
#include <HexEngine.Core/Audio/SoundEffect.hpp>

class TrafficLaneComponent;

class TrafficVehicleComponent : public HexEngine::UpdateComponent
{
public:
	CREATE_COMPONENT_ID(TrafficVehicleComponent);
	DEFINE_COMPONENT_CTOR(TrafficVehicleComponent);
	virtual ~TrafficVehicleComponent();

	virtual void Update(float frameTime) override;
	// The driver is placed after the car has moved this frame (no lag/slide).
	virtual bool WantsPostUpdate() const override { return !_driverName.empty(); }
	virtual void PostUpdate(float frameTime) override;
	virtual void Serialize(json& data, HexEngine::JsonFile* file) override;
	virtual void Deserialize(json& data, HexEngine::JsonFile* file, uint32_t mask = 0) override;
	virtual bool CreateWidget(HexEngine::ComponentWidget* widget) override;
	virtual void OnRenderEditorGizmo(bool isSelected, bool& isHovering) override;

	void SetLaneEntityName(const std::string& laneEntityName);
	const std::string& GetLaneEntityName() const { return _laneEntityName; }
	void RestartPath();
	void SetUseWaypointRoute(bool enabled) { _useWaypointRoute = enabled; }
	void SetWaypointRouteEndpoints(const std::string& startWaypointEntityName, const std::string& destinationWaypointEntityName);
	void SetDespawnAtRouteEnd(bool enabled) { _despawnAtRouteEnd = enabled; }
	bool GetDespawnAtRouteEnd() const { return _despawnAtRouteEnd; }
	bool IsUsingWaypointRoute() const { return _useWaypointRoute; }
	// A parked vehicle (an NPC's own car on its driveway, or stored at the
	// destination) does nothing: no driving, no audio, invisible to traffic
	// avoidance and not counted against the traffic budget.
	void SetParked(bool parked) { _parked = parked; }
	bool IsParked() const { return _parked; }
	float GetCurrentSpeed() const { return _currentSpeed; }
	bool ConsumeRouteEndReachedEvent();
	// Comfortable braking (m/s^2) into the end of a waypoint route that is not
	// a despawn (parking, bus stops). 0 = stop dead at the end point.
	void SetStopDeceleration(float decel) { _stopDeceleration = decel; }
	// Held: stopped where it is (engine idling) but still an obstacle to traffic.
	void SetHeld(bool held) { _held = held; }
	// Length of the planned waypoint route (0 = none could be built).
	float GetPlannedRouteLength() const
	{
		float total = 0.0f;
		for (size_t i = 1; i < _plannedRoutePoints.size(); ++i)
			total += math::Vector3::Distance(_plannedRoutePoints[i - 1], _plannedRoutePoints[i]);
		return total;
	}
	bool IsHeld() const { return _held; }
	// The routine agent driving this car sits visibly in the driver's seat and is
	// carried with it (instead of being hidden). The seat comes from the kit
	// model's steering wheel; false = no seat known for this model (hide instead).
	// nullptr clears it.
	bool SetDriver(HexEngine::Entity* driver);
	const std::string& GetDriverName() const { return _driverName; }
	bool HasDriverSeat();
	// Stopped for a traffic signal, or queued behind a car that is: an expected wait.
	bool IsQueuedAtSignal() const { return _queuedAtSignal; }
	// Off-lane legs for the NEXT RestartPath of a waypoint route: leadIn is driven
	// before the lane route (out of a parking bay: the first point is where the car
	// stands now; the first reverseLeadInPoints targets are reversed onto, i.e. the
	// car backs out), leadOut after it (into a bay - the last point is the parked
	// position). Set after SetWaypointRouteEndpoints, which clears them.
	void SetOffLaneLegs(const std::vector<math::Vector3>& leadIn, int32_t reverseLeadInPoints, const std::vector<math::Vector3>& leadOut);
	// On an off-lane leg (pulling out of / into a bay): slow, ignores signals.
	bool IsOffLane() const;
	// Speed limit on off-lane legs (m/s); reversing uses 60% of it.
	void SetOffLaneSpeed(float speed) { _offLaneSpeed = speed; }

	// Lane-graph queries (cached graph; one node per lane entity).
	struct LaneNodeInfo
	{
		std::string name;
		math::Vector3 position = math::Vector3::Zero;
		math::Vector3 nextPosition = math::Vector3::Zero;	// first next lane (direction of travel)
		int32_t inCount = 0;
		int32_t outCount = 0;
		std::vector<std::string> next;	// next lane nodes
	};
	static void GatherLaneNodes(HexEngine::Scene* scene, std::vector<LaneNodeInfo>& out);
	// Driven length of the best lane route, or -1 if there is none.
	static float EstimateLaneRouteLength(HexEngine::Scene* scene, const std::string& startWaypointEntityName, const std::string& destinationWaypointEntityName);

public:
	// Spatial grid maintenance. TrafficManagerComponent::Update calls
	// RebuildSpatialGrid() once per frame; vehicle avoidance and spawn
	// clearance then query the grid via QueryNearbyVehicles(), avoiding
	// the previous O(N^2) full-list scan per vehicle per frame.
	static void RebuildSpatialGrid();
	static void QueryNearbyVehicles(const math::Vector3& center, float radius, std::vector<TrafficVehicleComponent*>& out);
	// Cheap count of live vehicles - replaces scene->GetComponents() per
	// frame in the manager's global-cap check.
	static size_t GetAliveVehicleCount();
	// The player's ridden vehicle, published once per frame by the traffic
	// manager (valid=false when on foot). Cars brake for it like for a car
	// ahead in their lane, when they are catching it up - so a bike waiting at
	// a light or crawling in a lane isn't run over from behind, while
	// squeezing past moving cars stays the player's risk.
	static void SetPlayerObstacle(bool valid, const math::Vector3& pos, const math::Vector3& vel);

private:
	bool GatherPlannedRoute(std::vector<math::Vector3>& outPoints);
	bool BuildWaypointRoute(std::vector<math::Vector3>& outPoints, std::vector<float>& outCornerRadii) const;
	TrafficLaneComponent* ResolveLaneAt(size_t pointIndex);
	bool PeekNextLanePoint(TrafficLaneComponent* fromLane, math::Vector3& outPoint);
	bool TryStartCorner(const std::vector<math::Vector3>& points, const math::Vector3& currentPosition, const math::Vector3& targetPoint, float distanceToTarget);
	bool AdvancePlannedRouteIndex(size_t numPoints);
	TrafficLaneComponent* ResolveLane();
	bool GatherLanePoints(std::vector<math::Vector3>& outPoints);
	bool TrySwitchToConnectedLane();
	bool AdvanceTargetIndex(size_t numPoints);
	float ComputeAvoidanceSpeed(const math::Vector3& currentPosition, const math::Vector3& moveDirection, float maxSpeed);

	static std::vector<TrafficVehicleComponent*> s_allVehicles;

private:
	// Audio: lazy-loaded engine loop + on-demand honk one-shots. Both are
	// distance-culled - vehicles outside _audioCullDistance from the
	// camera don't hold a live audio voice. Engine pitch + volume track
	// vehicle speed for the classic accel/idle/cruise feel.
	void UpdateAudio(const math::Vector3& worldPos, float frameTime);
	void StartEngineSoundIfNeeded(const math::Vector3& worldPos);
	void StopEngineSound();
	void TryHonk(const math::Vector3& worldPos);

private:
	std::string _laneEntityName;
	size_t _targetIndex = 0;
	float _speed = 5.0f;
	float _acceleration = 2.0f;
	float _rotationLerp = 9.0f;
	float _arrivalDistance = 1.0f;
	float _currentSpeed = 0.0f;
	bool _useLaneSpeedLimit = true;
	bool _invertDirection = false;
	bool _despawnAtRouteEnd = true;
	bool _useWaypointRoute = false;
	std::string _startWaypointEntityName;
	std::string _destinationWaypointEntityName;
	bool _drawDebug = true;
	bool _avoidanceEnabled = true;
	float _avoidanceLookAheadDistance = 10.0f;
	float _avoidanceFollowDistance = 3.0f;
	float _brakingStrength = 6.0f;
	bool _routeEndReachedEvent = false;
	std::vector<math::Vector3> _plannedRoutePoints;

	// Avoidance debug state (runtime only): who we're currently braking
	// for, drawn by OnRenderEditorGizmo so "why is this car stopped?" is
	// answerable at a glance.
	bool _debugAvoidanceBlocked = false;
	math::Vector3 _debugBlockerPos = math::Vector3::Zero;

	// Last direction of travel (normalized, runtime only). Kept while the
	// vehicle is stopped so avoidance can still reason about which way a
	// waiting car is pointing.
	math::Vector3 _lastMoveDirection = math::Vector3::Zero;

	// --- Corner fillet driving (lane-graph mode, runtime only) ---
	// When the vehicle gets within the current lane's corner radius of its
	// target node and knows where it's heading next, it drives a bezier
	// fillet through the corner instead of point-turning at the node.
	std::vector<math::Vector3> _cornerPoints;
	size_t _cornerIndex = 0;
	// Curvature-based speed cap while cornering (1 = no slow-down).
	float _cornerSpeedScale = 1.0f;
	// Branch chosen while building the fillet, consumed by the actual lane
	// switch so the vehicle exits onto the SAME lane the curve aims at.
	std::string _pendingNextLaneName;
	// Lane entity names aligned 1:1 with the points GatherLanePoints returns.
	// Caching them (a) keeps the round-robin branch choice stable instead of
	// re-rolling it every frame, and (b) lets the corner code look up the
	// TrafficLaneComponent sitting AT the target node (for its radius and
	// its outgoing connection).
	std::vector<std::string> _chainedLaneNames;

	// --- Audio ---
	// Asset paths (serialized). One engine clip, multiple honk variants
	// picked at random per honk so a traffic jam doesn't sound monotonic.
	std::string _engineSoundPath;
	std::vector<std::string> _honkSoundPaths;
	// Audible range. Vehicles further from the camera than _audioCullDistance
	// stop their engine sound (saves audio voices for distant traffic).
	float _audioCullDistance = 60.0f;
	float _engineSoundRadius = 35.0f;
	float _honkSoundRadius = 80.0f;
	// Engine pitch envelope in DirectX SEMI-OCTAVE units (range [-1, 1]):
	//   -1 = down one octave (half frequency)
	//    0 = original pitch
	//   +1 = up one octave (double frequency)
	// Internally `pitch * 12` semitones gets converted to a frequency
	// ratio - so 0.5 = 6 semitones = ratio ~1.41, audibly higher.
	// NOT a frequency multiplier (don't pass 0.85 / 1.55 like Unity).
	//
	// With _engineNumGears > 1, the pitch SWEEPS from idle to max within
	// each gear's speed band, then "shifts down" sharply at gear
	// boundaries. So a car accelerating from 0 to top speed cycles
	// idle->max N times instead of a single linear ramp - much more
	// realistic, and the pitch keeps moving even at constant cruise
	// speed (you sit inside one gear's pitch range rather than at the
	// max-pitch ceiling).
	float _engineIdlePitch = -0.50f;
	float _engineMaxPitch = 0.50f;
	float _engineIdleVolume = 0.25f;
	float _engineMaxVolume = 0.85f;
	// Number of simulated gears for the engine pitch envelope. 1 =
	// linear speed->pitch (old behaviour); 3-5 sounds like a realistic
	// gearbox; high values sound like a CVT / sci-fi engine.
	int32_t _engineNumGears = 4;
	// Damping factor for shift smoothing. Higher = snappier shift,
	// lower = softer transition. 0 = no smoothing (raw step). 12 is
	// a good "automatic-transmission" feel.
	float _engineShiftDamping = 12.0f;
	// Persistent smoothed pitch (runtime only) so gear shifts don't
	// crackle - we lerp the live pitch toward the target each frame.
	float _engineSmoothedPitch = 0.0f;
	// Honk trigger: vehicle must be stopped (or near-stopped) due to
	// avoidance for this long before honking. Cooldown prevents spam.
	float _honkBlockedThreshold = 6.0f;
	float _honkCooldownMin = 25.0f;
	float _honkCooldownMax = 60.0f;
	// Most drivers are patient: only this fraction of vehicles ever honk
	// (rolled per vehicle). Honk loudness relative to the clip.
	float _honkChance = 0.35f;
	float _honkVolume = 0.55f;
	bool _isHonker = true;               // runtime roll from _honkChance
	bool _honkerRolled = false;
	// Random per-vehicle "personality" multipliers initialised on spawn,
	// so traffic doesn't honk in perfect unison.
	float _honkPersonality = 1.0f;   // <1 = patient, >1 = honky
	float _enginePitchOffset = 0.0f; // small per-vehicle pitch shift
	float _audioPrevSpeed = 0.0f;
	float _engineLoad = 0.0f;        // smoothed acceleration, -1..1
	float _engineWobblePhase = 0.0f; // slow per-vehicle drift so loops don't sound identical

	// Cached each frame for audio. The vehicle's effective top speed
	// is min(_speed, laneSpeedLimit) when _useLaneSpeedLimit is on -
	// using _speed alone as the pitch denominator means cars on slow
	// lanes never reach max pitch even at their actual cruise speed.
	float _audioReferenceMaxSpeed = 5.0f;

	// Runtime audio state. `_engineSound` is the per-vehicle CLONE of
	// the cached master SoundEffect for this path - each vehicle needs
	// its own SoundEffectInstance so multiple cars can play the same
	// engine clip simultaneously without stomping each other's playback.
	// `_activeHonks` keeps fire-and-forget honk clones alive until they
	// finish (AudioManager holds only weak refs); pruned each frame.
	std::shared_ptr<HexEngine::SoundEffect> _engineSound;
	std::vector<std::shared_ptr<HexEngine::SoundEffect>> _activeHonks;
	bool _engineSoundPlaying = false;
	float _blockedTime = 0.0f;
	float _honkCooldown = 0.0f;
	// Continuous time this vehicle has wanted to move but been held at a stop.
	// Unlike _blockedTime (the honk timer, reset on every honk) this only
	// resets when the vehicle actually moves, so the gridlock breaker in
	// ComputeAvoidanceSpeed can compare how long two vehicles have waited.
	float _waitTime = 0.0f;
	// Vehicle we decided to drive through to break a gridlock; ignored until it
	// leaves our look-ahead corridor. Identity only - never dereferenced.
	const TrafficVehicleComponent* _gridlockBypass = nullptr;

	// Waiting for a traffic signal (runtime): set when the signal's stop line
	// holds us, or when the car we are queued behind is itself waiting for one.
	// Such waits are expected - no honking, and they don't feed the gridlock
	// breaker's patience timer.
	bool _queuedAtSignal = false;
	// Set by ComputeAvoidanceSpeed: the car we're braking for is queued at a signal.
	bool _avoidanceBlockerQueued = false;

	// Set when the component is DESERIALIZED (loaded from a saved scene).
	// Spawner-created vehicles are explicitly placed onto the lane via
	// Entity::ForcePosition(lanePoints.front()); loaded vehicles never were,
	// so their saved/prefab transform can be anywhere - commonly buried under
	// the map. On the first Update where the lane resolves we snap the vehicle
	// onto the nearest lane point and then drive from there. Cleared after the
	// snap so it only happens once per load.
	bool _snapToLaneOnLoad = false;
	bool _parked = false;
	float _stopDeceleration = 2.2f;
	bool _held = false;

	// Off-lane legs (runtime): see SetOffLaneLegs. In _plannedRoutePoints the lead-in
	// occupies [0, _leadInEnd], the lane route follows and the lead-out starts at
	// _leadOutStart. Targets 1.._reverseUntilIndex are driven in reverse.
	std::vector<math::Vector3> _leadInPoints;
	std::vector<math::Vector3> _leadOutPoints;
	int32_t _reverseLeadInPoints = 0;
	size_t _leadInEnd = 0;
	size_t _leadOutStart = std::numeric_limits<size_t>::max();
	size_t _reverseUntilIndex = 0;
	float _offLaneSpeed = 4.5f;

	// --- Visible driver (runtime) ---
	bool ResolveDriverSeat();
	void PlaceDriver();
	std::string _driverName;
	int32_t _driverSeatState = -1;			// -1 not looked up, 0 none, 1 _driverSeatLocal valid
	math::Vector3 _driverSeatLocal = math::Vector3::Zero;	// sitting-clip ROOT, model space
};

