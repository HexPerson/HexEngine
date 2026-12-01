

#include "AudioManager.hpp"
#include "SoundEffect.hpp"
#include "../HexEngine.hpp"
#include <WAVFileReader.h>
#include "../Entity/Component/RigidBody.hpp"
#include "../Physics/IPhysicsSystem.hpp"
#include <cstring>

namespace HexEngine
{
	// Underwater muffle (underwater S5). DirectXTK's per-voice filters are only
	// reachable through the environmental-reverb path, which this engine creates
	// the AudioEngine WITHOUT (see Create()) - so a true low-pass is an audio-
	// architecture change, not a polish item. What sells "head under water"
	// almost as well is the pair the weather plugin already uses for "indoors":
	// duck the level and drop the pitch. Both are smoothed so a camera bobbing
	// at the waterline doesn't chatter.
	HVar snd_underwater("snd_underwater", "Muffle audio (level duck + pitch drop) while the listener is below the sea surface", true, false, true);
	HVar snd_underwaterVolume("snd_underwaterVolume", "Master volume multiplier while fully submerged", 0.42f, 0.0f, 1.0f);
	HVar snd_masterVolume("snd_masterVolume", "Master volume (game options menu)", 1.0f, 0.0f, 1.0f);
	HVar snd_roomReverb("snd_roomReverb", "Room reverb: probe the space around the listener and blend a reverb that fits its size (outdoors = none)", true, false, true);
	HVar snd_roomReverbDebug("snd_roomReverbDebug", "Log room reverb class changes (outdoors, alley, small room .. large hall) with the probe distances", false, false, true);
	HVar snd_underwaterPitch("snd_underwaterPitch", "Pitch offset (octaves, negative = lower) layered on every sound while fully submerged", -0.22f, -1.0f, 0.0f);

	AudioManager::AudioManager()
	{
		g_pEnv->GetResourceSystem().RegisterResourceLoader(this);
	}

	std::shared_ptr<IResource> AudioManager::LoadResourceFromFile(const fs::path& absolutePath, FileSystem* fileSystem, const ResourceLoadOptions* options)
	{
		std::shared_ptr<SoundEffect> effect = std::shared_ptr<SoundEffect>(new SoundEffect, ResourceDeleter());

		effect->_effect = std::make_shared<dx::SoundEffect>(this->_engine, absolutePath.c_str());
		effect->_instance = effect->_effect->CreateInstance(dx::SoundEffectInstance_Use3D | dx::SoundEffectInstance_ReverbUseFilters);

		_createdSounds.push_back(effect);

		return effect;
	}

	std::shared_ptr<IResource> AudioManager::LoadResourceFromMemory(const std::vector<uint8_t>& data, const fs::path& relativePath, FileSystem* fileSystem, const ResourceLoadOptions* options)
	{
		std::shared_ptr<SoundEffect> effect = std::shared_ptr<SoundEffect>(new SoundEffect, ResourceDeleter());

		effect->_wavData = std::make_unique<uint8_t[]>(data.size());
		memcpy(effect->_wavData.get(), data.data(), data.size());

		dx::WAVData wavData;

		HRESULT hr = dx::LoadWAVAudioInMemoryEx(effect->_wavData.get(), data.size(), wavData);

		if (FAILED(hr))
		{
			LOG_CRIT("Failed to load audio file from memory! 0x%X", hr);
			effect.reset();
			return nullptr;
		}		

		effect->_effect = std::make_shared<dx::SoundEffect>(this->_engine, effect->_wavData, wavData.wfx, wavData.startAudio, wavData.audioBytes);
		effect->_instance = effect->_effect->CreateInstance(dx::SoundEffectInstance_Use3D | dx::SoundEffectInstance_ReverbUseFilters);

		_createdSounds.push_back(effect);

		return effect;
	}

	void AudioManager::UnloadResource(IResource* resource)
	{
		for (auto it = _createdSounds.begin(); it != _createdSounds.end(); it++)
		{
			auto sound = it->lock();

			if (sound.get() == dynamic_cast<SoundEffect*>(resource))
			{
				_createdSounds.erase(it);
				break;
			}
		}

		SAFE_DELETE(resource);
	}

	std::vector<std::string> AudioManager::GetSupportedResourceExtensions()
	{
		return { ".wav", ".mp3" };
	}

	std::wstring AudioManager::GetResourceDirectory() const
	{
		return L"Audio";
	}

	bool AudioManager::Create()
	{
		// Environmental reverb: a submix every 3D voice sends to (level from
		// X3DAudio by distance); UpdateRoomReverb sets what it sounds like.
		dx::AUDIO_ENGINE_FLAGS flags = dx::AudioEngine_Default | dx::AudioEngine_UseMasteringLimiter | dx::AudioEngine_EnvironmentalReverb | dx::AudioEngine_ReverbUseFilters;

		

#ifdef _DEBUG
		flags |= dx::AudioEngine_Debug;
#endif
		_engine = new dx::AudioEngine(flags);
		InitRoomReverb();

		return true;
	}

	void AudioManager::Destroy()
	{
		SAFE_DELETE(_engine);
	}

	void AudioManager::Update()
	{
		// World volume fade (the game silences the world behind its front end).
		if (_worldVolume != _worldTarget)
		{
			const float dt = (g_pEnv->_timeManager != nullptr) ? std::clamp(g_pEnv->_timeManager->GetFrameTime(), 0.0f, 0.1f) : 0.016f;
			const float step = dt / 0.6f;
			_worldVolume = _worldTarget > _worldVolume ? std::min(_worldTarget, _worldVolume + step) : std::max(_worldTarget, _worldVolume - step);
			ApplyWorldVolume();
		}

		if (_engine)
		{
			if (!_engine->Update())
			{
				if (_engine->IsCriticalError())
				{
					LOG_CRIT("Audio engine critical error!");
				}
				
			}

			if (g_pEnv->_sceneManager->GetCurrentScene())
			{
				auto mainCamera = g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera();

				if (!mainCamera)
					return;

				_listener.SetPosition(mainCamera->GetEntity()->GetPosition());
				_listener.SetOrientation(mainCamera->GetEntity()->GetComponent<Transform>()->GetForward(), math::Vector3::Up);

				UpdateUnderwaterMuffle(mainCamera->GetEntity()->GetPosition() + mainCamera->GetViewOffset());
				UpdateRoomReverb(mainCamera->GetEntity()->GetPosition() + mainCamera->GetViewOffset());
				// Re-layer the pitch offset only while it is changing or active:
				// one SetPitch per playing sound per frame, and nothing at all in
				// the (overwhelmingly common) dry steady state.
				const bool relayerPitch = _underwaterBlend > 0.0f || _underwaterAppliedBlend != _underwaterBlend;

				for (auto it = _createdSounds.begin(); it != _createdSounds.end(); )
				{
					auto sp = it->lock();
					if (!sp)
					{
						it = _createdSounds.erase(it);
						continue;
					}

					if (relayerPitch && sp->Active() && sp->IsPlaying())
						sp->Active()->SetPitch(std::clamp(sp->_pitch + _underwaterPitchOffset, -1.0f, 1.0f));

					if (sp->_is3D && sp->IsPlaying())
					{
						/*if (sound->GetRadius() != 0.0f)
						{
							auto distance = std::clamp((math::Vector3(sound->_emitter.Position.x, sound->_emitter.Position.y, sound->_emitter.Position.z) - mainCamera->GetEntity()->GetPosition()).Length(), 0.0f, sound->GetRadius());

							auto attenuation = 1.0f - (distance / sound->GetRadius());

							sound->SetVolume(attenuation);
						}*/
						//sound->_emitter.SetPosition(sound->_emitter.Position);// .x, math::Vector3::Up, g_pEnv->_timeManager->_frameTime);
						sp->_instance->Apply3D(_listener, sp->_emitter);
					}

					++it;
				}

				_underwaterAppliedBlend = _underwaterBlend;
			}
		}
	}

	namespace
	{
		// Rays see static geometry only: the player's own capsule, vehicles and
		// props don't make a room.
		bool AcceptStaticOnly(Entity* e, void*)
		{
			if (e == nullptr)
				return true;   // terrain chunks and other ownerless colliders
			if (auto* rb = e->GetComponent<RigidBody>(); rb != nullptr && rb->GetIRigidBody() != nullptr)
				return rb->GetIRigidBody()->GetBodyType() == IRigidBody::BodyType::Static;
			return true;
		}

		XAUDIO2FX_REVERB_PARAMETERS LerpReverb(const XAUDIO2FX_REVERB_PARAMETERS& a, const XAUDIO2FX_REVERB_PARAMETERS& b, float t)
		{
			auto f = [t](float x, float y) { return x + (y - x) * t; };
			auto u8 = [t](BYTE x, BYTE y) { return (BYTE)std::lround((float)x + ((float)y - (float)x) * t); };
			XAUDIO2FX_REVERB_PARAMETERS r = b;
			r.WetDryMix = f(a.WetDryMix, b.WetDryMix);
			r.ReflectionsDelay = (UINT32)std::lround((float)a.ReflectionsDelay + ((float)b.ReflectionsDelay - (float)a.ReflectionsDelay) * t);
			r.ReverbDelay = u8(a.ReverbDelay, b.ReverbDelay);
			r.RearDelay = u8(a.RearDelay, b.RearDelay);
			r.SideDelay = u8(a.SideDelay, b.SideDelay);
			r.PositionLeft = u8(a.PositionLeft, b.PositionLeft);
			r.PositionRight = u8(a.PositionRight, b.PositionRight);
			r.PositionMatrixLeft = u8(a.PositionMatrixLeft, b.PositionMatrixLeft);
			r.PositionMatrixRight = u8(a.PositionMatrixRight, b.PositionMatrixRight);
			r.EarlyDiffusion = u8(a.EarlyDiffusion, b.EarlyDiffusion);
			r.LateDiffusion = u8(a.LateDiffusion, b.LateDiffusion);
			r.LowEQGain = u8(a.LowEQGain, b.LowEQGain);
			r.LowEQCutoff = u8(a.LowEQCutoff, b.LowEQCutoff);
			r.HighEQGain = u8(a.HighEQGain, b.HighEQGain);
			r.HighEQCutoff = u8(a.HighEQCutoff, b.HighEQCutoff);
			r.RoomFilterFreq = f(a.RoomFilterFreq, b.RoomFilterFreq);
			r.RoomFilterMain = f(a.RoomFilterMain, b.RoomFilterMain);
			r.RoomFilterHF = f(a.RoomFilterHF, b.RoomFilterHF);
			r.ReflectionsGain = f(a.ReflectionsGain, b.ReflectionsGain);
			r.ReverbGain = f(a.ReverbGain, b.ReverbGain);
			r.DecayTime = std::max(0.1f, f(a.DecayTime, b.DecayTime));
			r.Density = f(a.Density, b.Density);
			r.RoomSize = std::max(1.0f, f(a.RoomSize, b.RoomSize));
			r.DisableLateField = b.DisableLateField;
			return r;
		}

		const char* kRoomClassNames[] = { "outdoors", "alley", "small room", "medium room", "large room", "medium hall", "large hall" };
	}

	void AudioManager::InitRoomReverb()
	{
		if (_engine == nullptr || _engine->GetReverbVoice() == nullptr)
			return;
		const XAUDIO2FX_REVERB_I3DL2_PARAMETERS presets[kRoomClasses] = {
			XAUDIO2FX_I3DL2_PRESET_CITY,          // outdoors: wet gains forced silent below
			XAUDIO2FX_I3DL2_PRESET_ALLEY,
			XAUDIO2FX_I3DL2_PRESET_SMALLROOM,
			XAUDIO2FX_I3DL2_PRESET_MEDIUMROOM,
			XAUDIO2FX_I3DL2_PRESET_LARGEROOM,
			XAUDIO2FX_I3DL2_PRESET_MEDIUMHALL,
			XAUDIO2FX_I3DL2_PRESET_LARGEHALL,
		};
		for (int32_t i = 0; i < kRoomClasses; ++i)
			ReverbConvertI3DL2ToNative(&presets[i], &_roomPresets[i]);
		// Outdoors: the effect stays ENABLED (disabling it passes every 3D send
		// through dry, i.e. louder) but its wet output is silent.
		_roomPresets[0].ReflectionsGain = -100.0f;
		_roomPresets[0].ReverbGain = -100.0f;
		// An alley is a hint of slap-back, not a cave.
		_roomPresets[1].ReverbGain -= 6.0f;
		_roomCurrent = _roomPresets[0];
		_roomTarget = 0;
		_engine->SetReverb(&_roomCurrent);
		_roomReverbReady = true;
	}

	void AudioManager::UpdateRoomReverb(const math::Vector3& listenerPosition)
	{
		if (!_roomReverbReady || _engine == nullptr)
			return;
		const float dt = (g_pEnv->_timeManager != nullptr) ? std::clamp(g_pEnv->_timeManager->GetFrameTime(), 0.0f, 0.1f) : 0.016f;

		// Probe 4x a second: up, and 8 directions around at ear height.
		if ((_roomProbeTimer -= dt) <= 0.0f && g_pEnv->_physicsSystem != nullptr)
		{
			_roomProbeTimer = 0.25f;
			int32_t cls = 0;
			if (snd_roomReverb._val.b && _worldTarget > 0.0f)
			{
				auto* phys = g_pEnv->_physicsSystem;
				RaySceneFilter filter;
				filter.acceptEntity = &AcceptStaticOnly;
				constexpr float kReach = 40.0f;
				RayHit hit;
				const bool roof = phys->RayCastSceneFiltered(listenerPosition, math::Vector3(0.0f, 1.0f, 0.0f), kReach, &hit, filter) != 0;
				const float height = roof ? hit.distance : kReach;
				int32_t near10 = 0, near25 = 0;
				float sum = 0.0f;
				for (int32_t i = 0; i < 8; ++i)
				{
					const float a = (float)i * 0.785398f;
					const math::Vector3 dir(std::cos(a), 0.0f, std::sin(a));
					const float d = phys->RayCastSceneFiltered(listenerPosition, dir, kReach, &hit, filter) != 0 ? hit.distance : kReach;
					sum += d;
					near10 += d < 10.0f ? 1 : 0;
					near25 += d < 25.0f ? 1 : 0;
				}
				const float avg = sum / 8.0f;
				if (roof && height < 30.0f && near25 >= 5)
				{
					// Enclosed: size from the mean wall distance, a tall ceiling bumps it up.
					cls = avg < 2.2f ? 2 : avg < 4.0f ? 3 : avg < 7.0f ? 4 : avg < 12.0f ? 5 : 6;
					if (height > 8.0f && cls < 6)
						++cls;
				}
				else if (!roof && near10 >= 4)
					cls = 1;   // walls close on several sides, open sky: alley / courtyard
				if (snd_roomReverbDebug._val.b && cls != _roomCandidate)
				{
					LOG_INFO("Room reverb probe: %s, walls %.1f m, roof %.1f m, near %d/%d",
						kRoomClassNames[cls], avg, roof ? height : -1.0f, near10, near25);
				}
			}
			// Two agreeing probes (~0.5 s) before switching: no flutter in doorways.
			if (cls == _roomCandidate)
				++_roomCandidateHits;
			else
			{
				_roomCandidate = cls;
				_roomCandidateHits = 1;
			}
			if (_roomCandidateHits >= 2 && _roomTarget != _roomCandidate)
			{
				_roomTarget = _roomCandidate;
				if (snd_roomReverbDebug._val.b)
				{
					LOG_INFO("Room reverb: -> %s", kRoomClassNames[_roomTarget]);
				}
			}
		}

		// Blend the parameters (~0.4 s) while they differ.
		const XAUDIO2FX_REVERB_PARAMETERS& target = _roomPresets[_roomTarget];
		if (std::memcmp(&_roomCurrent, &target, sizeof(target)) != 0)
		{
			const float t = 1.0f - std::exp(-8.0f * dt);
			XAUDIO2FX_REVERB_PARAMETERS next = LerpReverb(_roomCurrent, target, t);
			if (std::fabs(next.ReverbGain - target.ReverbGain) < 0.05f && std::fabs(next.ReflectionsGain - target.ReflectionsGain) < 0.05f &&
				std::fabs(next.DecayTime - target.DecayTime) < 0.005f)
				next = target;
			_roomCurrent = next;
			_engine->SetReverb(&_roomCurrent);
		}
	}

	void AudioManager::UpdateUnderwaterMuffle(const math::Vector3& listenerPosition)
	{
		auto scene = g_pEnv->_sceneManager->GetCurrentScene();

		float target = 0.0f;
		if (snd_underwater._val.b && scene != nullptr && scene->HasOcean())
		{
			// Ramp over the top 25 cm so ears-at-the-waterline is a partial
			// muffle, not a switch.
			target = std::clamp(scene->GetViewDepthBelowWater(listenerPosition) / 0.25f, 0.0f, 1.0f);
		}

		const float dt = (g_pEnv->_timeManager != nullptr) ? std::clamp(g_pEnv->_timeManager->GetFrameTime(), 0.0f, 0.1f) : 0.0f;
		const float alpha = 1.0f - std::exp(-9.0f * dt); // ~0.25 s to settle
		_underwaterBlend += (target - _underwaterBlend) * alpha;
		if (std::abs(target - _underwaterBlend) < 0.002f)
			_underwaterBlend = target;

		_underwaterPitchOffset = snd_underwaterPitch._val.f32 * _underwaterBlend;

		// Player-facing master volume (game options menu) on top of the muffle.
		// File-static tracker so the class layout (and Game.dll ABI) is unchanged.
		static float s_appliedMaster = -1.0f;
		const float master = std::clamp(snd_masterVolume._val.f32, 0.0f, 1.0f);
		if (_engine != nullptr && (_underwaterBlend != _underwaterAppliedBlend || master != s_appliedMaster))
		{
			_engine->SetMasterVolume(master * (1.0f + (snd_underwaterVolume._val.f32 - 1.0f) * _underwaterBlend));
			s_appliedMaster = master;
		}
	}

	void AudioManager::Play(const std::shared_ptr<SoundEffect>& effect)
	{
		// Null-safe like the positional overloads: game code plays event
		// sounds from serialized slots that may legitimately be unset (or
		// whose resource failed to load), and a null here was a hard crash
		// on the first job-seed of the Whereabouts project.
		if (!effect || !effect->_instance)
			return;
		//effect->_effect->Play(effect->_volume, 0.0f, 0.0f);
		auto* inst = Prepare2D(effect);
		inst->SetVolume(effect->_volume);
		inst->Play(false);
	}

	void AudioManager::Loop(const std::shared_ptr<SoundEffect>& effect)
	{
		if (!effect || !effect->_instance)
			return;
		MarkWorldSound(effect);
		auto* inst = Prepare2D(effect);
		inst->SetVolume(effect->_volume * _worldVolume);
		inst->Play(true);
	}

	void AudioManager::Play(const std::shared_ptr<SoundEffect>& effect, const math::Vector3& position)
	{
		if (!effect)
			return;

		auto mainCamera = g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera();
		
		effect->_emitter.SetPosition(position);

		//if (effect->_instance->GetState() == dx::SoundState::PLAYING)
		//	effect->_effect+

		effect->_is3D = true;
		MarkWorldSound(effect);
		if (effect->_instance2D)
			effect->_instance2D->Stop(true);
		
		effect->_instance->Stop(true);
		effect->_instance->SetVolume(effect->_volume * _worldVolume);
		effect->_instance->Play(false);
		effect->_instance->Apply3D(_listener, effect->_emitter);
	}

	void AudioManager::Loop(const std::shared_ptr<SoundEffect>& effect, const math::Vector3& position)
	{
		if (!effect)
			return;

		auto mainCamera = g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera();

		effect->_is3D = true;
		MarkWorldSound(effect);
		if (effect->_instance2D)
			effect->_instance2D->Stop(true);

		effect->_emitter.SetPosition(position);
		//effect->_emitter.ChannelCount = effect->_effect->GetFormat()->nChannels;

		effect->_instance->Stop(true);
		effect->_instance->SetVolume(effect->_volume * _worldVolume);
		effect->_instance->Play(true);
		effect->_instance->Apply3D(_listener, effect->_emitter);
	}

	void AudioManager::Stop(const std::shared_ptr<SoundEffect>& effect)
	{
		if (!effect || !effect->_instance)
			return;
		effect->_instance->Stop(true);
		if (effect->_instance2D)
			effect->_instance2D->Stop(true);
	}

	dx::SoundEffectInstance* AudioManager::Prepare2D(const std::shared_ptr<SoundEffect>& effect)
	{
		// Its own plain (non-3D) voice: no reverb send, centred, unattenuated.
		effect->_is3D = false;
		if (!effect->_instance2D && effect->_effect)
			effect->_instance2D = effect->_effect->CreateInstance(dx::SoundEffectInstance_Default);
		effect->_instance->Stop(true);   // a 3D play of the same sound still running
		auto* inst = effect->Active();
		inst->Stop(true);
		inst->SetPitch(std::clamp(effect->_pitch + _underwaterPitchOffset, -1.0f, 1.0f));
		return inst;
	}

	void AudioManager::RegisterPlaybackInstance(const std::shared_ptr<SoundEffect>& effect)
	{
		if (!effect) return;
		// Dedup against existing weak refs - the same shared_ptr being
		// registered twice would just get Apply3D'd twice per frame for
		// no benefit. Cheap linear scan; the vector is short.
		for (const auto& existing : _createdSounds)
		{
			if (existing.lock() == effect)
				return;
		}
		_createdSounds.push_back(effect);
	}

	void AudioManager::MarkWorldSound(const std::shared_ptr<SoundEffect>& effect)
	{
		effect->_worldSound = true;
		if (!effect->_inWorldList)
		{
			effect->_inWorldList = true;
			_worldSounds.push_back(effect);
		}
	}

	void AudioManager::SetWorldVolume(float target, bool immediate)
	{
		_worldTarget = std::clamp(target, 0.0f, 1.0f);
		if (immediate && _worldVolume != _worldTarget)
		{
			_worldVolume = _worldTarget;
			ApplyWorldVolume();
		}
	}

	void AudioManager::ApplyWorldVolume()
	{
		for (auto it = _worldSounds.begin(); it != _worldSounds.end(); )
		{
			auto sp = it->lock();
			if (!sp)
			{
				it = _worldSounds.erase(it);
				continue;
			}
			if (auto* inst = sp->Active())
				inst->SetVolume(sp->_volume * _worldVolume);
			++it;
		}
	}

	void AudioManager::SetReverb(dx::AUDIO_ENGINE_REVERB reverb)
	{
		_engine->SetReverb(reverb);
	}
}
