
#pragma once

#include "../Required.hpp"
#include <Audio.h>
#include <deque>

struct IMFSourceReader;

namespace HexEngine
{
	// A long compressed track (MP3, AAC/M4A, WMA - whatever Windows Media
	// Foundation decodes) streamed through a DirectXTK DynamicSoundEffectInstance.
	// SoundEffect decodes a whole WAV into memory, which is fine for one-shots but
	// ~30 MB per 3-minute stereo track; this keeps only the compressed bytes and
	// ~1 s of decoded PCM. Non-positional (2D) - for music and other beds.
	//
	// The OWNER pumps it: call Update() every frame (it decodes and queues more
	// audio when the voice runs low). Not thread-safe; use from the game thread.
	class HEX_API MusicStream
	{
	public:
		// Path is anything ResourceSystem::ReadFileData accepts ("GameData.Music/x.mp3"),
		// so it works from loose files and from mounted packages alike.
		// Returns null (and logs) when the file is missing or cannot be decoded.
		static std::shared_ptr<MusicStream> Open(const fs::path& path);

		~MusicStream();
		MusicStream(const MusicStream&) = delete;
		MusicStream& operator=(const MusicStream&) = delete;

		void Play();
		void Stop();
		void Update();

		// Linear gain (1 = unity). Applied on the voice, on top of the master volume.
		void SetVolume(float volume);
		float GetVolume() const { return _volume; }

		bool IsPlaying() const { return _playing; }
		// Decoder hit the end AND the voice has drained every queued buffer.
		bool IsFinished() const { return _finished; }
		// Seconds of audio decoded and handed to the voice so far (approximate
		// play position, ~1 s ahead of what is audible).
		float GetDecodedSeconds() const;
		// Track length from the container, 0 when unknown.
		float GetDurationSeconds() const { return _durationSeconds; }
		const fs::path& GetPath() const { return _path; }

	private:
		MusicStream() = default;
		bool Init(const fs::path& path);
		bool DecodeChunk(std::vector<uint8_t>& out);

		fs::path _path;
		IMFSourceReader* _reader = nullptr;
		std::unique_ptr<dx::DynamicSoundEffectInstance> _voice;
		std::deque<std::vector<uint8_t>> _queued;   // submitted, possibly still playing
		std::vector<uint8_t> _carry;                // decoded bytes not yet submitted
		uint32_t _sampleRate = 0;
		uint32_t _channels = 0;
		uint32_t _blockAlign = 0;
		uint64_t _submittedBytes = 0;
		float _durationSeconds = 0.0f;
		float _volume = 1.0f;
		bool _eof = false;
		bool _playing = false;
		bool _finished = false;
	};
}
