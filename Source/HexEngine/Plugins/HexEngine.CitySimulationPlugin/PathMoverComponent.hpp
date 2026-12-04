#pragma once

#include <HexEngine.Core/HexEngine.hpp>

namespace HexEngine { class IRigidBody; }

// Moves its entity along a waypoint path at a steady speed: boats circling the
// harbour, a train on its line, anything that should just keep going. The path
// is a separate entity whose CHILDREN are the waypoints, taken in name order
// (WP_00, WP_01, ...), so the path doesn't move with the mover and several
// movers can share one path (spread them with _startFraction).
// Optional water motion: a gentle bob and roll. Only runs while the game is
// running (or in the editor with _previewInEditor); play-stop restores the
// authored pose through the play-mode snapshot.
// Stops: waypoints whose name contains "Dock" are stops (closed loops only) -
// the mover eases in, holds _dockSeconds, then eases away.
// Collide: a kinematic triangle-mesh body built from every mesh under the
// mover, so the player can stand on it and is carried along (a boat).
class PathMoverComponent : public HexEngine::UpdateComponent
{
public:
	CREATE_COMPONENT_ID(PathMoverComponent);
	DEFINE_COMPONENT_CTOR(PathMoverComponent);

	virtual ~PathMoverComponent();
	virtual void Destroy() override;
	virtual void Update(float frameTime) override;
	virtual bool WantsPostUpdate() const override { return _body != nullptr; }
	virtual void PostUpdate(float frameTime) override;
	virtual void Serialize(json& data, HexEngine::JsonFile* file) override;
	virtual void Deserialize(json& data, HexEngine::JsonFile* file, uint32_t mask = 0) override;
	virtual bool CreateWidget(HexEngine::ComponentWidget* widget) override;
	virtual void OnRenderEditorGizmo(bool isSelected, bool& isHovering) override;

private:
	bool RebuildPath();
	math::Vector3 SampleAt(float distance) const;
	float DockSpeed(float& snapTo) const;   // speed cap from the nearest stops; snapTo >= 0: arrive this frame
	bool BuildBody();                       // false while meshes are still loading
	void DestroyBody();
	void WorldPose(math::Vector3& pos, math::Quaternion& rot) const;

	std::string _pathEntityName;
	float _speed = 4.0f;               // m/s
	bool _closedLoop = true;           // false: ping-pong between the ends
	float _startFraction = 0.0f;       // 0..1 along the path
	float _yawOffsetDegrees = 0.0f;    // model forward vs +Z
	float _turnRate = 1.5f;            // heading smoothing (1/s)
	float _lookAhead = 6.0f;           // metres ahead used for the heading
	float _bobAmplitude = 0.0f;        // m
	float _bobFrequency = 0.25f;       // Hz
	float _rollAmplitude = 0.0f;       // degrees
	bool _previewInEditor = false;
	bool _collide = false;             // kinematic mesh collider (standable, carries the player)
	float _dockSeconds = 40.0f;        // hold at each "Dock" waypoint
	float _dockDecel = 0.35f;          // m/s^2 easing in and out of a stop

	// runtime
	std::vector<math::Vector3> _points;
	std::vector<float> _cumulative;    // distance at each point (closed: + closing segment)
	float _length = 0.0f;
	float _distance = 0.0f;
	float _direction = 1.0f;
	float _yaw = 0.0f;
	float _time = 0.0f;
	bool _started = false;
	std::vector<float> _docks;         // path distance of each stop
	float _holdLeft = 0.0f;            // seconds left at the current stop
	HexEngine::IRigidBody* _body = nullptr;
	bool _bodyTried = false;
	float _bodyWait = 0.0f;
};
