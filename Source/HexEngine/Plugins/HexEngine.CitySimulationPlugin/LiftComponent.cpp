#include "LiftComponent.hpp"
#include <HexEngine.Core/Entity/Entity.hpp>
#include <HexEngine.Core/Entity/Component/Transform.hpp>
#include <HexEngine.Core/Entity/Component/Camera.hpp>
#include <HexEngine.Core/Entity/Component/RigidBody.hpp>
#include <HexEngine.Core/Entity/Component/StaticMeshComponent.hpp>
#include <HexEngine.Core/Entity/Component/FirstPersonCameraController.hpp>
#include <HexEngine.Core/Physics/IRigidBody.hpp>
#include <HexEngine.Core/Audio/SoundEffect.hpp>
#include <HexEngine.Core/Environment/IEnvironment.hpp>
#include <HexEngine.Core/Environment/TimeManager.hpp>
#include <HexEngine.Core/Graphics/DebugRenderer.hpp>
#include <HexEngine.Core/Graphics/IGraphicsDevice.hpp>
#include <HexEngine.Core/Graphics/IFontResource.hpp>
#include <HexEngine.Core/GUI/UIManager.hpp>
#include <HexEngine.Core/GUI/GuiRenderer.hpp>
#include <HexEngine.Core/GUI/Elements/ComponentWidget.hpp>
#include <HexEngine.Core/GUI/Elements/DragFloat.hpp>
#include <HexEngine.Core/GUI/Elements/DragInt.hpp>
#include <HexEngine.Core/GUI/Elements/LineEdit.hpp>
#include <HexEngine.Core/Input/InputSystem.hpp>
#include <HexEngine.Core/Scene/Scene.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
	// Trip timeline (real seconds from the button press).
	constexpr float kFadeOutStart = 0.35f;
	constexpr float kFadeOutEnd = 0.85f;	// black: the player is moved here
	constexpr float kFadeInStart = 1.45f;
	constexpr float kFadeInEnd = 1.95f;
	constexpr float kTripEnd = 3.2f;		// the floor name has faded out
	constexpr float kArrivalDoorHold = 1.2f;	// target doors stay open after the fade-in starts
	constexpr float kSelectDelay = 1.2f;	// E selection: leave this long after the last press
	constexpr float kSelectCancelDistance = 4.0f;

	struct Trip
	{
		bool active = false;
		HexEngine::Scene* scene = nullptr;
		std::string fromName;
		std::string toName;
		std::string title;
		float t = 0.0f;
		bool moved = false;
		uint64_t lastTickFrame = (uint64_t)-1;
	};
	Trip s_trip;

	float RealFrameTime()
	{
		if (HexEngine::g_pEnv == nullptr || HexEngine::g_pEnv->_timeManager == nullptr)
			return 0.0f;
		return std::clamp(HexEngine::g_pEnv->_timeManager->GetFrameTime(), 0.0f, 0.1f);
	}

	uint64_t FrameCount()
	{
		return (HexEngine::g_pEnv != nullptr && HexEngine::g_pEnv->_timeManager != nullptr)
			? HexEngine::g_pEnv->_timeManager->_frameCount : 0;
	}

	float Smooth(float x)
	{
		x = std::clamp(x, 0.0f, 1.0f);
		return x * x * (3.0f - 2.0f * x);
	}

	HexEngine::Entity* FindPlayer(HexEngine::Scene* scene, HexEngine::Camera** cameraOut)
	{
		auto* camera = scene != nullptr ? scene->GetMainCamera() : nullptr;
		auto* player = camera != nullptr ? camera->GetEntity() : nullptr;
		if (player == nullptr || player->GetComponent<HexEngine::FirstPersonCameraController>() == nullptr)
			return nullptr;
		if (cameraOut != nullptr)
			*cameraOut = camera;
		return player;
	}

	std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

	// Number keys pick a floor on the lift the player is looking at. One
	// listener for every lift; registered while the game runs.
	struct LiftKeyListener : public HexEngine::IInputListener
	{
		bool registered = false;
		virtual bool OnInputEvent(HexEngine::InputEvent event, HexEngine::InputData* data) override
		{
			if (event != HexEngine::InputEvent::KeyDown || data == nullptr || s_trip.active)
				return false;
			auto* lift = dynamic_cast<LiftComponent*>(HexEngine::InteractionComponent::GetFocused());
			if (lift == nullptr)
				return false;
			const auto key = data->KeyDown.key;
			int32_t floor = -1;
			if (key >= '0' && key <= '9')
				floor = (int32_t)(key - '0');
			else if (key == 'G')
				floor = 0;
			if (floor >= 0)
				lift->RequestFloor(floor);
			return false;	// don't consume
		}
	};
	LiftKeyListener s_keys;

	void EnsureKeyListener(bool wanted)
	{
		if (HexEngine::g_pEnv == nullptr || HexEngine::g_pEnv->_inputSystem == nullptr)
			return;
		if (wanted && !s_keys.registered)
		{
			HexEngine::g_pEnv->_inputSystem->AddInputListener(&s_keys, HexEngine::InputEvent::KeyDown);
			s_keys.registered = true;
		}
		else if (!wanted && s_keys.registered)
		{
			HexEngine::g_pEnv->_inputSystem->RemoveInputListener(&s_keys);
			s_keys.registered = false;
		}
	}

	void EndTrip()
	{
		if (s_trip.scene != nullptr)
			s_trip.scene->RemoveScreenOverlay(&s_trip);
		s_trip = Trip();
	}

	void DrawTripOverlay()
	{
		using namespace HexEngine;
		if (!s_trip.active || g_pEnv == nullptr)
			return;
		auto* renderer = g_pEnv->GetUIManager().GetRenderer();
		if (renderer == nullptr)
			return;
		const auto vp = g_pEnv->_graphicsDevice->GetBackBufferViewport();
		const int32_t w = (int32_t)vp.width, h = (int32_t)vp.height;
		const float t = s_trip.t;

		float black = 0.0f;
		if (t < kFadeOutEnd)
			black = Smooth((t - kFadeOutStart) / (kFadeOutEnd - kFadeOutStart));
		else if (t < kFadeInStart)
			black = 1.0f;
		else
			black = 1.0f - Smooth((t - kFadeInStart) / (kFadeInEnd - kFadeInStart));
		if (black > 0.001f)
			renderer->FillQuad(0, 0, w, h, math::Color(0.0f, 0.0f, 0.0f, black));

		// The floor name: in over the black, out after the fade-in.
		float label = 0.0f;
		if (t >= kFadeOutEnd - 0.2f)
			label = Smooth((t - (kFadeOutEnd - 0.2f)) / 0.3f) * (1.0f - Smooth((t - (kTripEnd - 0.6f)) / 0.6f));
		auto* font = renderer->_style.font.get();
		if (label > 0.01f && font != nullptr && !s_trip.title.empty())
		{
			renderer->PrintText(font, (uint8_t)Style::FontSize::VeryLarge, w / 2, (int32_t)(h * 0.42f),
				math::Color(1.0f, 0.92f, 0.75f, label), FontAlign::CentreLR | FontAlign::CentreUD, Wide(s_trip.title),
				TextEffectSettings::Outline(math::Color(0.0f, 0.0f, 0.0f, label), 2.0f));
		}
	}
}

LiftComponent::LiftComponent(HexEngine::Entity* entity) :
	InteractionComponent(entity)
{
}

LiftComponent::LiftComponent(HexEngine::Entity* entity, LiftComponent* copy) :
	InteractionComponent(entity, copy)
{
	if (copy != nullptr)
	{
		_liftGroup = copy->_liftGroup;
		_floorNumber = copy->_floorNumber;
		_floorName = copy->_floorName;
		_arrivalOffset = copy->_arrivalOffset;
		_doorSlide = copy->_doorSlide;
		_doorSeconds = copy->_doorSeconds;
		_doorOpenSoundPath = copy->_doorOpenSoundPath;
		_doorCloseSoundPath = copy->_doorCloseSoundPath;
		_chimeSoundPath = copy->_chimeSoundPath;
		_soundVolume = copy->_soundVolume;
	}
}

void LiftComponent::Destroy()
{
	if (s_trip.active && (s_trip.scene == GetEntity()->GetScene()) &&
		(s_trip.fromName == GetEntity()->GetName() || s_trip.toName == GetEntity()->GetName()))
		EndTrip();
	// Scenes unload before plugins: never leave the listener pointing into an
	// unloaded DLL. The next running lift re-registers it.
	EnsureKeyListener(false);
	_activeSounds.clear();
	_soundMasters.clear();
	InteractionComponent::Destroy();
}

std::string LiftComponent::GetFloorLabel() const
{
	return _floorNumber == 0 ? std::string("G") : std::to_string(_floorNumber);
}

std::string LiftComponent::GetFloorTitle() const
{
	if (!_floorName.empty())
		return _floorName;
	return _floorNumber == 0 ? std::string("Ground Floor") : "Floor " + std::to_string(_floorNumber);
}

std::vector<LiftComponent*> LiftComponent::GetLandings() const
{
	std::vector<LiftComponent*> out;
	auto* scene = GetEntity()->GetScene();
	if (scene == nullptr || _liftGroup.empty())
		return out;
	std::vector<LiftComponent*> all;
	scene->GetComponents<LiftComponent>(all);
	for (auto* lift : all)
	{
		if (lift != nullptr && lift->GetEntity() != nullptr && !lift->GetEntity()->IsPendingDeletion() && lift->_liftGroup == _liftGroup)
			out.push_back(lift);
	}
	std::sort(out.begin(), out.end(), [](LiftComponent* a, LiftComponent* b) { return a->_floorNumber < b->_floorNumber; });
	return out;
}

LiftComponent* LiftComponent::FindLanding(int32_t floor) const
{
	for (auto* lift : GetLandings())
	{
		if (lift->_floorNumber == floor)
			return lift;
	}
	return nullptr;
}

math::Vector3 LiftComponent::GetArrivalWorld() const
{
	return math::Vector3::Transform(_arrivalOffset, GetEntity()->GetWorldTM());
}

math::Vector3 LiftComponent::GetOutwardWorld() const
{
	math::Vector3 out = math::Vector3::TransformNormal(math::Vector3(0.0f, 0.0f, 1.0f), GetEntity()->GetWorldTM());
	out.y = 0.0f;
	if (out.LengthSquared() < 1e-6f)
		return math::Vector3(0.0f, 0.0f, 1.0f);
	out.Normalize();
	return out;
}

bool LiftComponent::RequestFloor(int32_t floor)
{
	if (s_trip.active || HexEngine::g_pEnv == nullptr || !HexEngine::g_pEnv->IsGameRunning())
		return false;
	_selectedFloor = -1;
	_selectTimer = 0.0f;
	if (floor == _floorNumber)
	{
		// Already here: just open the doors for a moment.
		SetDoorTarget(1.0f, true);
		_closeTimer = 2.0f;
		return false;
	}
	auto* target = FindLanding(floor);
	if (target == nullptr || target == this)
		return false;

	s_trip = Trip();
	s_trip.active = true;
	s_trip.scene = GetEntity()->GetScene();
	s_trip.fromName = GetEntity()->GetName();
	s_trip.toName = target->GetEntity()->GetName();
	s_trip.title = target->GetFloorTitle();
	s_trip.scene->AddScreenOverlay(&s_trip, []() { DrawTripOverlay(); });

	PlaySound(_chimeSoundPath, true);
	SetDoorTarget(1.0f, true);
	_closeTimer = 0.0f;
	LOG_INFO("Lift '%s': %s -> %s", _liftGroup.c_str(), GetFloorLabel().c_str(), target->GetFloorLabel().c_str());
	return true;
}

void LiftComponent::Callback()
{
	// E steps the floor selection; the lift leaves kSelectDelay after the last press.
	if (s_trip.active)
		return;
	const auto landings = GetLandings();
	if (landings.size() < 2)
		return;
	const int32_t from = _selectedFloor >= 0 ? _selectedFloor : _floorNumber;
	int32_t index = 0;
	for (int32_t i = 0; i < (int32_t)landings.size(); ++i)
	{
		if (landings[i]->_floorNumber == from)
			index = i;
	}
	for (int32_t step = 1; step <= (int32_t)landings.size(); ++step)
	{
		auto* next = landings[(index + step) % landings.size()];
		if (next != this)
		{
			_selectedFloor = next->_floorNumber;
			break;
		}
	}
	_selectTimer = kSelectDelay;
}

void LiftComponent::SetDoorTarget(float target, bool playSound)
{
	target = std::clamp(target, 0.0f, 1.0f);
	if (std::fabs(target - _doorTarget) < 1e-3f)
		return;
	_doorTarget = target;
	if (playSound)
		PlaySound(target > 0.5f ? _doorOpenSoundPath : _doorCloseSoundPath, true);
}

void LiftComponent::SnapDoors(float amount)
{
	_doorOpen = _doorTarget = std::clamp(amount, 0.0f, 1.0f);
	ApplyLeaves();
}

void LiftComponent::CollectLeaves()
{
	_leavesCollected = true;
	_leaves.clear();
	auto endsWith = [](const std::string& s, const char* suffix)
	{
		const size_t n = std::strlen(suffix);
		return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
	};
	for (auto* child : GetEntity()->GetChildren())
	{
		if (child == nullptr)
			continue;
		const std::string& name = child->GetName();
		float side = 0.0f;
		if (endsWith(name, "_DoorL"))
			side = -1.0f;
		else if (endsWith(name, "_DoorR"))
			side = 1.0f;
		if (side == 0.0f)
			continue;
		auto* tf = child->GetComponent<HexEngine::Transform>();
		if (tf == nullptr)
			continue;
		// Sliding leaves would re-voxelise GI every frame of the slide.
		if (auto* mesh = child->GetComponent<HexEngine::StaticMeshComponent>())
			mesh->SetExcludeFromGI(true);
		_leaves.push_back({ name, tf->GetPosition(), side });
	}
}

void LiftComponent::ApplyLeaves()
{
	if (!_leavesCollected)
		CollectLeaves();
	auto* scene = GetEntity()->GetScene();
	const float eased = Smooth(_doorOpen);
	for (const auto& leaf : _leaves)
	{
		auto* e = scene->GetEntityByName(leaf.entityName);
		auto* tf = e != nullptr ? e->GetComponent<HexEngine::Transform>() : nullptr;
		if (tf != nullptr)
			tf->SetPosition(leaf.closedLocal + math::Vector3(leaf.side * _doorSlide * eased, 0.0f, 0.0f));	// parent-local
	}
}

void LiftComponent::PlaySound(const std::string& path, bool positional)
{
	using namespace HexEngine;
	if (path.empty() || g_pEnv == nullptr || g_pEnv->_audioManager == nullptr)
		return;
	_activeSounds.erase(std::remove_if(_activeSounds.begin(), _activeSounds.end(),
		[](const std::shared_ptr<SoundEffect>& s) { return s == nullptr || !s->IsPlaying(); }), _activeSounds.end());
	auto& master = _soundMasters[path];
	if (master == nullptr)
		master = SoundEffect::Create(path);
	auto clone = master != nullptr ? master->CreatePlaybackClone() : nullptr;
	if (clone == nullptr)
		return;
	clone->SetVolume(std::clamp(_soundVolume, 0.0f, 1.0f));
	if (positional)
	{
		clone->SetRadius(14.0f);
		g_pEnv->_audioManager->Play(clone, GetEntity()->GetWorldTM().Translation() + math::Vector3(0.0f, 1.4f, 0.0f));
	}
	else
		g_pEnv->_audioManager->Play(clone);
	_activeSounds.push_back(std::move(clone));
}

void LiftComponent::UpdateTrip(float dt)
{
	using namespace HexEngine;
	auto* scene = s_trip.scene;
	auto* fromEntity = scene != nullptr ? scene->GetEntityByName(s_trip.fromName) : nullptr;
	auto* toEntity = scene != nullptr ? scene->GetEntityByName(s_trip.toName) : nullptr;
	auto* from = fromEntity != nullptr ? fromEntity->GetComponent<LiftComponent>() : nullptr;
	auto* to = toEntity != nullptr ? toEntity->GetComponent<LiftComponent>() : nullptr;
	if (from == nullptr || to == nullptr)
	{
		EndTrip();
		return;
	}

	s_trip.t += dt;
	if (!s_trip.moved && s_trip.t >= kFadeOutEnd)
	{
		s_trip.moved = true;
		Camera* camera = nullptr;
		if (auto* player = FindPlayer(scene, &camera))
		{
			const math::Vector3 dest = to->GetArrivalWorld();
			// The play-mode player is a character controller (transform = foot):
			// move the capsule, then the transform.
			if (auto* rb = player->GetComponent<RigidBody>(); rb != nullptr && rb->GetIRigidBody() != nullptr)
				rb->GetIRigidBody()->UpdatePosePosition(dest);
			if (auto* tf = player->GetComponent<Transform>())
			{
				tf->SetPosition(dest);
				tf->SnapInterpolation();
			}
			const math::Vector3 fwd = to->GetOutwardWorld();
			camera->SetYaw(std::atan2(-fwd.x, -fwd.z) * 57.2957795f);
		}
		from->SnapDoors(0.0f);
		to->SnapDoors(1.0f);
		to->_closeTimer = (kFadeInStart - kFadeOutEnd) + kArrivalDoorHold;
		to->PlaySound(to->_chimeSoundPath, true);
	}
	if (s_trip.t >= kTripEnd)
		EndTrip();
}

void LiftComponent::Update(float frameTime)
{
	InteractionComponent::Update(frameTime);
	using namespace HexEngine;
	const bool running = g_pEnv != nullptr && g_pEnv->IsGameRunning();
	if (!running)
	{
		if (s_trip.active)
			EndTrip();
		EnsureKeyListener(false);
		_selectedFloor = -1;
		_selectTimer = _closeTimer = 0.0f;
		if (_doorOpen != 0.0f || _doorTarget != 0.0f)
			SnapDoors(0.0f);
		return;
	}
	EnsureKeyListener(true);
	const float dt = RealFrameTime();

	// One lift advances the shared trip per frame.
	if (s_trip.active && s_trip.lastTickFrame != FrameCount())
	{
		s_trip.lastTickFrame = FrameCount();
		UpdateTrip(dt);
	}

	// E selection: leave once the player stops pressing (unless they walked off).
	if (_selectTimer > 0.0f)
	{
		_selectTimer -= dt;
		auto* player = FindPlayer(GetEntity()->GetScene(), nullptr);
		if (player == nullptr || math::Vector3::Distance(player->GetWorldTM().Translation(), GetArrivalWorld()) > kSelectCancelDistance)
		{
			_selectTimer = 0.0f;
			_selectedFloor = -1;
		}
		else if (_selectTimer <= 0.0f && _selectedFloor >= 0)
			RequestFloor(_selectedFloor);
	}

	if (_closeTimer > 0.0f)
	{
		_closeTimer -= dt;
		if (_closeTimer <= 0.0f)
			SetDoorTarget(0.0f, true);
	}

	if (_doorOpen != _doorTarget)
	{
		const float step = dt / std::max(0.05f, _doorSeconds);
		_doorOpen = _doorTarget > _doorOpen ? std::min(_doorTarget, _doorOpen + step) : std::max(_doorTarget, _doorOpen - step);
		ApplyLeaves();
	}
}

void LiftComponent::OnGUI()
{
	using namespace HexEngine;
	if (s_trip.active || GetFocused() != this)
		return;
	auto* renderer = g_pEnv != nullptr ? g_pEnv->GetUIManager().GetRenderer() : nullptr;
	auto* font = renderer != nullptr ? renderer->_style.font.get() : nullptr;
	if (font == nullptr)
		return;
	const auto vp = g_pEnv->_graphicsDevice->GetBackBufferViewport();
	const int32_t cx = (int32_t)(vp.width * 0.5f);
	const int32_t cy = (int32_t)(vp.height * 0.60f);
	const auto outline = TextEffectSettings::Outline(math::Color(0.0f, 0.0f, 0.0f, 1.0f), 2.0f);

	const std::string& name = GetInteractableName();
	renderer->PrintText(font, (uint8_t)Style::FontSize::VeryLarge, cx, cy, GetHighlightColour(),
		FontAlign::CentreLR | FontAlign::CentreUD, Wide(name.empty() ? std::string("Lift") : name), outline);

	const auto landings = GetLandings();
	if (landings.size() < 2)
		return;

	// The floor buttons: this floor dim, the E selection highlighted.
	const int32_t spacing = 46;
	const int32_t count = (int32_t)landings.size();
	int32_t x = cx - (count - 1) * spacing / 2;
	for (auto* landing : landings)
	{
		const bool here = landing == this;
		const bool selected = landing->_floorNumber == _selectedFloor;
		math::Color colour = here ? math::Color(0.45f, 0.45f, 0.45f, 1.0f) : math::Color(0.9f, 0.9f, 0.9f, 1.0f);
		if (selected)
			colour = GetHighlightColour();
		std::string label = landing->GetFloorLabel();
		if (selected)
			label = "[" + label + "]";
		renderer->PrintText(font, (uint8_t)Style::FontSize::VeryLarge, x, cy + 34, colour,
			FontAlign::CentreLR | FontAlign::CentreUD, Wide(label), outline);
		x += spacing;
	}

	const std::string lastKey = landings.back()->_floorNumber <= 9 ? std::to_string(landings.back()->_floorNumber) : std::string("9");
	const std::string hint = _selectedFloor >= 0
		? "Going to " + (FindLanding(_selectedFloor) ? FindLanding(_selectedFloor)->GetFloorTitle() : std::string("?")) + "..."
		: "Press 0-" + lastKey + " for a floor (0 = ground), or E to choose";
	renderer->PrintText(font, (uint8_t)Style::FontSize::Large, cx, cy + 68, math::Color(0.85f, 0.85f, 0.85f, 1.0f),
		FontAlign::CentreLR | FontAlign::CentreUD, Wide(hint), outline);
}

void LiftComponent::OnRenderEditorGizmo(bool isSelected, bool& isHovering)
{
	(void)isHovering;
	if (!isSelected || HexEngine::g_pEnv == nullptr || HexEngine::g_pEnv->_debugRenderer == nullptr)
		return;
	auto* dr = HexEngine::g_pEnv->_debugRenderer;
	const math::Color colour(0.3f, 0.9f, 1.0f, 0.9f);
	const math::Vector3 c = GetArrivalWorld();
	for (int32_t i = 0; i < 16; ++i)
	{
		const float a0 = i / 16.0f * 6.2831853f, a1 = (i + 1) / 16.0f * 6.2831853f;
		dr->DrawLine(c + math::Vector3(std::cos(a0) * 0.3f, 0.02f, std::sin(a0) * 0.3f),
			c + math::Vector3(std::cos(a1) * 0.3f, 0.02f, std::sin(a1) * 0.3f), colour);
	}
	dr->DrawLine(c, c + GetOutwardWorld() * 0.8f, colour);
	// The other landings of this lift.
	for (auto* landing : GetLandings())
	{
		if (landing != this)
			dr->DrawLine(GetEntity()->GetWorldTM().Translation(), landing->GetEntity()->GetWorldTM().Translation(), math::Color(0.3f, 0.9f, 1.0f, 0.4f));
	}
}

void LiftComponent::Serialize(json& data, HexEngine::JsonFile* file)
{
	InteractionComponent::Serialize(data, file);
	file->Serialize(data, "_liftGroup", _liftGroup);
	file->Serialize(data, "_floorNumber", _floorNumber);
	file->Serialize(data, "_floorName", _floorName);
	file->Serialize(data, "_arrivalOffset", _arrivalOffset);
	file->Serialize(data, "_doorSlide", _doorSlide);
	file->Serialize(data, "_doorSeconds", _doorSeconds);
	file->Serialize(data, "_doorOpenSoundPath", _doorOpenSoundPath);
	file->Serialize(data, "_doorCloseSoundPath", _doorCloseSoundPath);
	file->Serialize(data, "_chimeSoundPath", _chimeSoundPath);
	file->Serialize(data, "_soundVolume", _soundVolume);
}

void LiftComponent::Deserialize(json& data, HexEngine::JsonFile* file, uint32_t mask)
{
	InteractionComponent::Deserialize(data, file, mask);
	file->Deserialize(data, "_liftGroup", _liftGroup);
	file->Deserialize(data, "_floorNumber", _floorNumber);
	file->Deserialize(data, "_floorName", _floorName);
	file->Deserialize(data, "_arrivalOffset", _arrivalOffset);
	file->Deserialize(data, "_doorSlide", _doorSlide);
	file->Deserialize(data, "_doorSeconds", _doorSeconds);
	file->Deserialize(data, "_doorOpenSoundPath", _doorOpenSoundPath);
	file->Deserialize(data, "_doorCloseSoundPath", _doorCloseSoundPath);
	file->Deserialize(data, "_chimeSoundPath", _chimeSoundPath);
	file->Deserialize(data, "_soundVolume", _soundVolume);
	_leavesCollected = false;
}

bool LiftComponent::CreateWidget(HexEngine::ComponentWidget* widget)
{
	using namespace HexEngine;
	InteractionComponent::CreateWidget(widget);
	const int32_t w = widget->GetSize().x - 20;
	auto* group = new LineEdit(widget, widget->GetNextPos(), Point(w, 18), L"Lift Group");
	group->SetValue(Wide(_liftGroup));
	group->SetDoesCallbackWaitForReturn(false);
	group->SetOnInputFn([this](LineEdit*, const std::wstring& value) { _liftGroup = ws2s(value); });
	new DragInt(widget, widget->GetNextPos(), Point(w, 18), L"Floor (0 = ground)", &_floorNumber, 0, 99, 1);
	auto* floorName = new LineEdit(widget, widget->GetNextPos(), Point(w, 18), L"Floor Name (empty = auto)");
	floorName->SetValue(Wide(_floorName));
	floorName->SetDoesCallbackWaitForReturn(false);
	floorName->SetOnInputFn([this](LineEdit*, const std::wstring& value) { _floorName = ws2s(value); });
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Arrival X (local)", &_arrivalOffset.x, -10.0f, 10.0f, 0.01f, 2);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Arrival Y (local)", &_arrivalOffset.y, -2.0f, 4.0f, 0.01f, 2);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Arrival Z (local)", &_arrivalOffset.z, -10.0f, 10.0f, 0.01f, 2);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Door Slide (m)", &_doorSlide, 0.0f, 2.0f, 0.01f, 2);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Door Time (s)", &_doorSeconds, 0.1f, 5.0f, 0.05f, 2);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Sound Volume", &_soundVolume, 0.0f, 1.0f, 0.01f, 2);
	return true;
}
