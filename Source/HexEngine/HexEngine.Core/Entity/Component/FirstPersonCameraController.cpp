

#include "FirstPersonCameraController.hpp"
#include "RigidBody.hpp"
#include "../../Environment/IEnvironment.hpp"
#include "../../Input/InputSystem.hpp"
#include "../Entity.hpp"
#include "../Component/Camera.hpp"
#include "../../Environment/TimeManager.hpp"
#include "../../Scene/SceneManager.hpp"
#include "../../Input/CommandManager.hpp"
#include "../../Input/HCommand.hpp"
#include "../../Audio/AudioManager.hpp"
#include "../../Audio/SoundEffect.hpp"
#include "../../Math/FloatMath.hpp"
#include "../../Physics/PhysUtils.hpp"
#include "../../Physics/IPhysicsSystem.hpp"
#include "../../Graphics/Material.hpp"
#include "../../GUI/Elements/ComponentWidget.hpp"
#include "../../GUI/Elements/DragFloat.hpp"
#include "../../GUI/Elements/AssetSearch.hpp"
#include "../../Graphics/ITexture2D.hpp"
#include "../../Environment/LogFile.hpp"
#include "../../Scene/Scene.hpp"
#include "TerrainCutout.hpp"
#include <cfloat>
#include <cmath>
#include <dxgiformat.h>
#include <algorithm>

namespace HexEngine
{
	// Player options (game Options menu): invert vertical look, and tap Shift to
	// toggle sprint instead of holding it.
	HVar m_invertY("m_invertY", "Invert vertical mouse / right-stick look", false, false, true);
	HVar cl_toggleSprint("cl_toggleSprint", "Sprint key toggles running instead of being held", false, false, true);
	HVar cl_carrierDebug("cl_carrierDebug", "Log the player's moving-platform carry every physics tick", false, false, true);

	HEX_COMMAND(MoveForwards)
	{
		auto controller = reinterpret_cast<FirstPersonCameraController*>(param);

		if (pressed)
			controller->AddInputFlag(MoveFlag::MoveForwards);
		else
			controller->RemoveInputFlag(MoveFlag::MoveForwards);
	}

	HEX_COMMAND(MoveBackwards)
	{
		auto controller = reinterpret_cast<FirstPersonCameraController*>(param);

		if (pressed)
			controller->AddInputFlag(MoveFlag::MoveBackwards);
		else
			controller->RemoveInputFlag(MoveFlag::MoveBackwards);
	}

	HEX_COMMAND(MoveLeft)
	{
		auto controller = reinterpret_cast<FirstPersonCameraController*>(param);

		if (pressed)
			controller->AddInputFlag(MoveFlag::MoveLeft);
		else
			controller->RemoveInputFlag(MoveFlag::MoveLeft);
	}

	HEX_COMMAND(MoveRight)
	{
		auto controller = reinterpret_cast<FirstPersonCameraController*>(param);

		if (pressed)
			controller->AddInputFlag(MoveFlag::MoveRight);
		else
			controller->RemoveInputFlag(MoveFlag::MoveRight);
	}

	HEX_COMMAND(MoveUp)
	{
		auto controller = reinterpret_cast<FirstPersonCameraController*>(param);

		if (pressed)
			controller->AddInputFlag(MoveFlag::MoveUp);
		else
			controller->RemoveInputFlag(MoveFlag::MoveUp);
	}

	HEX_COMMAND(MoveDown)
	{
		auto controller = reinterpret_cast<FirstPersonCameraController*>(param);

		if (pressed)
			controller->AddInputFlag(MoveFlag::MoveDown);
		else
			controller->RemoveInputFlag(MoveFlag::MoveDown);
	}

	HEX_COMMAND(MoveRun)
	{
		auto controller = reinterpret_cast<FirstPersonCameraController*>(param);

		if (cl_toggleSprint._val.b)
		{
			// Only the player walks with this controller: one toggle state is enough.
			static bool s_sprintToggled = false;
			if (!pressed)
				return;
			s_sprintToggled = !s_sprintToggled;
			if (s_sprintToggled)
				controller->AddInputFlag(MoveFlag::MoveSprint);
			else
				controller->RemoveInputFlag(MoveFlag::MoveSprint);
			return;
		}

		if (pressed)
			controller->AddInputFlag(MoveFlag::MoveSprint);
		else
			controller->RemoveInputFlag(MoveFlag::MoveSprint);
	}

	FirstPersonCameraController::FirstPersonCameraController(Entity* entity) :
		UpdateComponent(entity)
	{
		if (auto* transform = entity->GetComponent<Transform>())
			transform->EnableInterpolation(true);

		g_pEnv->_inputSystem->AddInputListener(this, InputEvent::KeyDown | InputEvent::KeyUp | InputEvent::MouseDown | InputEvent::MouseUp | InputEvent::MouseWheel | InputEvent::MouseMove);

		CreateMovementBinds();
	}

	FirstPersonCameraController::FirstPersonCameraController(Entity* entity, FirstPersonCameraController* clone) :
		UpdateComponent(entity)
	{
		if (clone != nullptr)
		{
			_footstepSoundPath      = clone->_footstepSoundPath;
			_strideLength           = clone->_strideLength;
			_footstepVolume         = clone->_footstepVolume;
			_footstepPitchVariation = clone->_footstepPitchVariation;
		}

		if (auto* transform = entity->GetComponent<Transform>())
			transform->EnableInterpolation(true);

		g_pEnv->_inputSystem->AddInputListener(this, InputEvent::KeyDown | InputEvent::KeyUp | InputEvent::MouseDown | InputEvent::MouseUp | InputEvent::MouseWheel | InputEvent::MouseMove);

		CreateMovementBinds();
	}

	void FirstPersonCameraController::CreateMovementBinds()
	{
		if (g_pEnv == nullptr || g_pEnv->_commandManager == nullptr)
			return;
		auto* cm = g_pEnv->_commandManager;
		cm->CreateBind('W', "MoveForwards", this);
		cm->CreateBind('S', "MoveBackwards", this);
		cm->CreateBind('A', "MoveLeft", this);
		cm->CreateBind('D', "MoveRight", this);
		cm->CreateBind(VK_SPACE, "MoveUp", this);
		cm->CreateBind(VK_CONTROL, "MoveDown", this);
		cm->CreateBind(VK_SHIFT, "MoveRun", this);
	}

	FirstPersonCameraController::~FirstPersonCameraController()
	{
		g_pEnv->_inputSystem->RemoveInputListener(this);
	}

	void FirstPersonCameraController::Update(float frameTime)
	{
		(void)frameTime;
		PruneFinishedFootsteps();
	}

	void FirstPersonCameraController::SetControlEnabled(bool enabled)
	{
		_controlEnabled = enabled;
		if (!enabled)
			_flags = MoveNone; // drop held keys so movement doesn't resume mid-ride
		else
			// Re-claim the movement keys. A mounted vehicle rebinds W/A/S/D/Space to
			// itself and then hard-removes them on dismount, leaving them unbound;
			// re-asserting here restores walking whenever control returns to us.
			CreateMovementBinds();
	}

	void FirstPersonCameraController::FixedUpdate(float frameTime)
	{
		if (frameTime <= 0.0f)
			return;

		// Suspended while the player is riding a vehicle - DrivableComponent owns
		// the camera then.
		if (!_controlEnabled)
			return;

		auto* transform = GetEntity()->GetComponent<Transform>();
		auto* rigidBody = GetEntity()->GetComponent<RigidBody>();
		auto* bodyController = rigidBody ? rigidBody->GetIRigidBody() : nullptr;

		if (!transform || !bodyController)
			return;

		math::Vector3 planarRight = transform->GetRight();
		planarRight.y = 0.0f;

		if (planarRight.Length() <= FLT_EPSILON)
			planarRight = math::Vector3::Right;
		else
			planarRight.Normalize();

		math::Vector3 planarForward = -planarRight.Cross(math::Vector3::Up);

		if (planarForward.Length() <= FLT_EPSILON)
			planarForward = math::Vector3::Forward;
		else
			planarForward.Normalize();

		math::Vector3 planarVelocity;

		if ((_flags & MoveFlag::MoveForwards) != 0)
		{
			bool run = (_flags & MoveFlag::MoveSprint) != 0;
			const float moveSpeed = run ? _movementSpeed * _runMultiplier : _movementSpeed;

			planarVelocity += planarForward * moveSpeed;
		}

		if ((_flags & MoveFlag::MoveBackwards) != 0)
			planarVelocity -= planarForward * _movementSpeed;

		if ((_flags & MoveFlag::MoveRight) != 0)
			planarVelocity += planarRight * _strafeMovementSpeed;

		if ((_flags & MoveFlag::MoveLeft) != 0)
			planarVelocity -= planarRight * _strafeMovementSpeed;

		// --- Climbing onto a ledge (out of the water / onto a boat) ---
		const bool upHeld = (_flags & MoveFlag::MoveUp) != 0;
		const bool upPressed = upHeld && !_upWasDown;
		_upWasDown = upHeld;
		const bool forwardHeld = (_flags & MoveFlag::MoveForwards) != 0;
		if (_climbing)
		{
			// Up the face until the feet clear the lip, then step in over it.
			const math::Vector3 foot = bodyController->GetPhysicsPosition();
			math::Vector3 d;
			if (foot.y < _climbTopY + 0.06f)
				d = math::Vector3::Up * (3.0f * frameTime) + _climbForward * (0.25f * frameTime);
			else
			{
				const float step = 2.0f * frameTime;
				d = _climbForward * step - math::Vector3::Up * (1.0f * frameTime);
				_climbForwardLeft -= step;
			}
			_climbTimeLeft -= frameTime;
			bodyController->Move(d, 0.0f, frameTime);
			if (_climbForwardLeft <= 0.0f || _climbTimeLeft <= 0.0f)
			{
				_climbing = false;
				_swimming = false;
				_verticalVelocity = 0.0f;
			}
			UpdateCarrierAfterMove(bodyController, bodyController->IsOnGround(), frameTime);
			return;
		}

		// --- Swimming ---
		Scene* scene = GetEntity()->GetScene();
		if (scene != nullptr && scene->HasOcean())
		{
			const math::Vector3 foot = bodyController->GetPhysicsPosition();
			if (!_swimming)
			{
				// In: chest under open water. Below sea level under a roof (a subway,
				// a basement) or inside a terrain cutout (the water is cut away there,
				// a sunken bowl or trench) is dry - GetViewDepthBelowWater checks both.
				const math::Vector3 chest = foot + math::Vector3::Up * 1.2f;
				if (scene->GetViewDepthBelowWater(chest) > 0.0f)
				{
					_swimming = true;
					_swimTime = 0.0f;
					_swimVelocity = math::Vector3(planarVelocity.x, 0.0f, planarVelocity.z) * 0.5f;
					_verticalVelocity = 0.0f;
					ClearCarrier("into the water");
				}
			}
			// Out: wading up a slope until the water is below the hips. Plain
			// depth here, so swimming under a pier or a moored hull carries on.
			else if (scene->GetDepthBelowWater(foot + math::Vector3::Up * 1.0f) <= 0.0f)
			{
				_swimming = false;
				_verticalVelocity = 0.0f;
			}
		}
		else
			_swimming = false;

		if (_swimming)
		{
			_swimTime += frameTime;
			const math::Vector3 foot = bodyController->GetPhysicsPosition();
			const float water = scene->GetWaterHeight(foot.x, foot.z);

			// Out over a quay wall / onto a hull: swim into it.
			if (forwardHeld && TryStartClimb(foot, planarForward, water - 0.4f, water + 1.9f))
				return;

			// Strokes: slower than walking, eased in and out (water drags).
			const bool sprint = (_flags & MoveFlag::MoveSprint) != 0;
			const float speed = _swimSpeed * (sprint ? _swimSprintMultiplier : 1.0f);
			math::Vector3 target = planarVelocity;
			const float len = target.Length();
			if (len > 0.01f)
				target *= speed * std::min(1.0f, len / std::max(_movementSpeed, 0.1f)) / len;
			_swimVelocity += (target - _swimVelocity) * std::min(1.0f, frameTime * 2.5f);

			// Float with the eyes just above the surface (a slow bob); Ctrl dives,
			// Space comes back up.
			const float floatFoot = water + _swimEyeAboveWater - EyeHeight() + 0.05f * std::sin(_swimTime * 1.8f);
			float vy;
			if ((_flags & MoveFlag::MoveDown) != 0)
				vy = -1.6f;
			else if (upHeld && foot.y < floatFoot - 0.1f)
				vy = 2.0f;
			else
				vy = std::clamp((floatFoot - foot.y) * 2.0f, -1.0f, 1.4f);

			bodyController->Move((_swimVelocity + math::Vector3::Up * vy) * frameTime, 0.0f, frameTime);
			_distanceSinceStep = std::max(0.1f, _strideLength);   // no footsteps in the water
			return;
		}

		// On land: jump + forward at a waist-to-chest high ledge climbs onto it
		// (lower ones are just stepped / jumped onto).
		if (upPressed && forwardHeld && bodyController->IsOnGround())
		{
			const math::Vector3 foot = bodyController->GetPhysicsPosition();
			if (TryStartClimb(foot, planarForward, foot.y + 0.6f, foot.y + 1.6f))
				return;
		}

		// Ground stick: when grounded, bias the vertical velocity slightly DOWN
		// rather than zeroing it. A zero-vertical Move produces no DOWN collision,
		// so PhysX reports not-grounded the next tick - IsOnGround then flickers
		// 1/0 every frame, gravity accumulates unbounded while walking, and the
		// capsule tunnels through the floor on movement. The small downward bias
		// keeps the capsule pressed into the floor so ground contact stays
		// detected. Released while flying up (MoveUp) so lift-off still works.
		const float kGroundStickSpeed = 4.0f;
		const bool wantsUp = (_flags & MoveFlag::MoveUp) != 0;
		const bool isOnGround = bodyController->IsOnGround();
		if (isOnGround)
			_verticalVelocity = wantsUp ? 0.0f : -kGroundStickSpeed;
		else
			_verticalVelocity -= _gravityAcceleration * frameTime;

		float manualVerticalVelocity = 0.0f;
		if ((_flags & MoveFlag::MoveUp) != 0)
			manualVerticalVelocity += _verticalMovementSpeed;

		if ((_flags & MoveFlag::MoveDown) != 0)
			manualVerticalVelocity -= _verticalMovementSpeed;

		math::Vector3 displacement = (planarVelocity + (math::Vector3::Up * (_verticalVelocity + manualVerticalVelocity))) * frameTime;

		// Riding a bus/train: first put the capsule where the carrier has taken
		// it, then walk relative to that.
		const math::Vector3 dbgFoot0 = bodyController->GetPhysicsPosition();
		FollowCarrier(bodyController);
		const math::Vector3 dbgFoot1 = bodyController->GetPhysicsPosition();
		bodyController->Move(displacement, 0.0f, frameTime);
		const math::Vector3 dbgFoot2 = bodyController->GetPhysicsPosition();
		if (cl_carrierDebug._val.b && !_carrierName.empty())
		{
			auto* ground = bodyController->GetGroundBody();
			Entity* c = GetCarrier();
			const math::Vector3 ct = c != nullptr ? c->GetWorldTM().Translation() : math::Vector3::Zero;
			LOG_INFO("carry: foot0 (%.3f %.3f %.3f) follow (%.3f %.3f %.3f) moved (%.3f %.3f %.3f) ground %d body %p carrierT (%.3f %.3f %.3f) local (%.3f %.3f %.3f)",
				dbgFoot0.x, dbgFoot0.y, dbgFoot0.z, dbgFoot1.x, dbgFoot1.y, dbgFoot1.z, dbgFoot2.x, dbgFoot2.y, dbgFoot2.z,
				(int)bodyController->IsOnGround(), (void*)ground, ct.x, ct.y, ct.z, _carrierLocalFoot.x, _carrierLocalFoot.y, _carrierLocalFoot.z);
		}
		UpdateCarrierAfterMove(bodyController, bodyController->IsOnGround(), frameTime);

		// Footsteps: accumulate grounded horizontal distance and emit a step
		// every stride length. Distance-based cadence means sprinting (which
		// covers more ground per second) naturally produces faster footfalls.
		const float planarSpeed = planarVelocity.Length();
		const float stride = std::max(0.1f, _strideLength);
		if (isOnGround && planarSpeed > 0.1f)
		{
			_distanceSinceStep += planarSpeed * frameTime;
			if (_distanceSinceStep >= stride)
			{
				_distanceSinceStep = 0.0f;
				PlayFootstep();
			}
		}
		else
		{
			// Prime so the first step fires right as walking resumes / after
			// landing, instead of leaving a stride-length silent gap.
			_distanceSinceStep = stride;
		}
	}

	Entity* FirstPersonCameraController::FindCarrierFor(IRigidBody* groundBody)
	{
		// Only KINEMATIC bodies carry: they are moved by game code (vehicles,
		// lifts). Statics never move; dynamics are pushed around by physics.
		if (groundBody == nullptr || groundBody->IsCharacterController() || groundBody->GetBodyType() != IRigidBody::BodyType::Kinematic)
			return nullptr;
		auto* transform = groundBody->GetTransform();
		return transform != nullptr ? transform->GetEntity() : nullptr;
	}

	float FirstPersonCameraController::CarrierYaw(const math::Matrix& worldTM)
	{
		// Rotation about +Y (counter-clockwise seen from above) taking +X to the
		// carrier's right axis - the same sense as Camera yaw.
		math::Vector3 right(worldTM._11, worldTM._12, worldTM._13);
		return std::atan2(-right.z, right.x);
	}

	float FirstPersonCameraController::EyeHeight() const
	{
		auto* camera = GetEntity()->GetComponent<Camera>();
		return camera != nullptr ? camera->GetViewOffset().y : 1.67f;
	}

	bool FirstPersonCameraController::TryStartClimb(const math::Vector3& foot, const math::Vector3& forward, float minTopY, float maxTopY)
	{
		const LayerMask solid = LAYERMASK(Layer::StaticGeometry) | LAYERMASK(Layer::DynamicGeometry);
		const std::vector<Entity*> self = { GetEntity() };
		// A face right in front, at chest height (or just under the lip).
		const float faceY = std::clamp(maxTopY - 0.35f, foot.y + 0.3f, foot.y + 1.3f);
		RayHit wall;
		if (!PhysUtils::RayCast(math::Ray(math::Vector3(foot.x, faceY, foot.z), forward), 0.85f, solid, &wall, self))
			return false;
		if (std::fabs(wall.normal.y) > 0.6f)
			return false;   // a slope or step: walk / swim up it
		// Its top: down from above, a little in from the face.
		const math::Vector3 in = wall.position + forward * 0.4f;
		RayHit top;
		const float startY = maxTopY + 0.4f;
		if (!PhysUtils::RayCast(math::Ray(math::Vector3(in.x, startY, in.z), math::Vector3(0.0f, -1.0f, 0.0f)), startY - minTopY + 0.1f, solid, &top, self))
			return false;
		if (top.normal.y < 0.7f || top.position.y < minTopY || top.position.y > maxTopY || top.distance < 0.05f)
			return false;
		// Deep enough to stand on (a quay, a deck, a wall top) - not a fence or
		// railing top: the same surface ~0.35 m further in.
		RayHit deeper;
		const math::Vector3 in2 = in + forward * 0.35f;
		if (!PhysUtils::RayCast(math::Ray(math::Vector3(in2.x, startY, in2.z), math::Vector3(0.0f, -1.0f, 0.0f)), startY - minTopY + 0.1f, solid, &deeper, self) ||
			std::fabs(deeper.position.y - top.position.y) > 0.2f || deeper.normal.y < 0.7f)
			return false;
		// Room to stand on it.
		RayHit head;
		if (PhysUtils::RayCast(math::Ray(top.position + math::Vector3(0.0f, 0.05f, 0.0f), math::Vector3::Up), 1.6f, solid, &head, self))
			return false;
		_climbing = true;
		_climbTopY = top.position.y;
		_climbForward = forward;
		_climbForwardLeft = 0.55f;
		_climbTimeLeft = 2.5f;
		_verticalVelocity = 0.0f;
		LOG_DEBUG("FirstPersonCameraController: climbing onto '%s' (top %.2f, foot %.2f)",
			top.entity != nullptr ? top.entity->GetName().c_str() : "?", top.position.y, foot.y);
		return true;
	}

	Entity* FirstPersonCameraController::GetCarrier() const
	{
		if (_carrierName.empty())
			return nullptr;
		auto* scene = GetEntity()->GetScene();
		return scene != nullptr ? scene->GetEntityByName(_carrierName) : nullptr;
	}

	void FirstPersonCameraController::ClearCarrier(const char* reason)
	{
		if (_carrierName.empty())
			return;
		LOG_DEBUG("FirstPersonCameraController: off '%s' (%s)", _carrierName.c_str(), reason);
		_carrierName.clear();
		RestoreEyeHeight();
		_carrierAirTime = 0.0f;
		if (auto* transform = GetEntity()->GetComponent<Transform>())
			transform->EnableInterpolation(_interpolationBeforeCarry);
	}

	void FirstPersonCameraController::FollowCarrier(IRigidBody* body)
	{
		if (_carrierName.empty() || body == nullptr)
			return;
		Entity* carrier = GetCarrier();
		if (carrier == nullptr)
		{
			ClearCarrier("carrier gone");
			return;
		}

		const math::Matrix tm = carrier->GetWorldTM();
		const math::Vector3 target = math::Vector3::Transform(_carrierLocalFoot, tm);
		const math::Vector3 foot = body->GetPhysicsPosition();
		const math::Vector3 delta = target - foot;
		// A huge jump means the carrier teleported (respawned / reset) - let go.
		if (delta.LengthSquared() > 100.0f)
		{
			LOG_INFO("FirstPersonCameraController: carrier jump foot (%.2f %.2f %.2f) target (%.2f %.2f %.2f)", foot.x, foot.y, foot.z, target.x, target.y, target.z);
			ClearCarrier("carrier jumped");
			return;
		}

		if (delta.LengthSquared() > 1e-8f)
		{
			body->UpdatePosePosition(target);
			if (auto* transform = GetEntity()->GetComponent<Transform>())
				transform->SetPositionNoNotify(target);
		}

		// Turn with the carrier so the view stays fixed relative to the cabin.
		const float yaw = CarrierYaw(tm);
		float dYaw = yaw - _carrierYaw;
		while (dYaw > 3.14159265f) dYaw -= 6.2831853f;
		while (dYaw < -3.14159265f) dYaw += 6.2831853f;
		_carrierYaw = yaw;
		if (std::fabs(dYaw) > 1e-6f)
		{
			if (auto* camera = GetEntity()->GetComponent<Camera>())
				camera->SetYaw(camera->GetYaw() + ToDegree(dYaw));
		}
	}

	void FirstPersonCameraController::UpdateCarrierAfterMove(IRigidBody* body, bool onGround, float frameTime)
	{
		Entity* carrier = onGround ? FindCarrierFor(body->GetGroundBody()) : nullptr;
		if (carrier == nullptr && !_carrierName.empty() && !onGround)
		{
			// A hop or a stumble inside the cabin: keep riding for a moment.
			_carrierAirTime += frameTime;
			if (_carrierAirTime < 1.5f)
				carrier = GetCarrier();
		}

		if (carrier == nullptr)
		{
			if (!_carrierName.empty())
			{
				const math::Vector3 f = body->GetPhysicsPosition();
				LOG_DEBUG("FirstPersonCameraController: no carrier under foot (%.2f %.2f %.2f) onGround %d air %.2f", f.x, f.y, f.z, (int)onGround, _carrierAirTime);
			}
			ClearCarrier("not standing on it");
			return;
		}

		const math::Matrix tm = carrier->GetWorldTM();
		if (_carrierName != carrier->GetName())
		{
			if (_carrierName.empty())
			{
				if (auto* transform = GetEntity()->GetComponent<Transform>())
				{
					_interpolationBeforeCarry = transform->IsInterpolationEnabled();
					// Positioned every frame from the carrier - tick-to-tick
					// interpolation would trail the moving cabin.
					transform->EnableInterpolation(false);
				}
			}
			_carrierName = carrier->GetName();
			_carrierYaw = CarrierYaw(tm);
			LOG_DEBUG("FirstPersonCameraController: riding '%s'", _carrierName.c_str());
		}
		if (onGround)
			_carrierAirTime = 0.0f;

		_carrierLocalFoot = math::Vector3::Transform(body->GetPhysicsPosition(), tm.Invert());
	}

	void FirstPersonCameraController::PostUpdate(float frameTime)
	{
		(void)frameTime;
		if (!_controlEnabled)
			return;
		auto* rigidBody = GetEntity()->GetComponent<RigidBody>();
		if (cl_carrierDebug._val.b && rigidBody != nullptr && rigidBody->GetIRigidBody() != nullptr)
		{
			const math::Vector3 f = rigidBody->GetIRigidBody()->GetPhysicsPosition();
			Entity* c = GetCarrier();
			const math::Vector3 ct = c != nullptr ? c->GetWorldTM().Translation() : math::Vector3::Zero;
			LOG_INFO("carry post: foot (%.3f %.3f %.3f) carrierT (%.3f %.3f %.3f)", f.x, f.y, f.z, ct.x, ct.y, ct.z);
		}
		FollowCarrier(rigidBody != nullptr ? rigidBody->GetIRigidBody() : nullptr);
		FitEyeUnderCeiling();
		// Camera::Update already built this frame's view from the old spot.
		if (auto* camera = GetEntity()->GetComponent<Camera>())
			camera->RefreshViewMatrix();
	}

	void FirstPersonCameraController::FitEyeUnderCeiling()
	{
		auto* camera = GetEntity()->GetComponent<Camera>();
		if (camera == nullptr || _carrierName.empty())
			return;
		if (!_eyeLowered)
			_defaultEyeHeight = camera->GetViewOffset().y;

		const math::Vector3 foot = GetEntity()->GetWorldTM().Translation();
		// Start the probe at head height so seat backs / handrails don't count -
		// only a real ceiling lowers the eye, and never below 1.4 m.
		constexpr float kProbeStart = 1.4f;
		const math::Ray ray(foot + math::Vector3(0.0f, kProbeStart, 0.0f), math::Vector3(0.0f, 1.0f, 0.0f));
		RayHit hit;
		const std::vector<Entity*> ignore{ GetEntity() };
		float eye = _defaultEyeHeight;
		if (PhysUtils::RayCast(ray, _defaultEyeHeight, LAYERMASK(Layer::StaticGeometry) | LAYERMASK(Layer::DynamicGeometry), &hit, ignore))
			eye = std::min(_defaultEyeHeight, kProbeStart + hit.distance - 0.15f);
		eye = std::max(eye, kProbeStart);
		math::Vector3 offset = camera->GetViewOffset();
		if (std::fabs(offset.y - eye) > 1e-3f)
		{
			// Ease towards it so stepping under a lower bit isn't a pop.
			offset.y += (eye - offset.y) * 0.25f;
			camera->SetViewOffset(offset);
		}
		_eyeLowered = true;
	}

	void FirstPersonCameraController::RestoreEyeHeight()
	{
		if (!_eyeLowered)
			return;
		_eyeLowered = false;
		if (auto* camera = GetEntity()->GetComponent<Camera>())
		{
			math::Vector3 offset = camera->GetViewOffset();
			offset.y = _defaultEyeHeight;
			camera->SetViewOffset(offset);
		}
	}

	void FirstPersonCameraController::AddInputFlag(MoveFlag flag)
	{
		_flags |= flag;
	}

	void FirstPersonCameraController::RemoveInputFlag(MoveFlag flag)
	{
		_flags &= ~flag;
	}

	void FirstPersonCameraController::PlayFootstep()
	{
		if (g_pEnv->_audioManager == nullptr)
			return;

		// Resolve which sound to play: raycast straight down from the player to
		// find the surface under it; if that surface's material specifies its own
		// footstep sound, use it, otherwise fall back to the controller default.
		std::string soundPath = _footstepSoundPath;
		if (auto* tf = GetEntity()->GetComponent<Transform>(); tf != nullptr)
		{
			const math::Vector3 origin = tf->GetPosition();
			math::Ray ray(origin, math::Vector3(0.0f, -1.0f, 0.0f));
			RayHit hit;
			const std::vector<Entity*> ignore{ GetEntity() };
			if (PhysUtils::RayCast(ray, std::max(0.1f, _footstepRayDistance),
				LAYERMASK(Layer::StaticGeometry) | LAYERMASK(Layer::DynamicGeometry), &hit, ignore))
			{
				if (auto mat = hit.material.lock(); mat != nullptr)
				{
					// Precedence: a per-region surface-ID map sound (atlas / splatmap
					// materials) wins; otherwise the material's single footstep sound;
					// otherwise the controller default already in soundPath.
					std::string resolved;
					const std::string& surfaceMap = mat->GetFootstepSurfaceMapPath();
					if (!surfaceMap.empty())
					{
						const int32_t id = SampleFootstepSurfaceId(surfaceMap, hit.uv.x, hit.uv.y);
						if (id >= 0)
						{
							const std::string& s = mat->GetFootstepSurfaceSound(id);
							if (!s.empty())
								resolved = s;
						}
					}
					if (resolved.empty() && !mat->GetFootstepSoundPath().empty())
						resolved = mat->GetFootstepSoundPath();
					if (!resolved.empty())
						soundPath = resolved;
				}
			}
		}
		if (soundPath.empty())
			return;

		// Lazily load + cache the master sound for this path (the default and
		// each material's footstep sound each get their own cached entry).
		auto& master = _footstepSoundCache[soundPath];
		if (master == nullptr)
			master = SoundEffect::Create(soundPath);
		if (master == nullptr)
			return;

		// Fresh instance per step so rapid footfalls overlap cleanly.
		auto step = master->CreatePlaybackClone();
		if (step == nullptr)
			return;
		step->SetVolume(_footstepVolume);
		// Small per-step pitch jitter so repeated steps don't sound identical.
		step->SetPitch(GetRandomFloat(-_footstepPitchVariation, _footstepPitchVariation));
		// 2D: the listener IS the player, so the player's own footsteps play
		// centred at full volume - no 3D positioning needed.
		g_pEnv->_audioManager->Play(step);
		// AudioManager keeps only a weak ref; hold the clone until it finishes
		// (PruneFinishedFootsteps drops it once IsPlaying() goes false).
		_activeFootsteps.push_back(std::move(step));
	}

	int32_t FirstPersonCameraController::SampleFootstepSurfaceId(const std::string& mapPath, float u, float v)
	{
		// Lazily decode the surface-ID map to CPU pixels once and cache them. The
		// map's RED channel encodes the surface id; we nearest-sample at the hit UV.
		// (Mirrors the GI material-texel CPU read in DiffuseGI.)
		auto& m = _footstepSurfaceMapCache[mapPath];
		if (!m.loaded)
		{
			m.loaded = true;
			if (auto tex = ITexture2D::Create(mapPath); tex != nullptr)
			{
				m.width = std::max(1, tex->GetWidth());
				m.height = std::max(1, tex->GetHeight());
				tex->GetPixels(m.pixels);
				const size_t tight = static_cast<size_t>(m.width) * static_cast<size_t>(m.height) * 4u;
				if (m.pixels.size() >= tight)
				{
					const uint32_t fmt = tex->GetFormat();
					m.isBgra =
						(fmt == DXGI_FORMAT_B8G8R8A8_UNORM) ||
						(fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) ||
						(fmt == DXGI_FORMAT_B8G8R8X8_UNORM) ||
						(fmt == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB);
					m.valid = true;
				}
			}
		}
		if (!m.valid)
			return -1;

		u = u - std::floor(u);
		v = v - std::floor(v);
		if (u < 0.0f) u += 1.0f;
		if (v < 0.0f) v += 1.0f;

		const int32_t x = std::clamp(static_cast<int32_t>(u * static_cast<float>(m.width - 1) + 0.5f), 0, m.width - 1);
		const int32_t y = std::clamp(static_cast<int32_t>(v * static_cast<float>(m.height - 1) + 0.5f), 0, m.height - 1);
		const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(m.width) + static_cast<size_t>(x)) * 4u;
		if (idx + 3u >= m.pixels.size())
			return -1;
		const size_t cR = m.isBgra ? 2u : 0u;
		return static_cast<int32_t>(m.pixels[idx + cR]);
	}

	void FirstPersonCameraController::PruneFinishedFootsteps()
	{
		if (_activeFootsteps.empty())
			return;
		_activeFootsteps.erase(
			std::remove_if(_activeFootsteps.begin(), _activeFootsteps.end(),
				[](const std::shared_ptr<SoundEffect>& s) { return !s || !s->IsPlaying(); }),
			_activeFootsteps.end());
	}

	void FirstPersonCameraController::Serialize(json& data, JsonFile* file)
	{
		SERIALIZE_VALUE(_footstepSoundPath);
		SERIALIZE_VALUE(_strideLength);
		SERIALIZE_VALUE(_footstepVolume);
		SERIALIZE_VALUE(_footstepPitchVariation);
	}

	void FirstPersonCameraController::Deserialize(json& data, JsonFile* file, uint32_t mask)
	{
		DESERIALIZE_VALUE(_footstepSoundPath);
		DESERIALIZE_VALUE(_strideLength);
		DESERIALIZE_VALUE(_footstepVolume);
		DESERIALIZE_VALUE(_footstepPitchVariation);
	}

	bool FirstPersonCameraController::CreateWidget(ComponentWidget* widget)
	{
		const int32_t fullWidth = widget->GetSize().x - 20;

		// Default footstep sound (used when the surface material doesn't specify
		// its own). Per-surface sounds are assigned on each Material in the
		// material editor; this is the fallback.
		auto* soundSearch = new AssetSearch(widget, widget->GetNextPos(), Point(fullWidth, 84),
			L"Default Footstep Sound", { ResourceType::Audio },
			[this](AssetSearch*, const AssetSearchResult& result)
			{
				const fs::path& chosen = !result.assetPath.empty() ? result.assetPath : result.absolutePath;
				_footstepSoundPath = chosen.string();
				_footstepSoundCache.clear(); // drop cached masters so the new sound loads
			});
		if (!_footstepSoundPath.empty())
			soundSearch->SetValue(std::wstring(_footstepSoundPath.begin(), _footstepSoundPath.end()));

		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Stride Length (m)", &_strideLength, 0.3f, 8.0f, 0.05f);
		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Footstep Volume", &_footstepVolume, 0.0f, 1.0f, 0.01f);
		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Pitch Variation", &_footstepPitchVariation, 0.0f, 0.5f, 0.01f);
		return true;
	}

	bool FirstPersonCameraController::OnInputEvent(InputEvent event, InputData* data)
	{
		if (!_controlEnabled)
			return false;

		if (event == InputEvent::MouseMove && data->MouseMove.absolute == false)
		{
			Camera* camera = GetEntity()->GetComponent<Camera>();

			if (g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera() == camera)
			{
				if (data->MouseMove.x != 0.0f)
				{
					camera->SetYaw(camera->GetYaw() - data->MouseMove.x);
				}
				if (data->MouseMove.y != 0.0f)
				{
					camera->SetPitch(camera->GetPitch() + (m_invertY._val.b ? data->MouseMove.y : -data->MouseMove.y));
				}
			}
		}

		return false;
	}
}
