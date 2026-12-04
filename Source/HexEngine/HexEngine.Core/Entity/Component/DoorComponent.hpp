

#pragma once

#include "InteractionComponent.hpp"
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <cmath>

namespace HexEngine
{
	class SoundEffect;

	// An interactable door. Inherits InteractionComponent, so it gets the look-at
	// SDF outline glow, on-screen name + prompt, and interact key for free. On
	// interact it swings open/closed and plays optional open/close sounds.
	//
	// The door swings around a vertical hinge located at _hingeOffset (a point in
	// the door's local space, relative to the entity origin). This means the mesh
	// origin does NOT need to be at the hinge - common when a door was authored as
	// part of a larger house mesh and its origin sits elsewhere. Set _hingeOffset
	// to the hinge edge (the editor gizmo draws where it currently is). An offset
	// of zero reduces to a plain in-place rotation about the origin.
	//
	// Collision moves with it if the entity also has a (kinematic) RigidBody; a
	// plain visual door just swings.
	class HEX_API DoorComponent : public InteractionComponent
	{
	public:
		CREATE_COMPONENT_ID(DoorComponent);
		DEFINE_COMPONENT_CTOR(DoorComponent);

		virtual void Update(float frameTime) override;
		// Fired by the interaction system when the player presses the interact key
		// while looking at this door. Toggles open/closed.
		virtual void Callback() override;

		virtual void Serialize(json& data, JsonFile* file) override;
		virtual void Deserialize(json& data, JsonFile* file, uint32_t mask = 0) override;
		virtual bool CreateWidget(ComponentWidget* widget) override;
		// Draws the hinge point + swing axis so the offset can be placed by eye.
		virtual void OnRenderEditorGizmo(bool isSelected, bool& isHovering) override;

		void Open();
		void Close();
		void Toggle();
		bool IsDoorOpen() const { return _isOpen; }
		// The other leaf of a double door (found at play start), or null. Opening
		// or closing either leaf swings both.
		DoorComponent* GetPartner() const;
		// True while the leaf is still swinging (either way).
		bool IsSwinging() const { return std::fabs(_t - (_isOpen ? 1.0f : 0.0f)) > 1e-4f; }

		// Runtime lock, set by a game system (e.g. a home whose residents are in).
		// While locked AND fully closed, interacting does not open the door: it
		// shows `lockedPrompt` instead of the authored prompt and calls
		// `onLockedInteract` (knock, ring the bell, ...). An open door is never
		// locked. Play-only: never serialised, and cleared when play stops.
		using LockedInteractFn = std::function<void(DoorComponent*)>;
		void SetLock(const std::string& lockedPrompt, LockedInteractFn onLockedInteract);
		void ClearLock();
		bool IsLocked() const { return _locked; }
		bool IsLockEngaged() const { return _locked && !_isOpen && _t <= 1e-4f; }

		// Locked: the name + locked prompt instead of the authored prompt.
		virtual void OnGUI() override;

		// Sound slots ("" = silent; a comma list = random takes).
		const std::string& GetOpenSoundPath() const { return _openSoundPath; }
		const std::string& GetCloseSoundPath() const { return _closeSoundPath; }
		bool HasAuthoredSounds() const { return !_openSoundPath.empty() || !_closeSoundPath.empty(); }

		// Runtime fallback a game assigns to doors left silent in the editor
		// (e.g. from its own sound table at play start). Deliberately NOT
		// serialised: a game-state load restores components from saved json and
		// would wipe a fallback written into the authored slots - and saves would
		// carry every door's paths. Used only while the authored slot is empty.
		void SetFallbackSounds(const std::string& open, const std::string& close, float volume)
		{
			_fallbackOpenPath = open;
			_fallbackClosePath = close;
			_fallbackVolume = volume;
			_fallbackOpenSound = nullptr;
			_fallbackCloseSound = nullptr;
		}

	private:
		// Applies the current eased progress (_t) to the transform: slerps the
		// rotation from closed->open and orbits the position around the hinge.
		void ApplyAngle();
		// Removes/restores the door mesh from GI for the duration of a swing so the
		// per-frame movement doesn't re-voxelise the clipmap every frame.
		void SetSwingGiExclusion(bool excluded);

		// Play-time only: swap a frame-only triangle-mesh collider for a box that
		// also covers collider-less child meshes (glass panes), so the focus ray
		// (a physics query) hits the door through its glass. Returns true once
		// done or not applicable; false = retry next tick (async cook in flight).
		bool FitColliderToLeaf();
		void PlayDoorSound(const std::string& path, std::shared_ptr<SoundEffect>& master, float volume);

		// Play start: checks the authored hinge against the leaf itself and fixes
		// the RUNTIME hinge / angle (_effHinge / _effAngle; the authored fields
		// are untouched):
		//  - a double door (another leaf coplanar and edge to edge with this one)
		//    hinges on its OUTER edge and is linked to its partner;
		//  - a single door hinges on the edge opposite its handle (vertices that
		//    stand proud of the slab at handle height);
		//  - a hinge authored in the middle of the leaf snaps to the nearest edge;
		//  - the leaf opens toward the side with a ceiling over it (indoors), and
		//    both leaves of a pair always swing the same way.
		// Moving the hinge to the other edge keeps the side the door opens to.
		// Returns false while the mesh isn't loaded yet (retry next tick).
		struct HingePlan
		{
			math::Vector3 hinge;          // local
			float         angle = 0.0f;
			math::Vector3 openDir;        // world: the side the free edge swings toward
			math::Vector3 centre;         // world leaf centre
			DoorComponent* partner = nullptr;
			const char*   why = "";
			bool          applicable = false;   // false: not a door leaf, leave as authored
		};
		bool PlanHinge(HingePlan& out);
		bool CheckHinge();

	private:
		// --- Config (serialised + editor-exposed) ---
		float         _openAngle   = 90.0f;  // swing angle, degrees (sign = swing direction)
		float         _swingSpeed  = 220.0f; // degrees per second (sets swing duration)
		int32_t       _easing      = 5;      // easing_functions value (5 = EaseInOutQuad); -1 = linear. See Math/easing.h
		bool          _startOpen   = false;  // initial state when play begins
		float         _soundVolume = 0.8f;
		math::Vector3 _hingeOffset = math::Vector3::Zero; // hinge point in local space (origin->hinge)
		std::string   _openSoundPath;        // resource path, editor-assignable
		std::string   _closeSoundPath;

		// --- Runtime ---
		bool             _isOpen         = false; // target state
		float            _t              = 0.0f;  // swing progress, 0 = closed .. 1 = open
		bool             _closedCaptured = false; // captured the closed pose this play session
		math::Vector3    _closedPosition;         // authored (closed) local position to swing from
		math::Quaternion _closedRotation;         // authored (closed) local rotation to swing from
		math::Quaternion _openRotation;           // fully-open local rotation (slerp endpoint)

		// Hinge auto-fix + double-door pairing (see PlanHinge). _autoHinge is
		// authored (per-door opt-out); the rest is play-only.
		bool             _autoHinge      = true;
		bool             _hingeChecked   = false;
		float            _hingeCheckTime = 0.0f;
		math::Vector3    _effHinge;               // runtime hinge (authored or corrected)
		float            _effAngle       = 90.0f; // runtime open angle
		std::string      _partnerName;            // double-door partner entity
		bool             _quiet          = false; // swung by its partner: one sound per pair

		// While the door is mid-swing it's pulled out of GI so its per-frame motion
		// doesn't thrash the voxel clipmap; restored to its authored GI state once
		// it settles. _meshOriginalExclude remembers that authored state.
		bool             _giExcludedForSwing  = false;
		bool             _meshOriginalExclude = false;
		bool             _colliderFitted      = false; // FitColliderToLeaf done this play session

		// Master sounds (lazy-loaded) + in-flight clones held alive (AudioManager
		// keeps only weak refs).
		std::shared_ptr<SoundEffect> _openSound;
		std::shared_ptr<SoundEffect> _closeSound;
		std::vector<std::shared_ptr<SoundEffect>> _activeSounds;

		// Runtime-only fallback sounds (SetFallbackSounds; never serialised).
		std::string _fallbackOpenPath;
		std::string _fallbackClosePath;
		float       _fallbackVolume = 0.8f;
		std::shared_ptr<SoundEffect> _fallbackOpenSound;
		std::shared_ptr<SoundEffect> _fallbackCloseSound;

		// Runtime lock (SetLock / ClearLock; never serialised).
		bool             _locked = false;
		std::string      _lockedPrompt;
		LockedInteractFn _onLockedInteract;
	};
}
