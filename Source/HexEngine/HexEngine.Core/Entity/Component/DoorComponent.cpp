

#include "DoorComponent.hpp"

#include "../Entity.hpp"
#include "Transform.hpp"
#include "StaticMeshComponent.hpp"
#include "RigidBody.hpp"
#include "../../Scene/Mesh.hpp"
#include "../../Environment/IEnvironment.hpp"
#include "../../Graphics/DebugRenderer.hpp"
#include "../../Audio/AudioManager.hpp"
#include "../../Audio/SoundEffect.hpp"
#include "../../Math/easing.h"
#include "../../Math/FloatMath.hpp"
#include "../../GUI/Elements/ComponentWidget.hpp"
#include "../../GUI/Elements/DragFloat.hpp"
#include "../../GUI/Elements/Checkbox.hpp"
#include "../../GUI/Elements/DropDown.hpp"
#include "../../GUI/Elements/AssetSearch.hpp"
#include "../../GUI/UIManager.hpp"
#include "../../GUI/GuiRenderer.hpp"
#include "../../Graphics/IGraphicsDevice.hpp"
#include "../../Graphics/IFontResource.hpp"
#include "../../Physics/PhysUtils.hpp"
#include "../../Physics/IPhysicsSystem.hpp"
#include "../../Scene/Scene.hpp"
#include "../../Environment/LogFile.hpp"
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace HexEngine
{
	DoorComponent::DoorComponent(Entity* entity) :
		InteractionComponent(entity)
	{}

	DoorComponent::DoorComponent(Entity* entity, DoorComponent* clone) :
		InteractionComponent(entity, clone) // copies the interaction fields (name, range, glow, key, ...)
	{
		if (clone == nullptr)
			return;
		_openAngle      = clone->_openAngle;
		_swingSpeed     = clone->_swingSpeed;
		_startOpen      = clone->_startOpen;
		_soundVolume    = clone->_soundVolume;
		_hingeOffset    = clone->_hingeOffset;
		_openSoundPath  = clone->_openSoundPath;
		_closeSoundPath = clone->_closeSoundPath;
		_autoHinge      = clone->_autoHinge;
		// Runtime state (angle / captured rotation / sounds) is intentionally not
		// copied - it re-initialises when play starts.
	}

	void DoorComponent::Update(float frameTime)
	{
		// Base tick resolves look-at focus (drives the glow + on-screen label).
		InteractionComponent::Update(frameTime);

		// Only swing while the game is running. In the editor we stay inert so the
		// authored door rotation isn't fought, and we re-capture the closed
		// orientation each time play begins.
		if (g_pEnv == nullptr || !g_pEnv->IsGameRunning())
		{
			// Reset runtime swing state so the next run re-captures from the authored
			// pose. The transform itself is restored scene-wide by GameIntegrator's
			// play/stop snapshot, so we don't touch it here.
			SetSwingGiExclusion(false);
			_isOpen = false;
			_t = 0.0f;
			_closedCaptured = false;
			_colliderFitted = false;
			_hingeChecked = false;
			_hingeCheckTime = 0.0f;
			_partnerName.clear();
			// The lock belongs to the play session (its owner's callback may not
			// outlive it).
			ClearLock();
			return;
		}

		auto* tf = GetEntity()->GetComponent<Transform>();
		if (tf == nullptr)
			return;

		if (!_colliderFitted)
			_colliderFitted = FitColliderToLeaf();

		if (!_closedCaptured)
		{
			_closedPosition = tf->GetPosition();
			_closedRotation = tf->GetRotation();
			_effHinge = _hingeOffset;
			_effAngle = _openAngle;
			// Fully-open orientation, used as the slerp endpoint.
			const float openRad = _effAngle * 0.01745329252f;
			_openRotation = math::Quaternion::CreateFromAxisAngle(math::Vector3::Up, openRad) * _closedRotation;
			_openRotation.Normalize();
			_closedCaptured = true;
			_isOpen = _startOpen;
			_t = _startOpen ? 1.0f : 0.0f;
			ApplyAngle();
			return;
		}

		// Hinge check once the mesh is in (only while shut - it moves the pivot).
		if (!_hingeChecked && !_isOpen && _t <= 1e-4f)
		{
			_hingeCheckTime += frameTime;
			if (!_autoHinge || CheckHinge() || _hingeCheckTime > 10.0f)
				_hingeChecked = true;
		}

		const float target = _isOpen ? 1.0f : 0.0f;
		if (std::fabs(_t - target) > 1e-4f)
		{
			// Pull the door out of GI while it's moving (per-frame re-voxelisation
			// is what makes the swing chug); restored when it settles below.
			SetSwingGiExclusion(true);

			// Time-normalised progress so we can ease it. Duration derives from the
			// authored swing speed (deg/s) over the full open angle.
			const float duration = std::max(0.05f, std::fabs(_effAngle) / std::max(1.0f, _swingSpeed));
			const float dir = _isOpen ? 1.0f : -1.0f;
			_t = std::clamp(_t + dir * (frameTime / duration), 0.0f, 1.0f);
			ApplyAngle();

			if (std::fabs(_t - target) <= 1e-4f)
				SetSwingGiExclusion(false); // settled - hand the door back to GI at its final pose
		}
	}

	bool DoorComponent::FitColliderToLeaf()
	{
		// Doors are usually a frame mesh with the glass split into child meshes that
		// have no collider, and the door's own collider is a triangle mesh of the
		// FRAME only. The interaction focus ray is a physics query, so looking at
		// the glass went straight through and the door couldn't be opened (178 of
		// 202 Whereabouts doors). For the play session, replace that collider with
		// a box around the leaf AND its collider-less child meshes. Stop restores the
		// authored collider through the play/stop scene snapshot.
		auto* rb = GetEntity()->GetComponent<RigidBody>();
		if (rb == nullptr || rb->GetColliderShape() != IRigidBody::ColliderShape::TriangleMesh)
			return true;    // no collider / already a primitive: nothing to do
		if (rb->HasAsyncColliderInFlight())
			return false;   // let the async cook land first, retry next tick

		math::Vector3 lo(FLT_MAX, FLT_MAX, FLT_MAX);
		math::Vector3 hi(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		bool any = false;
		auto addBounds = [&](const dx::BoundingBox& b, const math::Matrix* toDoorLocal)
		{
			dx::XMFLOAT3 corners[dx::BoundingBox::CORNER_COUNT];
			b.GetCorners(corners);
			for (const auto& c : corners)
			{
				math::Vector3 p(c.x, c.y, c.z);
				if (toDoorLocal != nullptr)
					p = math::Vector3::Transform(p, *toDoorLocal);
				lo = math::Vector3::Min(lo, p);
				hi = math::Vector3::Max(hi, p);
			}
			any = true;
		};

		if (auto* smc = GetEntity()->GetComponent<StaticMeshComponent>())
			if (auto mesh = smc->GetMesh())
				addBounds(mesh->GetAABB(), nullptr);

		bool hasPane = false;
		for (Entity* child : GetEntity()->GetChildren())
		{
			if (child == nullptr || child->GetComponent<RigidBody>() != nullptr)
				continue;   // children with their own collider are hittable already
			auto* csmc = child->GetComponent<StaticMeshComponent>();
			auto cmesh = csmc != nullptr ? csmc->GetMesh() : nullptr;
			if (cmesh == nullptr)
				continue;
			const math::Matrix childLocal = child->GetLocalTM();
			addBounds(cmesh->GetAABB(), &childLocal);
			hasPane = true;
		}

		// Only doors with collider-less panes need this; plain solid doors keep
		// their exact triangle-mesh collider.
		if (!any || !hasPane)
			return true;

		dx::BoundingBox box;
		box.Center = (lo + hi) * 0.5f;
		const math::Vector3 ext = (hi - lo) * 0.5f;
		box.Extents = math::Vector3(std::max(ext.x, 0.02f), std::max(ext.y, 0.02f), std::max(ext.z, 0.02f));

		rb->RemoveCollider();
		rb->AddBoxCollider(box);
		return true;
	}

	void DoorComponent::ApplyAngle()
	{
		auto* tf = GetEntity()->GetComponent<Transform>();
		if (tf == nullptr)
			return;

		// Ease the linear progress with the engine's easing functions (Math/easing.h)
		// so the swing accelerates/decelerates per the chosen curve. _easing == -1
		// (or an unknown value) falls back to linear.
		float eased = _t;
		if (auto fn = getEasingFunction(static_cast<easing_functions>(_easing)); fn != nullptr)
			eased = static_cast<float>(fn(static_cast<double>(_t)));

		// Rotation: slerp between the captured closed and fully-open orientations.
		math::Quaternion newRot = math::Quaternion::Slerp(_closedRotation, _openRotation, eased);
		newRot.Normalize();

		// Position: orbit the origin around the hinge by the eased angle (a true
		// arc - lerping closed->open positions would cut the chord and not pivot).
		const float easedRad = _effAngle * eased * 0.01745329252f;
		const math::Quaternion swing = math::Quaternion::CreateFromAxisAngle(math::Vector3::Up, easedRad);
		const math::Vector3 scaledOffset = _effHinge * tf->GetScale();
		const math::Vector3 hinge = _closedPosition + math::Vector3::Transform(scaledOffset, _closedRotation);
		const math::Vector3 newPos = hinge + math::Vector3::Transform(_closedPosition - hinge, swing);

		tf->SetRotation(newRot);
		tf->SetPosition(newPos);
	}

	void DoorComponent::SetSwingGiExclusion(bool excluded)
	{
		auto* smc = GetEntity()->GetComponent<StaticMeshComponent>();
		if (smc == nullptr)
			return;

		if (excluded)
		{
			if (!_giExcludedForSwing)
			{
				_meshOriginalExclude = smc->GetExcludeFromGI();
				if (!_meshOriginalExclude)
					smc->SetExcludeFromGI(true);
				_giExcludedForSwing = true;
			}
		}
		else if (_giExcludedForSwing)
		{
			smc->SetExcludeFromGI(_meshOriginalExclude); // restore authored GI state at the settled pose
			_giExcludedForSwing = false;
		}
	}

	void DoorComponent::Callback()
	{
		// Locked and shut: hand the interaction to the lock's owner (knock, bell)
		// instead of opening. Copy the handler first - it may clear the lock. A
		// double door is locked if either leaf is.
		DoorComponent* partner = GetPartner();
		DoorComponent* lockOwner = IsLockEngaged() ? this : (partner != nullptr && partner->IsLockEngaged() && !_isOpen ? partner : nullptr);
		if (lockOwner != nullptr)
		{
			if (lockOwner->_onLockedInteract)
			{
				LockedInteractFn handler = lockOwner->_onLockedInteract;
				handler(lockOwner);
			}
			return;
		}

		// Fire any extra callback a designer wired via SetCallback, then toggle.
		InteractionComponent::Callback();
		Toggle();
	}

	void DoorComponent::SetLock(const std::string& lockedPrompt, LockedInteractFn onLockedInteract)
	{
		_locked = true;
		_lockedPrompt = lockedPrompt;
		_onLockedInteract = std::move(onLockedInteract);
	}

	void DoorComponent::ClearLock()
	{
		_locked = false;
		_lockedPrompt.clear();
		_onLockedInteract = nullptr;
	}

	void DoorComponent::OnGUI()
	{
		// The partner's lock shows on this leaf too.
		const DoorComponent* partner = GetPartner();
		if (!IsLockEngaged() && partner != nullptr && partner->IsLockEngaged() && !_isOpen && GetFocused() == this)
		{
			auto* r = g_pEnv != nullptr ? g_pEnv->GetUIManager().GetRenderer() : nullptr;
			auto* f = r != nullptr ? r->_style.font.get() : nullptr;
			if (f != nullptr && g_pEnv->_graphicsDevice != nullptr)
			{
				const auto vp = g_pEnv->_graphicsDevice->GetBackBufferViewport();
				const int32_t x = (int32_t)(vp.width * 0.5f), y = (int32_t)(vp.height * 0.60f);
				const std::string& nm = GetInteractableName();
				if (!nm.empty())
					r->PrintText(f, (uint8_t)Style::FontSize::Large, x, y, GetHighlightColour(),
						FontAlign::CentreLR | FontAlign::CentreUD, std::wstring(nm.begin(), nm.end()));
				const std::string& lp = partner->_lockedPrompt;
				if (!lp.empty())
					r->PrintText(f, (uint8_t)Style::FontSize::Regular, x, y + 24, math::Color(0.85f, 0.85f, 0.85f, 1.0f),
						FontAlign::CentreLR | FontAlign::CentreUD, std::wstring(lp.begin(), lp.end()));
			}
			return;
		}
		if (!IsLockEngaged())
		{
			InteractionComponent::OnGUI();
			return;
		}
		if (GetFocused() != this)
			return;

		// Same layout as InteractionComponent::OnGUI, with the locked prompt.
		auto* renderer = g_pEnv != nullptr ? g_pEnv->GetUIManager().GetRenderer() : nullptr;
		if (renderer == nullptr || g_pEnv->_graphicsDevice == nullptr)
			return;
		auto* font = renderer->_style.font.get();
		if (font == nullptr)
			return;

		const auto bbvp = g_pEnv->_graphicsDevice->GetBackBufferViewport();
		const int32_t cx = (int32_t)(bbvp.width * 0.5f);
		const int32_t cy = (int32_t)(bbvp.height * 0.60f);

		const std::string& name = GetInteractableName();
		if (!name.empty())
			renderer->PrintText(font, (uint8_t)Style::FontSize::Large, cx, cy, GetHighlightColour(),
				FontAlign::CentreLR | FontAlign::CentreUD, std::wstring(name.begin(), name.end()));
		if (!_lockedPrompt.empty())
			renderer->PrintText(font, (uint8_t)Style::FontSize::Regular, cx, cy + 24,
				math::Color(0.85f, 0.85f, 0.85f, 1.0f),
				FontAlign::CentreLR | FontAlign::CentreUD, std::wstring(_lockedPrompt.begin(), _lockedPrompt.end()));
	}

	void DoorComponent::Open()
	{
		if (_isOpen)
			return;
		_isOpen = true;
		if (!_quiet)
		{
			if (!_openSoundPath.empty())
				PlayDoorSound(_openSoundPath, _openSound, _soundVolume);
			else
				PlayDoorSound(_fallbackOpenPath, _fallbackOpenSound, _fallbackVolume);
		}
		// Double door: the other leaf goes with it (silently - one sound).
		if (DoorComponent* p = GetPartner(); p != nullptr && !p->_isOpen && !p->IsLockEngaged())
		{
			p->_quiet = true;
			p->Open();
			p->_quiet = false;
		}
	}

	void DoorComponent::Close()
	{
		if (!_isOpen)
			return;
		_isOpen = false;
		if (!_quiet)
		{
			if (!_closeSoundPath.empty())
				PlayDoorSound(_closeSoundPath, _closeSound, _soundVolume);
			else
				PlayDoorSound(_fallbackClosePath, _fallbackCloseSound, _fallbackVolume);
		}
		if (DoorComponent* p = GetPartner(); p != nullptr && p->_isOpen)
		{
			p->_quiet = true;
			p->Close();
			p->_quiet = false;
		}
	}

	void DoorComponent::Toggle()
	{
		if (_isOpen)
			Close();
		else
			Open();
	}

	void DoorComponent::PlayDoorSound(const std::string& path, std::shared_ptr<SoundEffect>& master, float volume)
	{
		if (path.empty() || g_pEnv == nullptr || g_pEnv->_audioManager == nullptr)
			return;

		// Drop finished clones (AudioManager holds only weak refs, so we keep them
		// alive here until they finish).
		_activeSounds.erase(
			std::remove_if(_activeSounds.begin(), _activeSounds.end(),
				[](const std::shared_ptr<SoundEffect>& s) { return s == nullptr || !s->IsPlaying(); }),
			_activeSounds.end());

		// A comma-separated list is a set of takes: pick one per swing (with a
		// touch of pitch spread) so a door used all day doesn't sound canned.
		// SoundEffect::Create goes through the resource cache, so per-take
		// lookups are cheap; `master` only caches the single-path case.
		std::shared_ptr<SoundEffect> source;
		if (path.find(',') != std::string::npos)
		{
			std::vector<std::string> takes;
			size_t start = 0;
			while (start <= path.size())
			{
				size_t end = path.find(',', start);
				if (end == std::string::npos)
					end = path.size();
				std::string t = path.substr(start, end - start);
				t.erase(0, t.find_first_not_of(" \t"));
				t.erase(t.find_last_not_of(" \t") + 1);
				if (!t.empty())
					takes.push_back(std::move(t));
				start = end + 1;
			}
			if (takes.empty())
				return;
			source = SoundEffect::Create(takes[(size_t)GetRandomInt(0, (int32_t)takes.size() - 1)]);
		}
		else
		{
			if (master == nullptr)
				master = SoundEffect::Create(path);
			source = master;
		}
		if (source == nullptr)
			return;

		auto clone = source->CreatePlaybackClone();
		if (clone == nullptr)
			return;
		clone->SetVolume(volume);
		clone->SetPitch(GetRandomFloat(-0.05f, 0.05f));
		clone->SetRadius(16.0f);

		// Positional (3D) playback at the door so it attenuates with distance.
		// World position: doors are parented into their building, so the
		// Transform's own position is building-local.
		g_pEnv->_audioManager->Play(clone, GetEntity()->GetWorldTM().Translation());

		_activeSounds.push_back(std::move(clone));
	}

	namespace
	{
		float AxisOf(const math::Vector3& v, int32_t a) { return a == 0 ? v.x : v.z; }
		void SetAxis(math::Vector3& v, int32_t a, float value) { if (a == 0) v.x = value; else v.z = value; }

		// A door leaf in its entity's local (unscaled) space, from the mesh bounds.
		struct LeafBox
		{
			dx::BoundingBox box;
			int32_t wAxis = 0;              // local width axis: 0 = x, 2 = z
			float   wLo = 0.0f, wHi = 0.0f; // width extent (local)
			math::Vector3 centreW;          // world centre
			math::Vector3 normalW;          // world thickness axis (unit)
			math::Vector3 loW, hiW;         // world points on the two vertical edges (mid height)
			float   widthW = 0.0f;          // metres
		};

		// 0 = not ready (mesh loading), 1 = ok, -1 = not a door leaf.
		int32_t GetLeafBox(Entity* e, LeafBox& out, std::shared_ptr<Mesh>* meshOut = nullptr)
		{
			auto* smc = e != nullptr ? e->GetComponent<StaticMeshComponent>() : nullptr;
			if (smc == nullptr)
				return -1;
			auto mesh = smc->GetMesh();
			if (mesh == nullptr || mesh->GetVertices().empty())
				return 0;
			const dx::BoundingBox b = mesh->GetAABB();
			const math::Matrix tm = e->GetWorldTM();
			const float sx = math::Vector3(tm._11, tm._12, tm._13).Length();
			const float sy = math::Vector3(tm._21, tm._22, tm._23).Length();
			const float sz = math::Vector3(tm._31, tm._32, tm._33).Length();
			const float ex = b.Extents.x * sx, ey = b.Extents.y * sy, ez = b.Extents.z * sz;
			out.box = b;
			out.wAxis = ex >= ez ? 0 : 2;
			const float width = 2.0f * (out.wAxis == 0 ? ex : ez);
			const float thick = 2.0f * (out.wAxis == 0 ? ez : ex);
			// A leaf: 0.4 - 2.6 m wide, at most 0.4 m thick, at least 1.5 m tall.
			if (width < 0.4f || width > 2.6f || thick > 0.4f || 2.0f * ey < 1.5f)
				return -1;
			out.widthW = width;
			const math::Vector3 c = b.Center;
			out.wLo = AxisOf(c, out.wAxis) - AxisOf(b.Extents, out.wAxis);
			out.wHi = AxisOf(c, out.wAxis) + AxisOf(b.Extents, out.wAxis);
			math::Vector3 lo = c, hi = c;
			SetAxis(lo, out.wAxis, out.wLo);
			SetAxis(hi, out.wAxis, out.wHi);
			out.centreW = math::Vector3::Transform(c, tm);
			out.loW = math::Vector3::Transform(lo, tm);
			out.hiW = math::Vector3::Transform(hi, tm);
			math::Vector3 n = out.wAxis == 0 ? math::Vector3(tm._31, tm._32, tm._33) : math::Vector3(tm._11, tm._12, tm._13);
			n.y = 0.0f;
			if (n.LengthSquared() < 1e-8f)
				return -1;
			n.Normalize();
			out.normalW = n;
			if (meshOut != nullptr)
				*meshOut = mesh;
			return 1;
		}

		float DistXZ(const math::Vector3& a, const math::Vector3& b)
		{
			const float dx = a.x - b.x, dz = a.z - b.z;
			return std::sqrt(dx * dx + dz * dz);
		}

		// Handle side: vertices standing proud of the slab (beyond the thickness
		// the leaf has at its very edges) at handle height. Returns the local width
		// coordinate of their centroid, or NaN when there's no clear handle.
		float FindHandle(const Mesh& mesh, const LeafBox& leaf, float metresToLocal)
		{
			const int32_t w = leaf.wAxis, t = 2 - leaf.wAxis;
			const float tC = AxisOf(leaf.box.Center, t);
			const float W = leaf.wHi - leaf.wLo;
			const float edgeBand = 0.04f * metresToLocal;
			float slab = 0.0f;
			int32_t edgeVerts = 0;
			for (const auto& v : mesh.GetVertices())
			{
				const math::Vector3 p(v._position.x, v._position.y, v._position.z);
				const float pw = AxisOf(p, w);
				if (pw - leaf.wLo < edgeBand || leaf.wHi - pw < edgeBand)
				{
					slab = std::max(slab, std::fabs(AxisOf(p, t) - tC));
					++edgeVerts;
				}
			}
			if (edgeVerts < 4)
				return NAN;
			const float yLo = leaf.box.Center.y - leaf.box.Extents.y * 0.5f;   // ~25% .. 70% of the height
			const float yHi = leaf.box.Center.y + leaf.box.Extents.y * 0.4f;
			const float proud = slab + 0.012f * metresToLocal;
			double sum = 0.0;
			int32_t n = 0;
			for (const auto& v : mesh.GetVertices())
			{
				const math::Vector3 p(v._position.x, v._position.y, v._position.z);
				if (p.y < yLo || p.y > yHi || std::fabs(AxisOf(p, t) - tC) <= proud)
					continue;
				sum += AxisOf(p, w);
				++n;
			}
			if (n < 6)
				return NAN;
			const float mean = (float)(sum / n);
			const float wC = 0.5f * (leaf.wLo + leaf.wHi);
			return std::fabs(mean - wC) > 0.2f * W ? mean : NAN;
		}

		// +1: the side along `normal` is indoors (roofed) and the other isn't; -1
		// the reverse; 0 = can't tell (both or neither roofed).
		int32_t IndoorSide(const math::Vector3& centre, const math::Vector3& normal, const std::vector<Entity*>& ignore)
		{
			const LayerMask solid = LAYERMASK(Layer::StaticGeometry) | LAYERMASK(Layer::DynamicGeometry);
			auto roofed = [&](const math::Vector3& p)
			{
				RayHit hit;
				return PhysUtils::RayCast(math::Ray(p, math::Vector3::Up), 10.0f, solid, &hit, ignore);
			};
			const math::Vector3 base(centre.x, centre.y + 0.6f, centre.z);
			const bool a = roofed(base + normal * 1.3f);
			const bool b = roofed(base - normal * 1.3f);
			return a == b ? 0 : (a ? 1 : -1);
		}
	}

	DoorComponent* DoorComponent::GetPartner() const
	{
		if (_partnerName.empty() || GetEntity() == nullptr || GetEntity()->GetScene() == nullptr)
			return nullptr;
		Entity* e = GetEntity()->GetScene()->GetEntityByName(_partnerName);
		return e != nullptr && !e->IsPendingDeletion() ? e->GetComponent<DoorComponent>() : nullptr;
	}

	bool DoorComponent::PlanHinge(HingePlan& out)
	{
		out = HingePlan{};
		out.hinge = _hingeOffset;
		out.angle = _openAngle;
		LeafBox leaf;
		std::shared_ptr<Mesh> mesh;
		const int32_t ok = GetLeafBox(GetEntity(), leaf, &mesh);
		if (ok == 0)
			return false;
		if (ok < 0)
			return true;   // not a leaf: as authored
		out.applicable = true;
		out.centre = leaf.centreW;

		// Double door: another closed leaf, parallel and in the same plane, its
		// edge against one of ours.
		Scene* scene = GetEntity()->GetScene();
		std::vector<DoorComponent*> doors;
		if (scene != nullptr)
			scene->GetComponents<DoorComponent>(doors);
		DoorComponent* partner = nullptr;
		LeafBox partnerLeaf;
		float bestGap = 0.25f;
		for (DoorComponent* d : doors)
		{
			if (d == this || d == nullptr || d->GetEntity() == nullptr || d->_startOpen || d->_isOpen || d->_t > 1e-4f || !d->_autoHinge)
				continue;
			// Cheap reject before the bounds: the other leaf's world centre.
			auto* osmc = d->GetEntity()->GetComponent<StaticMeshComponent>();
			auto omesh = osmc != nullptr ? osmc->GetMesh() : nullptr;
			if (omesh == nullptr)
				continue;
			const math::Vector3 oc = math::Vector3::Transform(math::Vector3(omesh->GetAABB().Center), d->GetEntity()->GetWorldTM());
			if (DistXZ(oc, leaf.centreW) > leaf.widthW + 2.7f || std::fabs(oc.y - leaf.centreW.y) > 0.3f)
				continue;
			LeafBox ol;
			if (GetLeafBox(d->GetEntity(), ol) != 1)
				continue;
			if (std::fabs(ol.normalW.Dot(leaf.normalW)) < 0.95f)
				continue;
			if (std::fabs((ol.centreW - leaf.centreW).Dot(leaf.normalW)) > 0.2f)
				continue;   // not in the same plane
			const float gap = std::min({ DistXZ(leaf.loW, ol.loW), DistXZ(leaf.loW, ol.hiW), DistXZ(leaf.hiW, ol.loW), DistXZ(leaf.hiW, ol.hiW) });
			const float span = DistXZ(leaf.centreW, ol.centreW);
			if (gap < bestGap && std::fabs(span - 0.5f * (leaf.widthW + ol.widthW)) < 0.3f)
			{
				bestGap = gap;
				partner = d;
				partnerLeaf = ol;
			}
		}
		out.partner = partner;

		// Which edge carries the hinge.
		const float wC = 0.5f * (leaf.wLo + leaf.wHi);
		const float W = leaf.wHi - leaf.wLo;
		const float authoredW = AxisOf(_hingeOffset, leaf.wAxis);
		const bool authoredHi = authoredW > wC;
		bool hingeHi = authoredHi;
		if (partner != nullptr)
		{
			// Outer edge: away from the other leaf.
			hingeHi = DistXZ(leaf.hiW, partnerLeaf.centreW) > DistXZ(leaf.loW, partnerLeaf.centreW);
			out.why = "double door";
		}
		else
		{
			const math::Matrix tm = GetEntity()->GetWorldTM();
			const float scaleW = leaf.widthW / std::max(W, 1e-6f);   // metres per local unit
			const float handle = mesh != nullptr ? FindHandle(*mesh, leaf, 1.0f / std::max(scaleW, 1e-6f)) : NAN;
			if (!std::isnan(handle))
			{
				hingeHi = handle < wC;
				out.why = "handle";
			}
			else if (std::fabs(authoredW - wC) < 0.3f * W)
			{
				out.why = "mid-leaf";   // nearest edge (hingeHi already says which)
			}
			(void)tm;
		}
		SetAxis(out.hinge, leaf.wAxis, hingeHi ? leaf.wHi : leaf.wLo);
		const int32_t tAxis = 2 - leaf.wAxis;
		const float tC = AxisOf(leaf.box.Center, tAxis);
		if (std::fabs(AxisOf(_hingeOffset, tAxis) - tC) > AxisOf(leaf.box.Extents, tAxis) + 0.3f)
			SetAxis(out.hinge, tAxis, tC);   // authored off in space: the slab's middle
		// The hinge moved to the other edge: keep the side it opens to.
		if (hingeHi != authoredHi)
			out.angle = -out.angle;

		// The side the free edge swings toward (world).
		const math::Vector3 hingeW = hingeHi ? leaf.hiW : leaf.loW;
		const math::Vector3 freeW = hingeHi ? leaf.loW : leaf.hiW;
		math::Vector3 open = math::Vector3::Up.Cross(freeW - hingeW) * (out.angle >= 0.0f ? 1.0f : -1.0f);
		open.y = 0.0f;
		if (open.LengthSquared() > 1e-8f)
			open.Normalize();
		out.openDir = open;
		return true;
	}

	bool DoorComponent::CheckHinge()
	{
		HingePlan plan;
		if (!PlanHinge(plan))
			return false;
		if (!plan.applicable)
			return true;

		// Swing side: indoors when that's clear (judged from the middle of the
		// pair, so both leaves agree); otherwise a pair follows its leaf whose
		// name sorts first.
		const math::Vector3 normal = plan.openDir;
		math::Vector3 centre = plan.centre;
		HingePlan other;
		const bool havePartner = plan.partner != nullptr && plan.partner->PlanHinge(other) && other.applicable;
		if (havePartner)
			centre = 0.5f * (plan.centre + other.centre);
		std::vector<Entity*> ignore = { GetEntity() };
		if (havePartner)
			ignore.push_back(plan.partner->GetEntity());
		const char* swingWhy = "";
		if (normal.LengthSquared() > 0.5f)
		{
			const int32_t indoor = IndoorSide(centre, normal, ignore);
			if (indoor < 0)
			{
				plan.angle = -plan.angle;
				swingWhy = ", swings indoors";
			}
			else if (indoor == 0 && havePartner && plan.partner->GetEntity()->GetName() < GetEntity()->GetName())
			{
				// Match the partner. Its own indoor test said "can't tell" too.
				if (other.openDir.Dot(plan.openDir) < 0.0f)
				{
					plan.angle = -plan.angle;
					swingWhy = ", matches its pair";
				}
			}
		}

		const bool moved = (plan.hinge - _hingeOffset).LengthSquared() > 1e-6f;
		const bool flipped = (plan.angle >= 0.0f) != (_openAngle >= 0.0f);
		_partnerName = plan.partner != nullptr ? plan.partner->GetEntity()->GetName() : std::string();
		if (moved || flipped)
		{
			_effHinge = plan.hinge;
			_effAngle = plan.angle;
			const float openRad = _effAngle * 0.01745329252f;
			_openRotation = math::Quaternion::CreateFromAxisAngle(math::Vector3::Up, openRad) * _closedRotation;
			_openRotation.Normalize();
			LOG_DEBUG("Door '%s': hinge (%.2f %.2f %.2f) -> (%.2f %.2f %.2f), angle %.0f -> %.0f (%s%s)%s%s",
				GetEntity()->GetName().c_str(), _hingeOffset.x, _hingeOffset.y, _hingeOffset.z,
				_effHinge.x, _effHinge.y, _effHinge.z, _openAngle, _effAngle, plan.why, swingWhy,
				_partnerName.empty() ? "" : ", paired with ", _partnerName.c_str());
		}
		return true;
	}

	void DoorComponent::Serialize(json& data, JsonFile* file)
	{
		InteractionComponent::Serialize(data, file);
		SERIALIZE_VALUE(_openAngle);
		SERIALIZE_VALUE(_swingSpeed);
		SERIALIZE_VALUE(_easing);
		SERIALIZE_VALUE(_startOpen);
		SERIALIZE_VALUE(_soundVolume);
		SERIALIZE_VALUE(_hingeOffset);
		SERIALIZE_VALUE(_openSoundPath);
		SERIALIZE_VALUE(_closeSoundPath);
		SERIALIZE_VALUE(_autoHinge);
	}

	void DoorComponent::Deserialize(json& data, JsonFile* file, uint32_t mask)
	{
		InteractionComponent::Deserialize(data, file, mask);
		DESERIALIZE_VALUE(_openAngle);
		DESERIALIZE_VALUE(_swingSpeed);
		DESERIALIZE_VALUE(_easing);
		DESERIALIZE_VALUE(_startOpen);
		DESERIALIZE_VALUE(_soundVolume);
		DESERIALIZE_VALUE(_hingeOffset);
		DESERIALIZE_VALUE(_openSoundPath);
		DESERIALIZE_VALUE(_closeSoundPath);
		DESERIALIZE_VALUE(_autoHinge);
	}

	void DoorComponent::OnRenderEditorGizmo(bool isSelected, bool& isHovering)
	{
		(void)isHovering;
		if (g_pEnv == nullptr || !g_pEnv->IsEditorMode() || g_pEnv->_debugRenderer == nullptr)
			return;

		auto* ent = GetEntity();
		if (ent == nullptr)
			return;

		// Hinge point in world space (the local offset through the full world TM,
		// so it tracks the door's authored position / rotation / scale).
		const math::Matrix world = ent->GetWorldTM();
		const math::Vector3 hinge = math::Vector3::Transform(_hingeOffset, world);
		math::Vector3 up = world.Up();
		if (up.LengthSquared() > 0.0f)
			up.Normalize();
		else
			up = math::Vector3::Up;

		const math::Color colour = isSelected
			? math::Color(1.0f, 0.85f, 0.2f, 1.0f)
			: math::Color(0.9f, 0.7f, 0.1f, 0.5f);

		// Vertical hinge axis through the pivot + a small marker box at it.
		g_pEnv->_debugRenderer->DrawLine(hinge - up * 1.2f, hinge + up * 1.2f, colour);
		dx::BoundingBox marker;
		marker.Center = hinge;
		marker.Extents = math::Vector3(0.06f, 0.06f, 0.06f);
		g_pEnv->_debugRenderer->DrawAABB(marker, colour);
	}

	bool DoorComponent::CreateWidget(ComponentWidget* widget)
	{
		// Interaction fields (name, range, glow colour, outline, enabled) first.
		InteractionComponent::CreateWidget(widget);

		const int32_t fullWidth = widget->GetSize().x - 20;

		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Open Angle (deg)",
			&_openAngle, -180.0f, 180.0f, 1.0f, 1);
		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Swing Speed (deg/s)",
			&_swingSpeed, 1.0f, 1000.0f, 1.0f, 0);

		// Easing curve, from the engine's Math/easing.h set. -1 = linear.
		auto* easeDrop = new DropDown(widget, widget->GetNextPos(), Point(200, 18), L"Easing");
		easeDrop->GetContextMenu()->AddItem(new ContextItem(L"Linear",
			[this](const std::wstring&) { _easing = -1; }));
		static const wchar_t* kEaseNames[] = {
			L"In Sine", L"Out Sine", L"InOut Sine",
			L"In Quad", L"Out Quad", L"InOut Quad",
			L"In Cubic", L"Out Cubic", L"InOut Cubic",
			L"In Quart", L"Out Quart", L"InOut Quart",
			L"In Quint", L"Out Quint", L"InOut Quint",
			L"In Expo", L"Out Expo", L"InOut Expo",
			L"In Circ", L"Out Circ", L"InOut Circ",
			L"In Back", L"Out Back", L"InOut Back",
			L"In Elastic", L"Out Elastic", L"InOut Elastic",
			L"In Bounce", L"Out Bounce", L"InOut Bounce",
		};
		for (int32_t i = 0; i < (int32_t)(sizeof(kEaseNames) / sizeof(kEaseNames[0])); ++i)
			easeDrop->GetContextMenu()->AddItem(new ContextItem(kEaseNames[i],
				[this, i](const std::wstring&) { _easing = i; }));

		new Checkbox(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Start Open", &_startOpen);
		// Play start checks the hinge against the leaf (handle side, double-door
		// partner, indoors side) and fixes it at runtime; untick to keep it as authored.
		new Checkbox(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Auto Hinge (fix side, pair double doors)", &_autoHinge);
		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Sound Volume",
			&_soundVolume, 0.0f, 1.0f, 0.01f, 2);

		// Hinge pivot (local space, origin -> hinge edge). The yellow gizmo marker
		// shows where it currently sits; drag these until it's on the door's hinge.
		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Hinge Offset X",
			&_hingeOffset.x, -1000.0f, 1000.0f, 0.01f, 3);
		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Hinge Offset Y",
			&_hingeOffset.y, -1000.0f, 1000.0f, 0.01f, 3);
		new DragFloat(widget, widget->GetNextPos(), Point(fullWidth, 18), L"Hinge Offset Z",
			&_hingeOffset.z, -1000.0f, 1000.0f, 0.01f, 3);

		auto* openSearch = new AssetSearch(widget, widget->GetNextPos(), Point(fullWidth, 84),
			L"Open Sound", { ResourceType::Audio },
			[this](AssetSearch*, const AssetSearchResult& result)
			{
				const fs::path& chosen = !result.assetPath.empty() ? result.assetPath : result.absolutePath;
				_openSoundPath = chosen.string();
				_openSound = nullptr; // reload on next play
			});
		if (!_openSoundPath.empty())
			openSearch->SetValue(std::wstring(_openSoundPath.begin(), _openSoundPath.end()));

		auto* closeSearch = new AssetSearch(widget, widget->GetNextPos(), Point(fullWidth, 84),
			L"Close Sound", { ResourceType::Audio },
			[this](AssetSearch*, const AssetSearchResult& result)
			{
				const fs::path& chosen = !result.assetPath.empty() ? result.assetPath : result.absolutePath;
				_closeSoundPath = chosen.string();
				_closeSound = nullptr;
			});
		if (!_closeSoundPath.empty())
			closeSearch->SetValue(std::wstring(_closeSoundPath.begin(), _closeSoundPath.end()));

		return true;
	}
}
