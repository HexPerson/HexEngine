#include "ParticleWorldSystem.hpp"

#include "ParticleEffect.hpp"
#include "Scene.hpp"
#include "../Entity/Component/ParticleSystemComponent.hpp"
#include "../Entity/Component/PointLight.hpp"
#include "../Entity/Component/SpotLight.hpp"
#include "../Entity/Component/Transform.hpp"
#include "../Environment/IEnvironment.hpp"
#include "../Environment/LogFile.hpp"
#include "../Environment/TimeManager.hpp"
#include "../Graphics/IGraphicsDevice.hpp"
#include "../Graphics/Material.hpp"
#include "../Graphics/VolumetricScattering.hpp"
#include "../Scene/Mesh.hpp"
#include "../Scene/MeshInstance.hpp"
#include "../Input/HVar.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace HexEngine
{
	HVar r_particleEnable("r_particleEnable", "Enable GPU particle simulation/rendering", true, false, true);
	HVar r_particleMaxParticles("r_particleMaxParticles", "Global max number of GPU particles", 262144, 1024, 1048576);
	HVar r_particleMaxEmitters("r_particleMaxEmitters", "Global max number of active GPU emitters", 1024, 1, 4096);
	// Diagnostic: logs every frame-emitter's pool allocation + spawn count
	// once per ~60 frames. Turn on when an effect looks starved (e.g. "7
	// snowflakes in a blizzard") to see whether the emitter actually got
	// the particle budget it asked for and how many spawns fired.
	HVar r_particleDebugLog("r_particleDebugLog", "Log per-emitter pool/spawn stats once per second", false, false, true);
	// Scale on the froxel-derived particle light probe. The probe is the
	// fog's MEAN inscattered radiance (integration inscatter / opacity),
	// which is already in final-composite colour units - so a scale near
	// 1.0 makes a flake match the brightness of the fog it sits in. >1
	// pushes flakes brighter than their surrounding haze for extra sparkle
	// in lamp cones. (Was 350 when this probed the raw scatter volume,
	// whose radiance carries a tiny ~0.025 Mie coefficient - that volume
	// is no longer used for the probe; see ParticleBillboardLit.shader.)
	HVar r_particleFroxelLightScale("r_particleFroxelLightScale", "Brightness scale for froxel-grid particle lighting", 1.5f, 0.0f, 50.0f);
	HVar r_particleDeltaClamp("r_particleDeltaClamp", "Clamp particle simulation delta time", 0.033f, 0.001f, 0.2f);
	HVar r_particleDebugStats("r_particleDebugStats", "Log periodic GPU particle stats", false, false, true);
	HVar r_particleDepthJitterBias("r_particleDepthJitterBias", "View-depth jitter bias for particle self-overlap reduction", 0.01f, 0.0f, 0.05f);
	HVar r_particleTransparencyAssist("r_particleTransparencyAssist", "Enable transparency self-overlap assist for particles", false, false, true);
	HVar r_particleTransparencyDepthBias("r_particleTransparencyDepthBias", "Depth bias strength for transparency assist", 0.25f, 0.0f, 1.0f);
	HVar r_particleTransparencyDither("r_particleTransparencyDither", "Dither strength for transparency assist", 0.12f, 0.0f, 1.0f);
	// Quality scale: multiplies every emitter's spawn rate, prewarm and pool size,
	// so lower graphics settings draw (and simulate) fewer particles - weather
	// snow/rain is by far the biggest consumer. Games set it from their options.
	HVar r_particleDensity("r_particleDensity", "Scale on every emitter's spawn rate and particle pool (graphics quality)", 1.0f, 0.05f, 1.0f);

	namespace
	{
		float ParticleDensity()
		{
			return std::clamp(r_particleDensity._val.f32, 0.05f, 1.0f);
		}

		uint32_t ScaledEmitterPool(uint32_t maxParticles)
		{
			const uint32_t requested = std::max(1u, maxParticles);
			const float density = ParticleDensity();
			if (density >= 0.999f)
				return requested;
			// Keep a small floor so tiny effects (sparks, a single puff) still show.
			return std::max(std::min(requested, 16u), (uint32_t)std::ceil((float)requested * density));
		}

		constexpr uint32_t ParticleFlags_LocalSpace = HEX_BITSET(0);
		constexpr uint32_t ParticleFlags_ShapePoint = 0;
		constexpr uint32_t ParticleFlags_ShapeSphere = 1;
		constexpr uint32_t ParticleFlags_ShapeHemisphere = 2;
		constexpr uint32_t ParticleFlags_ShapeBox = 3;
		constexpr uint32_t ParticleFlags_ShapeCone = 4;
		constexpr uint32_t ParticleFlags_ShapeDisc = 5;
		constexpr uint32_t ParticleFlags_ShapeLine = 6;

		constexpr uint32_t ParticleFlags_FacingShift = 8;
		constexpr uint32_t ParticleFlags_AlphaCurve3 = HEX_BITSET(16);
		constexpr uint32_t ParticleFlags_ReceiveLighting = HEX_BITSET(17);
		constexpr uint32_t ParticleFlags_ShelterOccluded = HEX_BITSET(18);   // mirror in ParticleSimulate.shader

		BlendState ToBlendState(ParticleBlendMode mode)
		{
			switch (mode)
			{
			case ParticleBlendMode::Opaque:
				return BlendState::Opaque;
			case ParticleBlendMode::Additive:
				return BlendState::Additive;
			case ParticleBlendMode::PremultipliedAlpha:
				return BlendState::TransparencyPreserveAlpha;
			case ParticleBlendMode::AlphaBlended:
			default:
				return BlendState::Transparency;
			}
		}

		uint32_t ToShapeFlag(ParticleShapeType type)
		{
			switch (type)
			{
			default: return ParticleFlags_ShapePoint;
			case ParticleShapeType::Sphere: return ParticleFlags_ShapeSphere;
			case ParticleShapeType::Hemisphere: return ParticleFlags_ShapeHemisphere;
			case ParticleShapeType::Box: return ParticleFlags_ShapeBox;
			case ParticleShapeType::Cone: return ParticleFlags_ShapeCone;
			case ParticleShapeType::Disc: return ParticleFlags_ShapeDisc;
			case ParticleShapeType::Line: return ParticleFlags_ShapeLine;
			}
		}

		bool IsEmitterEnabledForPlay(const ParticleSystemComponent* component, const ParticleEmitterDesc& emitter)
		{
			if (!emitter.enabled)
				return false;
			if (!component->IsPlaying() || component->IsPaused())
				return false;
			return true;
		}
	}

	void ParticleWorldSystem::Create()
	{
		Destroy();

		_simulateShader = IShader::Create("EngineData.Shaders/ParticleSimulate.hcs");
		_litSpriteShader = IShader::Create("EngineData.Shaders/ParticleBillboardLit.hcs");
		_simConstants = g_pEnv->_graphicsDevice->CreateConstantBuffer(sizeof(ParticleSimConstants));
		_lightConstants = g_pEnv->_graphicsDevice->CreateConstantBuffer(sizeof(ParticleLightConstants));

		_spriteMesh = Mesh::Create("EngineData.Models/Primitives/billboard.hmesh");
		if (_spriteMesh == nullptr)
		{
			_spriteMesh = Mesh::Create("EngineData.Models/Primitives/quad.hmesh");
		}
		_defaultSpriteMaterial = Material::Create("EngineData.Materials/Billboard.hmat");
		_activeSpriteMaterial = _defaultSpriteMaterial;
		_activeBlendState = BlendState::Transparency;
		_activeSpriteMaterialPath.clear();
		for (uint32_t t = 0u; t < kMaxParticleTextures; ++t)
		{
			_activeSpriteTextures[t].reset();
			_activeSpriteTexturePaths[t].clear();
		}
	}

	void ParticleWorldSystem::Destroy()
	{
		_componentState.clear();
		_stableSpawnIndexByEmitter.clear();
		_frameEmitters.clear();
		_frameEmitterGpu.clear();

		SAFE_RELEASE(_particleStateUav);
		SAFE_RELEASE(_particleStateSrv);
		SAFE_RELEASE(_particleStateBuffer);

		SAFE_RELEASE(_emitterUav);
		SAFE_RELEASE(_emitterSrv);
		SAFE_RELEASE(_emitterBuffer);

		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			SAFE_RELEASE(_instanceAppendUav[i]);
			SAFE_RELEASE(_instanceAppendSrv[i]);
			SAFE_RELEASE(_instanceAppendBuffer[i]);
			SAFE_RELEASE(_instanceVertexBuffer[i]);
			SAFE_RELEASE(_drawArgsBuffer[i]);
		}

		SAFE_DELETE(_simConstants);
		SAFE_DELETE(_lightConstants);
		_litSpriteShader.reset();
		_activeSpriteMaterial.reset();
		_activeBlendState = BlendState::Transparency;
		_activeSpriteMaterialPath.clear();
		for (uint32_t t = 0u; t < kMaxParticleTextures; ++t)
		{
			_activeSpriteTextures[t].reset();
			_activeSpriteTexturePaths[t].clear();
		}
		_maxParticles = 0;
		_maxEmitters = 0;
		_activeParticleCapacity = 0;
	}

	void ParticleWorldSystem::TickComponent(ParticleSystemComponent* component, float frameTime)
	{
		if (component == nullptr)
			return;

		auto& state = _componentState[component];
		state.accumulatedAge += frameTime;
	}

	void ParticleWorldSystem::OnComponentChanged(ParticleSystemComponent* component)
	{
		if (component == nullptr)
			return;

		auto& state = _componentState[component];
		state.needsReset = true;
		state.accumulatedAge = 0.0f;
		state.emissionRemainder.clear();
	}

	void ParticleWorldSystem::OnComponentDestroyed(ParticleSystemComponent* component)
	{
		if (component == nullptr)
			return;

		_componentState.erase(component);
		ClearGpuBuffers();
	}

	void ParticleWorldSystem::ResetComponent(ParticleSystemComponent* component)
	{
		if (component == nullptr)
			return;

		auto it = _componentState.find(component);
		if (it != _componentState.end())
		{
			it->second.needsReset = true;
			it->second.accumulatedAge = 0.0f;
			std::fill(it->second.emissionRemainder.begin(), it->second.emissionRemainder.end(), 0.0f);
		}

		ClearGpuBuffers();
	}

	void ParticleWorldSystem::Render(Scene* scene, Camera* camera, ITexture2D* target, ITexture2D* depthStencil)
	{
		if (!r_particleEnable._val.b || scene == nullptr || camera == nullptr || target == nullptr)
			return;

		if (_simulateShader == nullptr || _spriteMesh == nullptr || _defaultSpriteMaterial == nullptr)
			return;

		// EnsureBuffers / RunSimulationCompute / ClearGpuBuffers all do raw
		// D3D11 (ID3D11Buffer / UAV / CS dispatch). Under non-D3D11 backends
		// the reinterpret_cast of GetNativeDevice() to ID3D11Device* lands on
		// ID3D12Device's GetPrivateData and the debug layer flags
		// CORRUPTED_PARAMETER2. Bypass particle simulation until a per-
		// backend port lands in B5.
		if (g_pEnv->_graphicsDevice->GetBackend() != GraphicsBackend::D3D11)
			return;

		float dt = g_pEnv && g_pEnv->_timeManager ? (float)g_pEnv->_timeManager->GetGameFrameTime() : _frameTime;
		dt = std::clamp(dt, 0.0f, r_particleDeltaClamp._val.f32);

		if (!BuildEmitters(scene, camera, dt))
			return;

		RunSimulationCompute(dt, camera);
		RenderSprites(scene, camera, target, depthStencil);

		if (r_particleDebugStats._val.b && g_pEnv && g_pEnv->_timeManager && (g_pEnv->_timeManager->_frameCount % 120ull) == 0ull)
		{
			LOG_INFO("Particles: emitters=%u capacity=%u", (uint32_t)_frameEmitters.size(), _activeParticleCapacity);
		}
	}

	bool ParticleWorldSystem::BuildEmitters(Scene* scene, Camera* camera, float dt)
	{
		(void)camera;
		std::vector<ParticleSystemComponent*> components;
		scene->GetComponents<ParticleSystemComponent>(components);
		if (components.empty())
			return false;

		_frameEmitters.clear();
		_frameEmitterGpu.clear();
		fs::path requestedMaterialPath;
		// Unique particle textures requested by this frame's emitters, capped
		// at kMaxParticleTextures. Each emitter gets an index into this list
		// (packed into its GPU flags); emitters beyond the cap fall back to
		// slot 0 rather than dropping.
		std::vector<fs::path> frameTexturePaths;
		BlendState requestedBlendState = BlendState::Transparency;
		bool hasRequestedRenderResource = false;

		const uint32_t maxParticlesBudget = (uint32_t)std::max(1024, r_particleMaxParticles._val.i32);
		const uint32_t maxEmittersBudget = (uint32_t)std::max(1, r_particleMaxEmitters._val.i32);

		uint32_t candidateEmitterCount = 0;
		uint64_t candidateParticleDemand = 0;
		for (auto* component : components)
		{
			if (component == nullptr || component->GetEntity() == nullptr || component->GetEntity()->IsPendingDeletion())
				continue;

			auto effect = component->GetEffect();
			if (effect == nullptr)
				continue;

			for (const auto& emitter : effect->emitters)
			{
				if (!emitter.enabled)
					continue;

				++candidateEmitterCount;
				candidateParticleDemand += ScaledEmitterPool(emitter.maxParticles);
				if (candidateEmitterCount >= maxEmittersBudget)
					break;
			}

			if (candidateEmitterCount >= maxEmittersBudget)
				break;
		}

		uint32_t particleOffset = 0;
		uint64_t remainingParticleDemand = std::max<uint64_t>(1ull, candidateParticleDemand);
		for (auto* component : components)
		{
			if (component == nullptr || component->GetEntity() == nullptr || component->GetEntity()->IsPendingDeletion())
				continue;

			auto effect = component->GetEffect();
			if (effect == nullptr)
				continue;

			auto& runtimeState = _componentState[component];
			if (runtimeState.emissionRemainder.size() != effect->emitters.size())
				runtimeState.emissionRemainder.resize(effect->emitters.size(), 0.0f);

			const auto triggerCount = component->ConsumePendingTriggerCount();
			auto* transform = component->GetEntity()->GetComponent<Transform>();
			const auto entityPos = component->GetEntity()->GetWorldTM().Translation();
			const auto entityForward = transform ? transform->GetForward() : math::Vector3::Forward;

			for (uint32_t emitterIdx = 0; emitterIdx < effect->emitters.size(); ++emitterIdx)
			{
				if (_frameEmitters.size() >= maxEmittersBudget)
					break;

				const auto& emitter = effect->emitters[emitterIdx];
				if (!emitter.enabled)
					continue;

				const uint32_t requestedEmitterParticles = ScaledEmitterPool(emitter.maxParticles);

				if (!hasRequestedRenderResource)
				{
					// Material + blend still come from the first emitter (one
					// shared render pass), but textures are per-emitter now.
					requestedMaterialPath = emitter.materialPath;
					requestedBlendState = ToBlendState(emitter.blendMode);
					hasRequestedRenderResource = true;
				}

				// Resolve this emitter's texture slot. Up to
				// kMaxParticleTextures unique textures per frame; the index
				// rides in flags bits 28..29 and the sim shader stamps it
				// into each instance so the pixel shader can select the
				// right map. Overflow (5th+ unique texture) falls back to
				// slot 0 - same behaviour every emitter used to get.
				uint32_t emitterTextureIndex = 0;
				if (!emitter.texturePath.empty())
				{
					auto texIt = std::find(frameTexturePaths.begin(), frameTexturePaths.end(), emitter.texturePath);
					if (texIt != frameTexturePaths.end())
					{
						emitterTextureIndex = (uint32_t)std::distance(frameTexturePaths.begin(), texIt);
					}
					else if (frameTexturePaths.size() < (size_t)kMaxParticleTextures)
					{
						emitterTextureIndex = (uint32_t)frameTexturePaths.size();
						frameTexturePaths.push_back(emitter.texturePath);
					}
				}

				const uint32_t remainingParticleBudget = (particleOffset < maxParticlesBudget) ? (maxParticlesBudget - particleOffset) : 0u;
				if (remainingParticleBudget == 0u)
				{
					remainingParticleDemand = (remainingParticleDemand > requestedEmitterParticles) ? (remainingParticleDemand - requestedEmitterParticles) : 1ull;
					continue;
				}

				const uint32_t weightedShareParticles = std::max(
					1u,
					(uint32_t)std::min<uint64_t>(
						remainingParticleBudget,
						(std::max<uint64_t>(1ull, (uint64_t)remainingParticleBudget * (uint64_t)requestedEmitterParticles)) / std::max<uint64_t>(1ull, remainingParticleDemand)));
				const uint32_t emitterMaxParticles = std::min(requestedEmitterParticles, weightedShareParticles);

				EmitterBuildData build;
				build.component = component;
				build.effect = effect.get();
				build.emitter = &emitter;
				build.emitterGlobalIndex = (uint32_t)_frameEmitters.size();
				build.poolStart = particleOffset;
				build.poolCount = emitterMaxParticles;
				build.emitterPosition = entityPos;
				build.emitterForward = entityForward;

				uint32_t spawnCount = 0;
				if (IsEmitterEnabledForPlay(component, emitter))
				{
					const float effectiveDt = dt * component->GetTimeScale();
					const float scaledRate = emitter.emission.rate * ParticleDensity();
					runtimeState.emissionRemainder[emitterIdx] += scaledRate * std::max(effectiveDt, 0.0f);
					const uint32_t rateSpawn = (uint32_t)std::floor(runtimeState.emissionRemainder[emitterIdx]);
					runtimeState.emissionRemainder[emitterIdx] -= (float)rateSpawn;
					spawnCount += rateSpawn;

					if (runtimeState.needsReset && emitter.emission.burst > 0)
						spawnCount += emitter.emission.burst;

					if (triggerCount > 0 && emitterIdx == 0)
						spawnCount += triggerCount;

					if (runtimeState.needsReset && emitter.prewarm)
					{
						spawnCount += (uint32_t)std::min<float>((float)emitterMaxParticles, scaledRate * emitter.emission.prewarmTime);
					}
				}

				build.spawnThisFrame = std::min(spawnCount, emitterMaxParticles);

				// Ground-truth allocation log (r_particleDebugLog). Throttled
				// so it's readable; prints requested vs granted pool size and
				// this frame's spawn count - the fastest way to tell apart
				// "budget starved", "never spawned" and "spawned but invisible".
				if (r_particleDebugLog._val.b && g_pEnv->_timeManager != nullptr &&
					(g_pEnv->_timeManager->_frameCount % 60u) == 0u)
				{
					LOG_WARN("ParticleDbg '%s/%s': requested=%u granted=%u spawnNow=%u rate=%.0f reset=%d demand=%llu",
						effect->name.c_str(), emitter.name.c_str(),
						requestedEmitterParticles, emitterMaxParticles, build.spawnThisFrame,
						emitter.emission.rate, runtimeState.needsReset ? 1 : 0,
						(unsigned long long)candidateParticleDemand);
				}

				EmitterGpu gpu = {};
				gpu.emitterPosition = math::Vector4(build.emitterPosition.x, build.emitterPosition.y, build.emitterPosition.z, 1.0f);
				gpu.emitterVelocity = math::Vector4(build.emitterVelocity.x, build.emitterVelocity.y, build.emitterVelocity.z, 0.0f);
				gpu.emitterForward = math::Vector4(build.emitterForward.x, build.emitterForward.y, build.emitterForward.z, 0.0f);
				gpu.shapeParams0 = math::Vector4(
					emitter.shape.radius,
					emitter.shape.innerRadius,
					emitter.shape.coneAngleDegrees,
					emitter.shape.lineLength);
				gpu.shapeParams1 = math::Vector4(
					emitter.shape.boxExtents.x,
					emitter.shape.boxExtents.y,
					emitter.shape.boxExtents.z,
					emitter.shape.randomDirection ? 1.0f : 0.0f);
				gpu.simulation0 = math::Vector4(emitter.constantForce.x, emitter.constantForce.y, emitter.constantForce.z, emitter.drag);
				gpu.simulation1 = math::Vector4(emitter.gravity.x, emitter.gravity.y, emitter.gravity.z, emitter.sizeRange.y);
				gpu.simulation2 = math::Vector4(emitter.noiseAmplitude, emitter.noiseFrequency, emitter.velocityInheritance, emitter.sizeRange.x);
				gpu.simulation3 = math::Vector4(emitter.alphaOverLifetime.x, emitter.alphaOverLifetime.y, emitter.speedOverLifetime.x, emitter.speedOverLifetime.y);
				gpu.simulation4 = math::Vector4(
					emitter.alphaOverLifetimeCurve.x,
					emitter.alphaOverLifetimeCurve.y,
					emitter.alphaOverLifetimeCurve.z,
					std::clamp(emitter.alphaOverLifetimeCurveMidpoint, 0.001f, 0.999f));
				const float flipRows = (float)std::max(1u, emitter.flipbook.rows);
				const float flipCols = (float)std::max(1u, emitter.flipbook.columns);
				const float flipFps = std::max(0.0f, emitter.flipbook.framesPerSecond);
				float flipMode = 0.0f;
				if (emitter.flipbook.enabled && emitter.flipbook.rows > 0 && emitter.flipbook.columns > 0 && (emitter.flipbook.rows * emitter.flipbook.columns) > 1)
					flipMode = emitter.flipbook.stretchToLifetime ? 1.0f : 2.0f; // 1=lifetime stretch, 2=absolute fps loop
				gpu.simulation5 = math::Vector4(flipRows, flipCols, flipFps, flipMode);
				gpu.colorStart = emitter.startColor;
				gpu.colorEnd = emitter.endColor;
				gpu.lifeParams = math::Vector4(
					emitter.lifetimeRange.x,
					emitter.lifetimeRange.y,
					emitter.speedRange.x,
					emitter.speedRange.y);
				const uint64_t emitterKey = MakeComponentKey(component, emitterIdx);
				const uint32_t stableSpawnOffset = runtimeState.needsReset ? 0u : (_stableSpawnIndexByEmitter.contains(emitterKey) ? _stableSpawnIndexByEmitter[emitterKey] : 0u);
				gpu.poolStart = build.poolStart;
				gpu.poolCount = build.poolCount;
				gpu.spawnRemaining = (int32_t)build.spawnThisFrame;
				gpu.spawnOffset = (build.poolCount > 0u) ? (stableSpawnOffset % build.poolCount) : 0u;
				gpu.flags = ToShapeFlag(emitter.shape.type) | ((uint32_t)emitter.facingMode << ParticleFlags_FacingShift);
				if ((component->GetLocalSpaceOverrideEnabled() && component->GetLocalSpaceOverride()) || (!component->GetLocalSpaceOverrideEnabled() && emitter.simulateInLocalSpace))
					gpu.flags |= ParticleFlags_LocalSpace;

				const bool effectiveReceiveLighting = emitter.overrideReceiveLightingEnabled ? emitter.overrideReceiveLighting : component->GetReceiveLighting();
				if (effectiveReceiveLighting)
					gpu.flags |= ParticleFlags_ReceiveLighting;
				if (emitter.useThreePointAlphaCurve)
					gpu.flags |= ParticleFlags_AlphaCurve3;
				if (emitter.shelterOccluded)
					gpu.flags |= ParticleFlags_ShelterOccluded;
				// Texture slot index in bits 28..29 (kMaxParticleTextures=4).
				// The sim shader stamps this into each rendered instance so
				// the billboard pixel shader samples the right texture.
				gpu.flags |= (emitterTextureIndex & 3u) << 28u;

				_frameEmitters.push_back(build);
				_frameEmitterGpu.push_back(gpu);

				if (build.poolCount > 0u)
				{
					_stableSpawnIndexByEmitter[emitterKey] = (gpu.spawnOffset + build.spawnThisFrame) % build.poolCount;
				}

				particleOffset += emitterMaxParticles;
				remainingParticleDemand = (remainingParticleDemand > requestedEmitterParticles) ? (remainingParticleDemand - requestedEmitterParticles) : 1ull;
			}

			runtimeState.needsReset = false;
		}

		if (_frameEmitters.empty())
			return false;

		if (hasRequestedRenderResource)
		{
			_activeBlendState = requestedBlendState;
			if (requestedMaterialPath != _activeSpriteMaterialPath)
			{
				_activeSpriteMaterialPath = requestedMaterialPath;
				if (_activeSpriteMaterialPath.empty())
				{
					_activeSpriteMaterial = _defaultSpriteMaterial;
				}
				else
				{
					auto material = Material::Create(_activeSpriteMaterialPath);
					if (material != nullptr)
						_activeSpriteMaterial = material;
					else
						_activeSpriteMaterial = _defaultSpriteMaterial;
				}
			}

			// Load/refresh the frame's particle texture set. Slots track the
			// unique paths gathered during the emitter walk; unchanged slots
			// keep their loaded texture (no per-frame reload churn).
			for (uint32_t t = 0u; t < kMaxParticleTextures; ++t)
			{
				const fs::path want = (t < frameTexturePaths.size()) ? frameTexturePaths[t] : fs::path();
				if (want != _activeSpriteTexturePaths[t])
				{
					_activeSpriteTexturePaths[t] = want;
					if (want.empty())
						_activeSpriteTextures[t].reset();
					else
						_activeSpriteTextures[t] = ITexture2D::Create(want);
				}
			}
		}

		_activeParticleCapacity = particleOffset;
		EnsureBuffers(std::max(1u, particleOffset), std::max(1u, (uint32_t)_frameEmitters.size()));
		if (_particleStateBuffer == nullptr || _emitterBuffer == nullptr)
			return false;

		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			if (_instanceAppendBuffer[i] == nullptr || _instanceVertexBuffer[i] == nullptr || _drawArgsBuffer[i] == nullptr)
				return false;
		}

		return true;
	}

	void ParticleWorldSystem::EnsureBuffers(uint32_t maxParticles, uint32_t maxEmitters)
	{
		if (_maxParticles >= maxParticles && _maxEmitters >= maxEmitters)
			return;

		SAFE_RELEASE(_particleStateUav);
		SAFE_RELEASE(_particleStateSrv);
		SAFE_RELEASE(_particleStateBuffer);
		SAFE_RELEASE(_emitterUav);
		SAFE_RELEASE(_emitterSrv);
		SAFE_RELEASE(_emitterBuffer);
		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			SAFE_RELEASE(_instanceAppendUav[i]);
			SAFE_RELEASE(_instanceAppendSrv[i]);
			SAFE_RELEASE(_instanceAppendBuffer[i]);
			SAFE_RELEASE(_instanceVertexBuffer[i]);
			SAFE_RELEASE(_drawArgsBuffer[i]);
		}

		ID3D11Device* device = reinterpret_cast<ID3D11Device*>(g_pEnv->_graphicsDevice->GetNativeDevice());
		if (device == nullptr)
			return;

		_maxParticles = maxParticles;
		_maxEmitters = maxEmitters;

		D3D11_BUFFER_DESC particleDesc = {};
		particleDesc.ByteWidth = sizeof(ParticleStateGpu) * _maxParticles;
		particleDesc.Usage = D3D11_USAGE_DEFAULT;
		particleDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		particleDesc.CPUAccessFlags = 0;
		particleDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		particleDesc.StructureByteStride = sizeof(ParticleStateGpu);
		CHECK_HR(device->CreateBuffer(&particleDesc, nullptr, &_particleStateBuffer));

		D3D11_SHADER_RESOURCE_VIEW_DESC particleSrvDesc = {};
		particleSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
		particleSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		particleSrvDesc.Buffer.FirstElement = 0;
		particleSrvDesc.Buffer.NumElements = _maxParticles;
		CHECK_HR(device->CreateShaderResourceView(_particleStateBuffer, &particleSrvDesc, &_particleStateSrv));

		D3D11_UNORDERED_ACCESS_VIEW_DESC particleUavDesc = {};
		particleUavDesc.Format = DXGI_FORMAT_UNKNOWN;
		particleUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		particleUavDesc.Buffer.FirstElement = 0;
		particleUavDesc.Buffer.NumElements = _maxParticles;
		CHECK_HR(device->CreateUnorderedAccessView(_particleStateBuffer, &particleUavDesc, &_particleStateUav));

		D3D11_BUFFER_DESC emitterDesc = {};
		emitterDesc.ByteWidth = sizeof(EmitterGpu) * _maxEmitters;
		emitterDesc.Usage = D3D11_USAGE_DEFAULT;
		emitterDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		emitterDesc.CPUAccessFlags = 0;
		emitterDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		emitterDesc.StructureByteStride = sizeof(EmitterGpu);
		CHECK_HR(device->CreateBuffer(&emitterDesc, nullptr, &_emitterBuffer));

		D3D11_SHADER_RESOURCE_VIEW_DESC emitterSrvDesc = {};
		emitterSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
		emitterSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		emitterSrvDesc.Buffer.FirstElement = 0;
		emitterSrvDesc.Buffer.NumElements = _maxEmitters;
		CHECK_HR(device->CreateShaderResourceView(_emitterBuffer, &emitterSrvDesc, &_emitterSrv));

		D3D11_UNORDERED_ACCESS_VIEW_DESC emitterUavDesc = {};
		emitterUavDesc.Format = DXGI_FORMAT_UNKNOWN;
		emitterUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		emitterUavDesc.Buffer.FirstElement = 0;
		emitterUavDesc.Buffer.NumElements = _maxEmitters;
		CHECK_HR(device->CreateUnorderedAccessView(_emitterBuffer, &emitterUavDesc, &_emitterUav));

		const uint32_t perBinCapacity = std::max(1u, (_maxParticles + TransparentDepthBinCount - 1u) / TransparentDepthBinCount);

		D3D11_BUFFER_DESC instanceAppendDesc = {};
		instanceAppendDesc.ByteWidth = sizeof(MeshInstanceData) * perBinCapacity;
		instanceAppendDesc.Usage = D3D11_USAGE_DEFAULT;
		instanceAppendDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		instanceAppendDesc.CPUAccessFlags = 0;
		instanceAppendDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		instanceAppendDesc.StructureByteStride = sizeof(MeshInstanceData);

		D3D11_SHADER_RESOURCE_VIEW_DESC instanceAppendSrvDesc = {};
		instanceAppendSrvDesc.Format = DXGI_FORMAT_UNKNOWN;
		instanceAppendSrvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		instanceAppendSrvDesc.Buffer.FirstElement = 0;
		instanceAppendSrvDesc.Buffer.NumElements = perBinCapacity;

		D3D11_UNORDERED_ACCESS_VIEW_DESC instanceAppendUavDesc = {};
		instanceAppendUavDesc.Format = DXGI_FORMAT_UNKNOWN;
		instanceAppendUavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		instanceAppendUavDesc.Buffer.FirstElement = 0;
		instanceAppendUavDesc.Buffer.NumElements = perBinCapacity;
		instanceAppendUavDesc.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;

		D3D11_BUFFER_DESC instanceVertexDesc = {};
		instanceVertexDesc.ByteWidth = sizeof(MeshInstanceData) * perBinCapacity;
		instanceVertexDesc.Usage = D3D11_USAGE_DEFAULT;
		instanceVertexDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		instanceVertexDesc.CPUAccessFlags = 0;
		instanceVertexDesc.MiscFlags = 0;
		instanceVertexDesc.StructureByteStride = 0;

		D3D11_BUFFER_DESC argsDesc = {};
		argsDesc.ByteWidth = sizeof(D3D11_DRAW_INDEXED_INSTANCED_INDIRECT_ARGS);
		argsDesc.Usage = D3D11_USAGE_DEFAULT;
		argsDesc.BindFlags = 0;
		argsDesc.CPUAccessFlags = 0;
		argsDesc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;

		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			CHECK_HR(device->CreateBuffer(&instanceAppendDesc, nullptr, &_instanceAppendBuffer[i]));
			CHECK_HR(device->CreateShaderResourceView(_instanceAppendBuffer[i], &instanceAppendSrvDesc, &_instanceAppendSrv[i]));
			CHECK_HR(device->CreateUnorderedAccessView(_instanceAppendBuffer[i], &instanceAppendUavDesc, &_instanceAppendUav[i]));
			CHECK_HR(device->CreateBuffer(&instanceVertexDesc, nullptr, &_instanceVertexBuffer[i]));
			CHECK_HR(device->CreateBuffer(&argsDesc, nullptr, &_drawArgsBuffer[i]));
		}

		ClearGpuBuffers();
	}

	void ParticleWorldSystem::ClearGpuBuffers()
	{
		ID3D11DeviceContext* context = reinterpret_cast<ID3D11DeviceContext*>(g_pEnv->_graphicsDevice->GetNativeDeviceContext());
		if (context == nullptr)
			return;

		UINT clearData[4] = { 0, 0, 0, 0 };
		if (_particleStateUav)
			context->ClearUnorderedAccessViewUint(_particleStateUav, clearData);
		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			if (_instanceAppendUav[i])
				context->ClearUnorderedAccessViewUint(_instanceAppendUav[i], clearData);
		}
	}

	void ParticleWorldSystem::RunSimulationCompute(float dt, Camera* camera)
	{
		if (_frameEmitters.empty() || _simulateShader == nullptr)
			return;

		ID3D11DeviceContext* context = reinterpret_cast<ID3D11DeviceContext*>(g_pEnv->_graphicsDevice->GetNativeDeviceContext());
		if (context == nullptr)
			return;

		context->UpdateSubresource(_emitterBuffer, 0, nullptr, _frameEmitterGpu.data(), 0, 0);

		ParticleSimConstants simConstants = {};
		auto* camTransform = camera->GetEntity() ? camera->GetEntity()->GetComponent<Transform>() : nullptr;
		const math::Vector3 camPos = camera->GetEntity() ? camera->GetEntity()->GetPosition() : math::Vector3::Zero;
		const math::Vector3 camRight = camTransform ? camTransform->GetRight() : math::Vector3::Right;
		const math::Vector3 camUp = camTransform ? camTransform->GetUp() : math::Vector3::Up;
		const math::Vector3 camForward = camTransform ? camTransform->GetForward() : math::Vector3::Forward;
		simConstants.cameraPos = math::Vector4(camPos.x, camPos.y, camPos.z, 1.0f);
		simConstants.cameraRight = math::Vector4(camRight.x, camRight.y, camRight.z, 0.0f);
		simConstants.cameraUp = math::Vector4(camUp.x, camUp.y, camUp.z, 0.0f);
		simConstants.cameraForward = math::Vector4(camForward.x, camForward.y, camForward.z, 0.0f);
		simConstants.dtTime = math::Vector4(dt, g_pEnv->_timeManager ? (float)g_pEnv->_timeManager->GetTime() : 0.0f, 0.0f, 0.0f);
		simConstants.globalParams = math::Vector4(
			(float)_activeParticleCapacity,
			(float)_frameEmitters.size(),
			(float)_frameIndex,
			std::clamp(r_particleDepthJitterBias._val.f32, 0.0f, 0.05f));
		if (_simConstants)
			_simConstants->Write(&simConstants, sizeof(simConstants));

		D3D11_DRAW_INDEXED_INSTANCED_INDIRECT_ARGS args = {};
		args.IndexCountPerInstance = _spriteMesh ? _spriteMesh->GetNumIndices() : 0;
		args.InstanceCount = 0;
		args.StartIndexLocation = 0;
		args.BaseVertexLocation = 0;
		args.StartInstanceLocation = 0;
		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			context->UpdateSubresource(_drawArgsBuffer[i], 0, nullptr, &args, 0, 0);
		}

		auto* computeStage = _simulateShader->GetShaderStage(ShaderStage::ComputeShader);
		if (computeStage == nullptr)
			return;

		ID3D11Buffer* cbs[1] = { _simConstants ? reinterpret_cast<ID3D11Buffer*>(_simConstants->GetNativePtr()) : nullptr };
		ID3D11UnorderedAccessView* uavs[2 + TransparentDepthBinCount] = { _particleStateUav, _emitterUav };
		UINT initialCounts[2 + TransparentDepthBinCount] = { (UINT)-1, (UINT)-1 };
		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			uavs[2 + i] = _instanceAppendUav[i];
			initialCounts[2 + i] = 0;
		}

		context->CSSetConstantBuffers(6, 1, cbs);
		context->CSSetUnorderedAccessViews(0, 2 + TransparentDepthBinCount, uavs, initialCounts);
		context->CSSetShader(reinterpret_cast<ID3D11ComputeShader*>(computeStage->GetNativePtr()), nullptr, 0);
		context->Dispatch(std::max(1u, (_activeParticleCapacity + 63u) / 64u), 1, 1);

		ID3D11UnorderedAccessView* nullUavs[2 + TransparentDepthBinCount] = {};
		ID3D11Buffer* nullCbs[1] = {};
		context->CSSetUnorderedAccessViews(0, 2 + TransparentDepthBinCount, nullUavs, nullptr);
		context->CSSetConstantBuffers(6, 1, nullCbs);
		context->CSSetShader(nullptr, nullptr, 0);

		for (uint32_t i = 0; i < TransparentDepthBinCount; ++i)
		{
			context->CopyStructureCount(_drawArgsBuffer[i], offsetof(D3D11_DRAW_INDEXED_INSTANCED_INDIRECT_ARGS, InstanceCount), _instanceAppendUav[i]);
			if (_instanceVertexBuffer[i] && _instanceAppendBuffer[i])
				context->CopyResource(_instanceVertexBuffer[i], _instanceAppendBuffer[i]);
		}
		++_frameIndex;
	}

	void ParticleWorldSystem::RenderSprites(Scene* scene, Camera* camera, ITexture2D* target, ITexture2D* depthStencil)
	{
		if (_spriteMesh == nullptr || _defaultSpriteMaterial == nullptr)
			return;

		auto material = _activeSpriteMaterial ? _activeSpriteMaterial : _defaultSpriteMaterial;
		auto shader = _litSpriteShader ? _litSpriteShader : material->GetStandardShader();
		if (shader == nullptr)
			return;

		auto* graphics = g_pEnv->_graphicsDevice;
		material->SaveRenderState();
		graphics->SetRenderTarget(target, depthStencil);
		graphics->SetBlendState(_activeBlendState);
		graphics->SetDepthBufferState(DepthBufferState::DepthRead);
		graphics->SetCullingMode(CullingMode::NoCulling);

		graphics->SetPixelShader(shader->GetShaderStage(ShaderStage::PixelShader));
		graphics->SetVertexShader(shader->GetShaderStage(ShaderStage::VertexShader));
		graphics->SetInputLayout(shader->GetInputLayout());

		// Froxel-fog self-attenuation (Phase D-4 for particles). Particles
		// render AFTER the volumetric apply pass, so the fullscreen apply no
		// longer touches them - instead the particle shader samples the
		// integration volume at each particle's OWN depth and multiplies by
		// that transmittance. When particles rendered before the apply, every
		// particle inherited the fog transmittance of the OPAQUE surface
		// behind it: a snowflake 5m from the camera in front of a building
		// 60m away was attenuated by exp(-sigma*60m) - in blizzard-density
		// fog that erased ~97% of the flakes on screen.
		ITexture3D* fogVolume = (g_pEnv->_volumetricScattering != nullptr)
			? g_pEnv->_volumetricScattering->GetIntegrationVolume()
			: nullptr;

		// The integration volume (bound for fog above) ALSO serves as the
		// particle light probe: its accumulated inscatter / opacity is the
		// fog's mean radiance, which already folds in the shadow-tested sun,
		// shadow-tested point/spot lights, emissive glow and ambient. One
		// tap, derived in the shader - no separate scatter-volume binding.
		// (Probing the raw scatter volume directly made static particles
		// PULSE because that volume is re-jittered every frame.)
		if (_lightConstants != nullptr && scene != nullptr)
		{
			ParticleLightConstants lightData = {};
			BuildLightConstants(scene, lightData);
			lightData.countsAndParams.w = (fogVolume != nullptr) ? 1.0f : 0.0f;
			// transparencyAssist.w = froxel light-probe scale (0 = probe
			// unavailable, shader falls back to the manual light loops).
			lightData.transparencyAssist.w = (fogVolume != nullptr)
				? std::max(0.0f, r_particleFroxelLightScale._val.f32)
				: 0.0f;
			_lightConstants->Write(&lightData, sizeof(lightData));
			graphics->SetConstantBufferPS(7, _lightConstants);
		}

		_spriteMesh->UpdateConstantBuffer(nullptr, math::Matrix::Identity, material.get(), 0, true);

		const uint32_t slotIdx = graphics->GetBoundResourceIndex();
		std::vector<ITexture2D*> textures = {
			material->GetTexture(MaterialTexture::Albedo).get(),
			material->GetTexture(MaterialTexture::Normal).get(),
			material->GetTexture(MaterialTexture::Roughness).get(),
			material->GetTexture(MaterialTexture::Metallic).get(),
			material->GetTexture(MaterialTexture::Height).get(),
			material->GetTexture(MaterialTexture::Emission).get(),
			material->GetTexture(MaterialTexture::Opacity).get(),
			material->GetTexture(MaterialTexture::AmbientOcclusion).get(),
		};
		// Per-emitter particle textures occupy slots 0..3 (repurposing the
		// normal/roughness/metallic positions, which the particle billboard
		// shader never samples). The pixel shader selects by the per-instance
		// texture index the sim shader stamped from emitter flags.
		for (uint32_t t = 0u; t < kMaxParticleTextures; ++t)
		{
			if (_activeSpriteTextures[t] != nullptr)
				textures[t] = _activeSpriteTextures[t].get();
		}
		graphics->SetTexture2DArray(slotIdx, textures);

		// Integration volume at t8 - serves BOTH per-particle fog
		// transmittance (.a) and the light probe (.rgb/(1-.a)); the shader
		// derives both from one sample. No scatter-volume binding needed.
		if (fogVolume != nullptr)
		{
			graphics->SetBoundResourceIndex(8);
			graphics->SetTexture3D(fogVolume);
		}

		_spriteMesh->SetBuffers(false);

		ID3D11DeviceContext* context = reinterpret_cast<ID3D11DeviceContext*>(graphics->GetNativeDeviceContext());
		if (context != nullptr)
		{
			UINT stride = sizeof(MeshInstanceData);
			UINT offset = 0;
			for (uint32_t bin = 0; bin < TransparentDepthBinCount; ++bin)
			{
				if (_instanceVertexBuffer[bin] == nullptr || _drawArgsBuffer[bin] == nullptr)
					continue;

				ID3D11Buffer* instanceBuffer = _instanceVertexBuffer[bin];
				context->IASetVertexBuffers(1, 1, &instanceBuffer, &stride, &offset);
				graphics->DrawIndexedInstancedIndirect(_drawArgsBuffer[bin], 0);
			}
		}
		material->RestoreRenderState();
	}

	void ParticleWorldSystem::BuildLightConstants(Scene* scene, ParticleLightConstants& outLightData) const
	{
		if (scene == nullptr)
			return;

		std::vector<PointLight*> pointLights;
		scene->GetComponents<PointLight>(pointLights);

		uint32_t pointCount = 0;
		for (auto* light : pointLights)
		{
			if (light == nullptr || light->GetEntity() == nullptr || light->GetEntity()->IsPendingDeletion())
				continue;
			if (pointCount >= MaxParticlePointLights)
				break;

			auto* transform = light->GetEntity()->GetComponent<Transform>();
			const math::Vector3 pos = transform ? transform->GetPosition() : light->GetEntity()->GetPosition();
			const auto clr = light->GetDiffuseColour();
			const float strength = std::max(0.0f, light->GetLightStrength() * light->GetLightMultiplier());
			const float radius = std::max(0.05f, light->GetRadius());

			outLightData.pointPosRadius[pointCount] = math::Vector4(pos.x, pos.y, pos.z, radius);
			outLightData.pointColorStrength[pointCount] = math::Vector4(clr.x, clr.y, clr.z, strength);
			++pointCount;
		}

		std::vector<SpotLight*> spotLights;
		scene->GetComponents<SpotLight>(spotLights);

		uint32_t spotCount = 0;
		for (auto* light : spotLights)
		{
			if (light == nullptr || light->GetEntity() == nullptr || light->GetEntity()->IsPendingDeletion())
				continue;
			if (spotCount >= MaxParticleSpotLights)
				break;

			auto* transform = light->GetEntity()->GetComponent<Transform>();
			const math::Vector3 pos = transform ? transform->GetPosition() : light->GetEntity()->GetPosition();
			const math::Vector3 fwd = transform ? transform->GetForward() : math::Vector3::Forward;
			const auto clr = light->GetDiffuseColour();
			const float strength = std::max(0.0f, light->GetLightStrength() * light->GetLightMultiplier());
			const float radius = std::max(0.05f, light->GetRadius());
			const float cosHalfCone = cosf(ToRadian(std::max(0.1f, light->GetConeSize()) * 0.5f));

			outLightData.spotPosRadius[spotCount] = math::Vector4(pos.x, pos.y, pos.z, radius);
			outLightData.spotDirCone[spotCount] = math::Vector4(fwd.x, fwd.y, fwd.z, cosHalfCone);
			outLightData.spotColorStrength[spotCount] = math::Vector4(clr.x, clr.y, clr.z, strength);
			++spotCount;
		}

		outLightData.countsAndParams = math::Vector4((float)pointCount, (float)spotCount, 24.0f, 0.0f);
		outLightData.transparencyAssist = math::Vector4(
			r_particleTransparencyAssist._val.b ? 1.0f : 0.0f,
			std::clamp(r_particleTransparencyDepthBias._val.f32, 0.0f, 1.0f),
			std::clamp(r_particleTransparencyDither._val.f32, 0.0f, 1.0f),
			0.0f);
	}

	uint64_t ParticleWorldSystem::MakeComponentKey(ParticleSystemComponent* component, uint32_t emitterIndex) const
	{
		return ((uint64_t)(uintptr_t)component << 32ull) ^ (uint64_t)emitterIndex;
	}
}
