#pragma once

#include <HexEngine.Core/HexEngine.hpp>
#include <HexEngine.Core/Entity/Component/InteractionComponent.hpp>
#include <unordered_map>

namespace HexEngine { class SoundEffect; }

// A lift landing: one per floor, all landings of one lift share _liftGroup
// (Trello: office upper floors had furniture but no way up).
//
// Put it on the landing entity - the lift doors on the wall, origin on the
// floor at the doors' centre, local +Z pointing out of the doors into the room.
// It is an interactable (outline + name + prompt): while the player looks at it
//   0-9      go straight to that floor (0 = ground; G works too),
//   E        steps a floor selection ("G 1 [2] 3 4"); the lift leaves 1.2 s
//            after the last press, like pressing a button and waiting.
// The trip: these doors open (sound + chime), the screen fades to black, the
// player is moved to the target landing's arrival point (_arrivalOffset, local)
// facing out of its doors, the floor name shows, and the screen fades back in
// while the target doors close behind them.
//
// Door leaves: children whose names end in "_DoorL" / "_DoorR" slide along local
// -X / +X by _doorSlide when the doors open (optional - a landing without leaves
// still works). Player only: NPCs keep to the floors their navmesh reaches.
class LiftComponent : public HexEngine::InteractionComponent
{
public:
	CREATE_COMPONENT_ID(LiftComponent);
	DEFINE_COMPONENT_CTOR(LiftComponent);

	virtual void Destroy() override;
	virtual void Update(float frameTime) override;
	virtual void Callback() override;
	virtual void OnGUI() override;
	virtual void Serialize(json& data, HexEngine::JsonFile* file) override;
	virtual void Deserialize(json& data, HexEngine::JsonFile* file, uint32_t mask = 0) override;
	virtual bool CreateWidget(HexEngine::ComponentWidget* widget) override;
	virtual void OnRenderEditorGizmo(bool isSelected, bool& isHovering) override;

	const std::string& GetLiftGroup() const { return _liftGroup; }
	int32_t GetFloorNumber() const { return _floorNumber; }
	std::string GetFloorLabel() const;		// "G", "1", "2" ...
	std::string GetFloorTitle() const;		// _floorName, or "Ground Floor" / "Floor 2"

	// Starts a trip to `floor` of this lift (number keys / the E selection).
	bool RequestFloor(int32_t floor);
	// World point the player is put on when arriving here, and the way they face.
	math::Vector3 GetArrivalWorld() const;
	math::Vector3 GetOutwardWorld() const;

	void SetDoorTarget(float target, bool playSound);
	void SnapDoors(float amount);

private:
	// The landings of this lift, sorted by floor number.
	std::vector<LiftComponent*> GetLandings() const;
	LiftComponent* FindLanding(int32_t floor) const;
	void CollectLeaves();
	void ApplyLeaves();
	void PlaySound(const std::string& path, bool positional);
	void UpdateTrip(float dt);
	void DrawOverlay();

	// --- serialised ---
	std::string _liftGroup;
	int32_t _floorNumber = 0;
	std::string _floorName;							// empty = "Ground Floor" / "Floor n"
	math::Vector3 _arrivalOffset = math::Vector3(0.0f, 0.05f, 1.3f);
	float _doorSlide = 0.5f;
	float _doorSeconds = 0.8f;
	std::string _doorOpenSoundPath = "GameData.Sounds/Transit/door_open_00.wav";
	std::string _doorCloseSoundPath = "GameData.Sounds/Transit/door_close_00.wav";
	std::string _chimeSoundPath = "GameData.Sounds/Transit/chime_00.wav";
	float _soundVolume = 0.7f;

	// --- runtime ---
	struct Leaf { std::string entityName; math::Vector3 closedLocal; float side = 1.0f; };
	std::vector<Leaf> _leaves;
	bool _leavesCollected = false;
	float _doorOpen = 0.0f;
	float _doorTarget = 0.0f;
	float _closeTimer = 0.0f;		// > 0: close the doors when it runs out
	int32_t _selectedFloor = -1;	// E selection (-1 = none)
	float _selectTimer = 0.0f;		// leave when it runs out
	std::vector<std::shared_ptr<HexEngine::SoundEffect>> _activeSounds;
	std::unordered_map<std::string, std::shared_ptr<HexEngine::SoundEffect>> _soundMasters;
};
