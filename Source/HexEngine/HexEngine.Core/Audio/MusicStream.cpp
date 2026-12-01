
#include "MusicStream.hpp"
#include "AudioManager.hpp"
#include "../HexEngine.hpp"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <shlwapi.h>
#include <propvarutil.h>
#include <mutex>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "propsys.lib")

namespace HexEngine
{
	namespace
	{
		constexpr float kChunkSeconds = 0.25f;   // one submitted buffer
		constexpr uint32_t kMaxQueued = 4;       // ~1 s queued on the voice

		template<typename T> void SafeRelease(T*& p)
		{
			if (p != nullptr)
			{
				p->Release();
				p = nullptr;
			}
		}

		bool EnsureMediaFoundation()
		{
			static std::once_flag once;
			static bool ok = false;
			std::call_once(once, []()
			{
				ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
				if (!ok)
					LOG_WARN("MusicStream: MFStartup failed - music is disabled");
			});
			return ok;
		}

		const wchar_t* ContentTypeFor(const fs::path& path)
		{
			std::wstring ext = path.extension().wstring();
			for (auto& c : ext)
				c = (wchar_t)towlower(c);
			if (ext == L".mp3") return L"audio/mpeg";
			if (ext == L".m4a" || ext == L".aac" || ext == L".mp4") return L"audio/mp4";
			if (ext == L".wma") return L"audio/x-ms-wma";
			if (ext == L".wav") return L"audio/wav";
			return nullptr;
		}
	}

	std::shared_ptr<MusicStream> MusicStream::Open(const fs::path& path)
	{
		std::shared_ptr<MusicStream> stream(new MusicStream());
		if (!stream->Init(path))
			return nullptr;
		return stream;
	}

	bool MusicStream::Init(const fs::path& path)
	{
		_path = path;
		if (g_pEnv == nullptr || g_pEnv->_audioManager == nullptr || g_pEnv->_audioManager->GetEngine() == nullptr)
			return false;
		if (!EnsureMediaFoundation())
			return false;

		std::vector<uint8_t> bytes;
		if (!g_pEnv->GetResourceSystem().ReadFileData(path, bytes) || bytes.empty())
		{
			LOG_WARN("MusicStream: cannot read '%S'", path.c_str());
			return false;
		}

		// IStream over a COPY of the compressed bytes; the byte stream / reader keep it alive.
		IStream* memStream = SHCreateMemStream(bytes.data(), (UINT)bytes.size());
		if (memStream == nullptr)
			return false;

		IMFByteStream* byteStream = nullptr;
		HRESULT hr = MFCreateMFByteStreamOnStream(memStream, &byteStream);
		SafeRelease(memStream);
		if (FAILED(hr))
		{
			LOG_WARN("MusicStream: MFCreateMFByteStreamOnStream failed 0x%X for '%S'", hr, path.c_str());
			return false;
		}

		// No URL to sniff, so tell the source resolver what the bytes are.
		IMFAttributes* streamAttrs = nullptr;
		if (SUCCEEDED(byteStream->QueryInterface(IID_PPV_ARGS(&streamAttrs))))
		{
			if (const wchar_t* type = ContentTypeFor(path))
				streamAttrs->SetString(MF_BYTESTREAM_CONTENT_TYPE, type);
			streamAttrs->SetString(MF_BYTESTREAM_ORIGIN_NAME, path.filename().c_str());
			SafeRelease(streamAttrs);
		}

		hr = MFCreateSourceReaderFromByteStream(byteStream, nullptr, &_reader);
		SafeRelease(byteStream);
		if (FAILED(hr))
		{
			LOG_WARN("MusicStream: no decoder for '%S' (0x%X)", path.c_str(), hr);
			return false;
		}

		_reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
		_reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);

		// Ask for 16-bit PCM at the file's own rate/channel count.
		IMFMediaType* wanted = nullptr;
		if (FAILED(MFCreateMediaType(&wanted)))
			return false;
		wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
		wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
		wanted->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
		hr = _reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, wanted);
		SafeRelease(wanted);
		if (FAILED(hr))
		{
			LOG_WARN("MusicStream: cannot decode '%S' to PCM (0x%X)", path.c_str(), hr);
			return false;
		}

		IMFMediaType* actual = nullptr;
		if (FAILED(_reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &actual)))
			return false;
		_sampleRate = MFGetAttributeUINT32(actual, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
		_channels = MFGetAttributeUINT32(actual, MF_MT_AUDIO_NUM_CHANNELS, 0);
		_blockAlign = MFGetAttributeUINT32(actual, MF_MT_AUDIO_BLOCK_ALIGNMENT, 0);
		SafeRelease(actual);
		if (_sampleRate == 0 || _channels == 0 || _channels > 2)
		{
			LOG_WARN("MusicStream: unsupported format in '%S' (%u Hz, %u ch)", path.c_str(), _sampleRate, _channels);
			return false;
		}
		if (_blockAlign == 0)
			_blockAlign = _channels * 2;

		PROPVARIANT var;
		PropVariantInit(&var);
		if (SUCCEEDED(_reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var)))
		{
			ULONGLONG duration100ns = 0;
			if (SUCCEEDED(PropVariantToUInt64(var, &duration100ns)))
				_durationSeconds = (float)((double)duration100ns / 1e7);
		}
		PropVariantClear(&var);

		try
		{
			// No buffer-needed callback: Update() pumps the queue itself.
			_voice = std::make_unique<dx::DynamicSoundEffectInstance>(g_pEnv->_audioManager->GetEngine(),
				nullptr, (int)_sampleRate, (int)_channels, 16, dx::SoundEffectInstance_Default);
		}
		catch (const std::exception& e)
		{
			LOG_WARN("MusicStream: cannot create voice for '%S': %s", path.c_str(), e.what());
			return false;
		}
		_voice->SetVolume(_volume);
		return true;
	}

	MusicStream::~MusicStream()
	{
		// The voice may still reference the queued buffers: destroy it first.
		_voice.reset();
		_queued.clear();
		SafeRelease(_reader);
	}

	bool MusicStream::DecodeChunk(std::vector<uint8_t>& out)
	{
		out.clear();
		const size_t chunkBytes = (size_t)(_sampleRate * kChunkSeconds) * _blockAlign;

		int32_t emptyReads = 0;   // success with no sample (stream ticks / gaps): don't spin forever
		while (!_eof && _carry.size() < chunkBytes)
		{
			DWORD flags = 0;
			LONGLONG timestamp = 0;
			IMFSample* sample = nullptr;
			const HRESULT hr = _reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, &timestamp, &sample);
			if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)))
			{
				if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR))
					LOG_WARN("MusicStream: decode error in '%S' (0x%X) - ending track", _path.c_str(), hr);
				_eof = true;
				SafeRelease(sample);
				break;
			}
			if (sample == nullptr)
			{
				if (++emptyReads > 64)
				{
					LOG_WARN("MusicStream: '%S' keeps returning no audio - ending track", _path.c_str());
					_eof = true;
				}
				continue;
			}
			emptyReads = 0;

			IMFMediaBuffer* buffer = nullptr;
			if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)))
			{
				BYTE* data = nullptr;
				DWORD length = 0;
				if (SUCCEEDED(buffer->Lock(&data, nullptr, &length)))
				{
					_carry.insert(_carry.end(), data, data + length);
					buffer->Unlock();
				}
				SafeRelease(buffer);
			}
			SafeRelease(sample);
		}

		size_t take = std::min(_carry.size(), chunkBytes);
		take -= take % _blockAlign;
		if (take == 0)
		{
			_carry.clear();   // a partial frame at the very end
			return false;
		}
		out.assign(_carry.begin(), _carry.begin() + take);
		_carry.erase(_carry.begin(), _carry.begin() + take);
		return true;
	}

	void MusicStream::Play()
	{
		if (!_voice || _finished)
			return;
		// DirectXTK allocates the XAudio2 voice inside Play(): queue audio only after
		// it (SubmitBuffer before the first Play dereferences a null voice).
		try
		{
			_voice->Play();
		}
		catch (const std::exception& e)
		{
			LOG_WARN("MusicStream: cannot start '%S': %s", _path.c_str(), e.what());
			_finished = true;
			return;
		}
		_playing = true;
		Update();          // queue the first second straight away
	}

	void MusicStream::Stop()
	{
		if (_voice)
			_voice->Stop(true);
		_playing = false;
	}

	void MusicStream::SetVolume(float volume)
	{
		_volume = std::clamp(volume, 0.0f, 4.0f);
		if (_voice)
			_voice->SetVolume(_volume);
	}

	float MusicStream::GetDecodedSeconds() const
	{
		if (_sampleRate == 0 || _blockAlign == 0)
			return 0.0f;
		return (float)((double)_submittedBytes / _blockAlign / _sampleRate);
	}

	void MusicStream::Update()
	{
		if (!_voice || !_playing)
			return;

		// Buffers finish in submission order: drop the ones the voice is done with.
		uint32_t pending = (uint32_t)_voice->GetPendingBufferCount();
		while (_queued.size() > pending)
			_queued.pop_front();

		while (pending < kMaxQueued)
		{
			std::vector<uint8_t> chunk;
			if (!DecodeChunk(chunk))
				break;
			try
			{
				_voice->SubmitBuffer(chunk.data(), chunk.size());
			}
			catch (const std::exception& e)
			{
				// A lost audio device or a rejected buffer ends the track, not the game.
				LOG_WARN("MusicStream: submit failed for '%S': %s - ending track", _path.c_str(), e.what());
				_eof = true;
				_carry.clear();
				break;
			}
			_submittedBytes += chunk.size();
			_queued.push_back(std::move(chunk));   // moved vectors keep their storage
			++pending;
		}

		if (_eof && _carry.empty() && pending == 0)
		{
			_finished = true;
			_playing = false;
			_voice->Stop(true);
		}
	}
}
