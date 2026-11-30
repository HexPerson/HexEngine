
#include "ProjectManager.hpp"
#include "../../Editor.hpp"
#include "../EditorUI.hpp"
#include <HexEngine.Core/Entity/Component/Camera.hpp>

#include <shlobj.h>
#include <shellapi.h>
#include <commdlg.h>
#include <wincodec.h>
#include <dxgiformat.h>
#include <wrl/client.h>
#include <DirectXPackedVector.h>

#include <algorithm>
#include <ctime>
#include <mutex>
#include <thread>
#include <unordered_set>

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace HexEditor
{
	namespace
	{
		using HexEngine::Point;
		using HexEngine::Style;
		namespace Palette = HexEngine::Palette;

		// --- Layout ----------------------------------------------------------
		constexpr int32_t kMaxDialogWidth = 1180;
		constexpr int32_t kMaxDialogHeight = 740;
		constexpr int32_t kMargin = 12;
		constexpr int32_t kDetailsWidth = 340;
		constexpr int32_t kCreateHeight = 128;
		constexpr int32_t kHeaderHeight = 32;
		constexpr int32_t kDetailsPadding = 12;
		constexpr int32_t kDetailsButtonsHeight = 12 + 30 + 8 + 26 + 8 + 26 + 12;

		constexpr int32_t kGridPadding = 10;
		constexpr int32_t kCardMinWidth = 210;
		constexpr int32_t kCardGap = 12;
		constexpr int32_t kCardTextHeight = 46;
		constexpr int32_t kScrollbarWidth = 6;

		// --- Thumbnails ------------------------------------------------------
		constexpr int32_t kThumbWidth = 480;		// 16:9
		constexpr int32_t kThumbHeight = 270;
		constexpr int64_t kThumbMinIntervalSeconds = 30;	// saves can come in bursts (bridge, autosave)

		std::mutex g_projectListMutex;

		// =====================================================================
		// Projects.json
		// =====================================================================

		fs::path ProjectListPath()
		{
			return HexEngine::FileSystem::GetUserDataRoot() / L"Projects.json";
		}

		json LoadProjectListJson()
		{
			json data = json::object();

			HexEngine::DiskFile file(ProjectListPath(), std::ios::in);
			if (file.Open())
			{
				std::string contents;
				file.ReadAll(contents);
				file.Close();

				try
				{
					data = json::parse(contents);
				}
				catch (json::exception& e)
				{
					LOG_CRIT("Failed to read Projects.json: %s", e.what());
					data = json::object();
				}
			}

			if (!data.is_object())
				data = json::object();
			if (!data.contains("projects") || !data["projects"].is_array())
				data["projects"] = json::array();
			if (!data.contains("lastOpened") || !data["lastOpened"].is_object())
				data["lastOpened"] = json::object();

			return data;
		}

		void SaveProjectListJson(const json& data)
		{
			HexEngine::DiskFile file(ProjectListPath(), std::ios::out | std::ios::trunc);
			if (file.Open())
			{
				const std::string text = data.dump(2);
				file.Write((void*)text.data(), text.length());
				file.Close();
			}
		}

		// Paths are stored as UTF-8 strings.
		fs::path PathFromJson(const std::string& utf8) { return fs::path(s2ws(utf8)); }
		std::string PathToJson(const fs::path& path) { return ws2s(path.wstring()); }

		// Case-insensitive, normalised key so "D:\A\B.json" and "d:/a/b.json" match.
		std::string PathKey(const fs::path& path)
		{
			std::wstring w = path.lexically_normal().wstring();
			std::transform(w.begin(), w.end(), w.begin(), ::towlower);
			std::replace(w.begin(), w.end(), L'/', L'\\');
			return ws2s(w);
		}

		// =====================================================================
		// Time / text helpers
		// =====================================================================

		int64_t FileTimeToUnix(const FILETIME& ft)
		{
			ULARGE_INTEGER t;
			t.LowPart = ft.dwLowDateTime;
			t.HighPart = ft.dwHighDateTime;
			constexpr uint64_t kEpochDelta = 116444736000000000ULL;	// 1601 -> 1970 in 100 ns ticks
			if (t.QuadPart < kEpochDelta)
				return 0;
			return (int64_t)((t.QuadPart - kEpochDelta) / 10000000ULL);
		}

		bool GetFileTimes(const fs::path& path, int64_t& created, int64_t& modified)
		{
			WIN32_FILE_ATTRIBUTE_DATA data = {};
			if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
				return false;
			created = FileTimeToUnix(data.ftCreationTime);
			modified = FileTimeToUnix(data.ftLastWriteTime);
			return true;
		}

		std::wstring FormatDate(int64_t unixSeconds)
		{
			if (unixSeconds <= 0)
				return L"Unknown";

			const std::time_t t = (std::time_t)unixSeconds;
			std::tm local = {};
			if (localtime_s(&local, &t) != 0)
				return L"Unknown";

			wchar_t buf[64] = {};
			wcsftime(buf, std::size(buf), L"%d %b %Y", &local);
			return buf;
		}

		// "just now", "5 minutes ago", "yesterday", ... falls back to a date.
		std::wstring FormatRelative(int64_t unixSeconds)
		{
			if (unixSeconds <= 0)
				return L"unknown";

			const int64_t delta = std::max<int64_t>(0, (int64_t)std::time(nullptr) - unixSeconds);
			auto plural = [](int64_t n, const wchar_t* unit) { return std::format(L"{} {}{} ago", n, unit, n == 1 ? L"" : L"s"); };

			if (delta < 60)				return L"just now";
			if (delta < 3600)			return plural(delta / 60, L"minute");
			if (delta < 86400)			return plural(delta / 3600, L"hour");
			if (delta < 2 * 86400)		return L"yesterday";
			if (delta < 30 * 86400)		return plural(delta / 86400, L"day");
			return L"on " + FormatDate(unixSeconds);
		}

		std::wstring Capitalise(std::wstring text)
		{
			if (!text.empty())
				text[0] = (wchar_t)::towupper(text[0]);
			return text;
		}

		int32_t MeasureWidth(HexEngine::GuiRenderer* renderer, Style::FontSize size, const std::wstring& text)
		{
			int32_t w = 0, h = 0;
			if (!text.empty())
				renderer->_style.font->MeasureText((int32_t)size, text, w, h);
			return w;
		}

		// Shortens text to fit maxWidth with "...", at the end or (for paths) in the middle.
		std::wstring FitText(HexEngine::GuiRenderer* renderer, Style::FontSize size, const std::wstring& text, int32_t maxWidth, bool middle = false)
		{
			if (text.empty() || MeasureWidth(renderer, size, text) <= maxWidth)
				return text;

			if (!middle)
			{
				std::wstring s = text;
				while (s.size() > 1 && MeasureWidth(renderer, size, s + L"...") > maxWidth)
					s.pop_back();
				return s + L"...";
			}

			for (size_t keep = text.size() - 1; keep > 4; --keep)
			{
				const size_t head = keep / 2;
				const size_t tail = keep - head;
				const std::wstring s = text.substr(0, head) + L"..." + text.substr(text.size() - tail);
				if (MeasureWidth(renderer, size, s) <= maxWidth)
					return s;
			}
			return L"...";
		}

		void PrintLine(HexEngine::GuiRenderer* renderer, Style::FontSize size, int32_t x, int32_t centreY, const math::Color& colour, const std::wstring& text, uint8_t align = HexEngine::FontAlign::CentreUD)
		{
			renderer->PrintText(renderer->_style.font.get(), (uint8_t)size, x, centreY, colour, align, text);
		}

		// =====================================================================
		// Project entries
		// =====================================================================

		ProjectEntry LoadEntry(const fs::path& projectFile, const json& lastOpened)
		{
			ProjectEntry entry;
			entry.projectFile = projectFile;
			entry.name = projectFile.stem().wstring();

			if (auto it = lastOpened.find(PathKey(projectFile)); it != lastOpened.end() && it->is_number())
				entry.lastOpened = it->get<int64_t>();

			std::error_code ec;
			entry.exists = fs::is_regular_file(projectFile, ec);
			if (!entry.exists)
				return entry;

			const fs::path folder = projectFile.parent_path();

			int64_t created = 0, modified = 0;
			if (GetFileTimes(projectFile, created, modified))
			{
				entry.created = created;
				entry.lastSaved = modified;
			}

			try
			{
				std::string contents;
				HexEngine::DiskFile file(projectFile, std::ios::in);
				if (file.Open())
				{
					file.ReadAll(contents);
					file.Close();
				}

				const json project = json::parse(contents);

				if (project.contains("projectName") && project["projectName"].is_string())
				{
					const std::wstring stored = PathFromJson(project["projectName"].get<std::string>()).stem().wstring();
					if (!stored.empty())
						entry.name = stored;
				}

				if (project.contains("engineVersion") && project["engineVersion"].is_number_integer())
					entry.engineVersion = project["engineVersion"].get<int32_t>();

				if (project.contains("scenes") && project["scenes"].is_array())
				{
					for (const auto& scene : project["scenes"])
					{
						if (!scene.is_string())
							continue;

						const fs::path scenePath = PathFromJson(scene.get<std::string>());
						entry.sceneNames.push_back(scenePath.stem().wstring());

						int64_t sc = 0, sm = 0;
						if (GetFileTimes(folder / scenePath, sc, sm))
							entry.lastSaved = std::max(entry.lastSaved, sm);
					}
				}
			}
			catch (...)
			{
				// Unreadable project file: still list it, just without the extras.
			}

			entry.hasCode = fs::is_directory(folder / L"Code", ec);

			int64_t dllCreated = 0, dllModified = 0;
			if (GetFileTimes(folder / L"Build" / L"Game.dll", dllCreated, dllModified))
				entry.gameDllBuilt = dllModified;

			const fs::path thumbnail = ProjectManager::GetThumbnailPath(folder);
			if (fs::is_regular_file(thumbnail, ec))
				entry.thumbnail = HexEngine::ITexture2D::Create(thumbnail);

			return entry;
		}

		std::shared_ptr<HexEngine::ITexture2D> GetLogoTexture()
		{
			static std::shared_ptr<HexEngine::ITexture2D> logo = HexEngine::ITexture2D::Create("EngineData.Textures/UI/hex_logo.png");
			return logo;
		}

		// Thumbnail (or the logo placeholder) into a rect, with the missing overlay.
		void DrawThumbnail(HexEngine::GuiRenderer* renderer, const ProjectEntry& entry, int32_t x, int32_t y, int32_t w, int32_t h, bool showHint)
		{
			renderer->FillQuad(x, y, w, h, Palette::Surface0);

			if (entry.thumbnail)
			{
				renderer->FillTexturedQuad(entry.thumbnail.get(), x, y, w, h, math::Color(1, 1, 1, 1));
			}
			else
			{
				const int32_t logoSize = std::max(16, std::min(w, h) / 3);
				const int32_t logoY = y + h / 2 - logoSize / 2 - (showHint ? 8 : 0);
				if (auto logo = GetLogoTexture())
					renderer->FillTexturedQuad(logo.get(), x + w / 2 - logoSize / 2, logoY, logoSize, logoSize, Palette::WithAlpha(Palette::TextFaint, 0.8f));

				if (showHint)
					PrintLine(renderer, Style::FontSize::Tiny, x + w / 2, logoY + logoSize + 14, Palette::TextFaint,
						L"A screenshot is taken when you save",
						HexEngine::FontAlign::CentreLR | HexEngine::FontAlign::CentreUD);
			}

			if (!entry.exists)
			{
				renderer->FillQuad(x, y, w, h, Palette::WithAlpha(Palette::BrandAbyss, 0.65f));
				PrintLine(renderer, Style::FontSize::Small, x + w / 2, y + h / 2, Palette::Danger, L"Missing",
					HexEngine::FontAlign::CentreLR | HexEngine::FontAlign::CentreUD);
			}
		}

		// =====================================================================
		// Thumbnail capture (camera RT -> 480x270 PNG)
		// =====================================================================

		float SrgbEncode(float c)
		{
			c = std::clamp(c, 0.0f, 1.0f);
			return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
		}

		uint32_t TexelBytes(uint32_t format)
		{
			switch (format)
			{
			case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
			case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
			default: return 4;
			}
		}

		// One camera-RT texel to display RGB 0..1. 8/10-bit targets already hold
		// gamma-encoded output; float (HDR / scRGB) targets are linear with
		// 1.0 = 80 nits, so scale "paper white" down to 1.0 before encoding.
		bool DecodeTexel(uint32_t format, const uint8_t* px, float hdrScale, float rgb[3])
		{
			switch (format)
			{
			case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
				rgb[0] = px[0] / 255.0f; rgb[1] = px[1] / 255.0f; rgb[2] = px[2] / 255.0f;
				return true;
			case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
			case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8X8_TYPELESS:
				rgb[0] = px[2] / 255.0f; rgb[1] = px[1] / 255.0f; rgb[2] = px[0] / 255.0f;
				return true;
			case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
			{
				uint32_t v;
				memcpy(&v, px, 4);
				rgb[0] = (v & 1023u) / 1023.0f; rgb[1] = ((v >> 10) & 1023u) / 1023.0f; rgb[2] = ((v >> 20) & 1023u) / 1023.0f;
				return true;
			}
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
			{
				uint16_t half[3];
				memcpy(half, px, 6);
				for (int i = 0; i < 3; ++i)
					rgb[i] = SrgbEncode(DirectX::PackedVector::XMConvertHalfToFloat(half[i]) * hdrScale);
				return true;
			}
			case DXGI_FORMAT_R32G32B32A32_FLOAT:
			{
				float f[3];
				memcpy(f, px, 12);
				for (int i = 0; i < 3; ++i)
					rgb[i] = SrgbEncode(f[i] * hdrScale);
				return true;
			}
			default:
				return false;
			}
		}

		// Centre-crop to 16:9 and box-filter down to the thumbnail size, as BGR8.
		std::vector<uint8_t> MakeThumbnailBgr(const std::vector<uint8_t>& src, uint32_t format, int32_t w, int32_t h, float hdrScale)
		{
			int32_t cropW = w, cropH = h;
			if ((int64_t)w * 9 > (int64_t)h * 16)
				cropW = (int32_t)((int64_t)h * 16 / 9);
			else
				cropH = (int32_t)((int64_t)w * 9 / 16);
			const int32_t cropX = (w - cropW) / 2;
			const int32_t cropY = (h - cropH) / 2;
			const uint32_t bpp = TexelBytes(format);

			std::vector<uint8_t> bgr((size_t)kThumbWidth * kThumbHeight * 3);
			for (int32_t y = 0; y < kThumbHeight; ++y)
			{
				const int32_t y0 = cropY + (int32_t)((int64_t)y * cropH / kThumbHeight);
				const int32_t y1 = std::max(y0 + 1, cropY + (int32_t)((int64_t)(y + 1) * cropH / kThumbHeight));
				const int32_t stepY = std::max(1, (y1 - y0) / 4);

				for (int32_t x = 0; x < kThumbWidth; ++x)
				{
					const int32_t x0 = cropX + (int32_t)((int64_t)x * cropW / kThumbWidth);
					const int32_t x1 = std::max(x0 + 1, cropX + (int32_t)((int64_t)(x + 1) * cropW / kThumbWidth));
					const int32_t stepX = std::max(1, (x1 - x0) / 4);

					float acc[3] = { 0.0f, 0.0f, 0.0f };
					int32_t samples = 0;
					for (int32_t yy = y0; yy < y1 && yy < h; yy += stepY)
					{
						for (int32_t xx = x0; xx < x1 && xx < w; xx += stepX)
						{
							float c[3];
							DecodeTexel(format, src.data() + ((size_t)yy * w + xx) * bpp, hdrScale, c);
							acc[0] += c[0]; acc[1] += c[1]; acc[2] += c[2];
							++samples;
						}
					}

					uint8_t* out = bgr.data() + ((size_t)y * kThumbWidth + x) * 3;
					for (int i = 0; i < 3; ++i)
						out[2 - i] = (uint8_t)std::clamp((int)(acc[i] / std::max(1, samples) * 255.0f + 0.5f), 0, 255);
				}
			}
			return bgr;
		}

		bool WritePng(const fs::path& path, const std::vector<uint8_t>& bgr, int32_t w, int32_t h)
		{
			using Microsoft::WRL::ComPtr;

			const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			bool ok = false;
			{
				ComPtr<IWICImagingFactory> factory;
				ComPtr<IWICStream> stream;
				ComPtr<IWICBitmapEncoder> encoder;
				ComPtr<IWICBitmapFrameEncode> frame;

				if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))
					&& SUCCEEDED(factory->CreateStream(&stream))
					&& SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))
					&& SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))
					&& SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))
					&& SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr))
					&& SUCCEEDED(frame->Initialize(nullptr))
					&& SUCCEEDED(frame->SetSize((UINT)w, (UINT)h)))
				{
					WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat24bppBGR;
					ok = SUCCEEDED(frame->SetPixelFormat(&pixelFormat))
						&& pixelFormat == GUID_WICPixelFormat24bppBGR
						&& SUCCEEDED(frame->WritePixels((UINT)h, (UINT)w * 3, (UINT)bgr.size(), const_cast<BYTE*>(bgr.data())))
						&& SUCCEEDED(frame->Commit())
						&& SUCCEEDED(encoder->Commit());
				}
			}
			if (SUCCEEDED(coHr))
				CoUninitialize();
			return ok;
		}

		bool IsInside(const fs::path& child, const fs::path& parent)
		{
			const std::string c = PathKey(child);
			std::string p = PathKey(parent);
			if (!p.empty() && p.back() != '\\')
				p.push_back('\\');
			return c == PathKey(parent) || c.rfind(p, 0) == 0;
		}
	}

	// =========================================================================
	// Card grid
	// =========================================================================

	class ProjectGrid : public HexEngine::Element
	{
	public:
		ProjectGrid(ProjectManager* owner, const Point& position, const Point& size) :
			Element(owner, position, size),
			_owner(owner)
		{}

		virtual void Render(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h) override
		{
			(void)w; (void)h;

			const Point origin = GetAbsolutePosition();
			renderer->FillQuad(origin.x, origin.y, _size.x, _size.y, Palette::Surface0);
			renderer->Frame(origin.x, origin.y, _size.x, _size.y, 1, Palette::Line);

			const auto& entries = _owner->GetEntries();
			_hovered = -1;

			if (entries.empty())
			{
				const int32_t cx = origin.x + _size.x / 2;
				const int32_t cy = origin.y + _size.y / 2;
				PrintLine(renderer, Style::FontSize::Small, cx, cy - 10, Palette::TextPrimary, L"No projects yet",
					HexEngine::FontAlign::CentreLR | HexEngine::FontAlign::CentreUD);
				PrintLine(renderer, Style::FontSize::Tiny, cx, cy + 12, Palette::TextMuted, L"Create one below, or add an existing project.",
					HexEngine::FontAlign::CentreLR | HexEngine::FontAlign::CentreUD);
				return;
			}

			const Metrics m = ComputeMetrics((int32_t)entries.size());
			_firstRow = std::clamp(_firstRow, 0, std::max(0, m.rows - m.rowsVisible));

			for (int32_t row = _firstRow; row < std::min(m.rows, _firstRow + m.rowsVisible); ++row)
			{
				for (int32_t col = 0; col < m.cols; ++col)
				{
					const int32_t index = row * m.cols + col;
					if (index >= (int32_t)entries.size())
						break;

					const int32_t x = origin.x + kGridPadding + col * (m.cardW + kCardGap);
					const int32_t y = origin.y + kGridPadding + (row - _firstRow) * (m.cardH + kCardGap);
					const bool hovered = IsMouseOverClipped(x, y, m.cardW, m.cardH);
					if (hovered)
						_hovered = index;

					DrawCard(renderer, entries[(size_t)index], x, y, m, hovered, index == _owner->GetSelectedIndex());
				}
			}

			// Scroll position indicator.
			if (m.rows > m.rowsVisible)
			{
				const int32_t trackX = origin.x + _size.x - kScrollbarWidth - 3;
				const int32_t trackY = origin.y + kGridPadding;
				const int32_t trackH = _size.y - kGridPadding * 2;
				const int32_t thumbH = std::max(24, trackH * m.rowsVisible / m.rows);
				const int32_t maxFirst = std::max(1, m.rows - m.rowsVisible);
				const int32_t thumbY = trackY + (trackH - thumbH) * _firstRow / maxFirst;
				renderer->FillQuad(trackX, trackY, kScrollbarWidth, trackH, Palette::Surface1);
				renderer->FillQuad(trackX, thumbY, kScrollbarWidth, thumbH, Palette::Selection);
			}
		}

		virtual bool OnInputEvent(HexEngine::InputEvent event, HexEngine::InputData* data) override
		{
			switch (event)
			{
			case HexEngine::InputEvent::MouseWheel:
				if (IsMouseOver(true))
				{
					_firstRow = std::max(0, _firstRow - (int32_t)std::round(data->MouseWheel.delta));
					return true;
				}
				break;

			case HexEngine::InputEvent::MouseDown:
				if (data->MouseDown.button == VK_LBUTTON && IsMouseOver(true))
				{
					if (_hovered >= 0)
						_owner->SelectEntry(_hovered);
					return true;
				}
				break;

			case HexEngine::InputEvent::MouseDoubleClick:
				if (data->MouseDown.button == VK_LBUTTON && _hovered >= 0)
				{
					_owner->OpenEntry(_hovered);
					return true;
				}
				break;

			default:
				break;
			}
			return false;
		}

	private:
		struct Metrics
		{
			int32_t cols = 1, cardW = 0, cardH = 0, thumbH = 0, rows = 0, rowsVisible = 1;
		};

		Metrics ComputeMetrics(int32_t count) const
		{
			Metrics m;
			const int32_t innerW = _size.x - kGridPadding * 2 - kScrollbarWidth;
			m.cols = std::max(1, (innerW + kCardGap) / (kCardMinWidth + kCardGap));
			m.cardW = (innerW - kCardGap * (m.cols - 1)) / m.cols;
			m.thumbH = m.cardW * 9 / 16;
			m.cardH = m.thumbH + kCardTextHeight;
			m.rows = (count + m.cols - 1) / m.cols;
			m.rowsVisible = std::max(1, (_size.y - kGridPadding * 2 + kCardGap) / (m.cardH + kCardGap));
			return m;
		}

		void DrawCard(HexEngine::GuiRenderer* renderer, const ProjectEntry& entry, int32_t x, int32_t y, const Metrics& m, bool hovered, bool selected)
		{
			renderer->FillQuad(x, y, m.cardW, m.cardH, (hovered || selected) ? Palette::Surface3 : Palette::Surface1);
			DrawThumbnail(renderer, entry, x + 1, y + 1, m.cardW - 2, m.thumbH, false);

			const int32_t textX = x + 10;
			const int32_t textW = m.cardW - 20;
			const int32_t textTop = y + 1 + m.thumbH;

			PrintLine(renderer, Style::FontSize::Small, textX, textTop + 14,
				selected ? Palette::TextBright : Palette::TextPrimary,
				FitText(renderer, Style::FontSize::Small, entry.name, textW));

			std::wstring sub;
			math::Color subColour = Palette::TextMuted;
			if (!entry.exists)
			{
				sub = L"Project file not found";
				subColour = Palette::Danger;
			}
			else if (entry.lastOpened > 0)
				sub = L"Opened " + FormatRelative(entry.lastOpened);
			else if (entry.lastSaved > 0)
				sub = L"Saved " + FormatRelative(entry.lastSaved);

			if (!sub.empty())
				PrintLine(renderer, Style::FontSize::Tiny, textX, textTop + 33, subColour, FitText(renderer, Style::FontSize::Tiny, sub, textW));

			if (selected)
				renderer->Frame(x, y, m.cardW, m.cardH, 2, Palette::AccentBright);
			else
				renderer->Frame(x, y, m.cardW, m.cardH, 1, hovered ? Palette::Surface5 : Palette::Line);
		}

	private:
		ProjectManager* _owner;
		int32_t _firstRow = 0;
		int32_t _hovered = -1;
	};

	// =========================================================================
	// ProjectManager
	// =========================================================================

	ProjectManager::ProjectManager(Element* parent, const HexEngine::Point& position, const HexEngine::Point& size) :
		Dialog(parent, position, size, L"Project Manager")
	{
		LayoutChildren();
	}

	ProjectManager::~ProjectManager()
	{
		// Any confirm prompt still open must not act on a dead dialog.
		_alive.reset();
	}

	void ProjectManager::LayoutChildren()
	{
		const int32_t titleHeight = HexEngine::g_pEnv->GetUIManager().GetRenderer()->_style.win_title_height;
		const int32_t contentW = _size.x;
		const int32_t contentH = _size.y - titleHeight;

		// --- Create-new strip along the bottom --------------------------------
		const int32_t createY = contentH - kMargin - kCreateHeight;
		const int32_t groupW = contentW - kMargin * 2;
		_newProjectGroup = new HexEngine::GroupBox(this, Point(kMargin, createY), Point(groupW, kCreateHeight), L"Create new project");
		{
			const int32_t buttonW = 130;
			const int32_t fieldW = groupW - 20 - buttonW - 20;
			const int32_t buttonX = groupW - 10 - buttonW;

			_projectName = new HexEngine::LineEdit(_newProjectGroup, Point(10, 14), Point(fieldW, 26), L"Project Name");
			_projectPath = new HexEngine::LineEdit(_newProjectGroup, Point(10, 50), Point(fieldW, 26), L"Project Path");
			_namespaceName = new HexEngine::LineEdit(_newProjectGroup, Point(10, 86), Point(fieldW, 26), L"Namespace");
			_browsePathBtn = new HexEngine::Button(_newProjectGroup, Point(buttonX, 50), Point(buttonW, 26), L"Browse...", std::bind(&ProjectManager::OnBrowseFolderPath, this));
			_createProjectBtn = new HexEngine::Button(_newProjectGroup, Point(buttonX, 86), Point(buttonW, 26), L"Create", std::bind(&ProjectManager::OnCreateProject, this));
			_createProjectBtn->SetHighlightOverride(Palette::AccentStrong);

			_projectName->SetLabelMinSize(140);
			_projectPath->SetLabelMinSize(140);
			_namespaceName->SetLabelMinSize(140);
			_projectPath->EnableInput(false);
		}

		// --- Upper area: grid (left) + details (right) ------------------------
		const int32_t upperBottom = createY - kMargin - 6;	// room for the group's caption

		_detailsPos = Point(contentW - kMargin - kDetailsWidth, kMargin);
		_detailsSize = Point(kDetailsWidth, upperBottom - kMargin);

		_gridHeaderPos = Point(kMargin, kMargin);
		const int32_t gridW = _detailsPos.x - kMargin * 2;
		const int32_t gridY = kMargin + kHeaderHeight;
		_grid = new ProjectGrid(this, Point(kMargin, gridY), Point(gridW, upperBottom - gridY));

		_addExistingBtn = new HexEngine::Button(this, Point(kMargin + gridW - 140, kMargin), Point(140, 24), L"Add existing...", std::bind(&ProjectManager::OnAddExisting, this));

		// --- Details panel buttons (bottom of the panel) ----------------------
		const int32_t innerX = _detailsPos.x + kDetailsPadding;
		const int32_t innerW = _detailsSize.x - kDetailsPadding * 2;
		const int32_t halfW = (innerW - 8) / 2;
		const int32_t bottom = _detailsPos.y + _detailsSize.y - kDetailsPadding;

		_deleteBtn = new HexEngine::Button(this, Point(innerX, bottom - 26), Point(innerW, 26), L"Delete project...", std::bind(&ProjectManager::OnDeleteSelected, this));
		_explorerBtn = new HexEngine::Button(this, Point(innerX, bottom - 26 - 8 - 26), Point(halfW, 26), L"Show in Explorer", std::bind(&ProjectManager::OnShowInExplorer, this));
		_removeBtn = new HexEngine::Button(this, Point(innerX + halfW + 8, bottom - 26 - 8 - 26), Point(innerW - halfW - 8, 26), L"Remove from list", std::bind(&ProjectManager::OnRemoveSelected, this));
		_openBtn = new HexEngine::Button(this, Point(innerX, bottom - 26 - 8 - 26 - 8 - 30), Point(innerW, 30), L"Open project", std::bind(&ProjectManager::OnOpenSelected, this));
		_openBtn->SetHighlightOverride(Palette::AccentStrong);

		UpdateDetailButtons();
	}

	ProjectManager* ProjectManager::CreateProjectManagerDialog(Element* parent, OnCompleted onCompletedAction)
	{
		uint32_t width, height;
		HexEngine::g_pEnv->GetScreenSize(width, height);

		const int32_t sizex = std::min<int32_t>(kMaxDialogWidth, (int32_t)width - 40);
		const int32_t sizey = std::min<int32_t>(kMaxDialogHeight, (int32_t)height - 40);

		const int32_t centrex = (int32_t)width / 2;
		const int32_t centrey = (int32_t)height / 2;

		ProjectManager* pm = new ProjectManager(parent, HexEngine::Point(centrex - sizex / 2, centrey - sizey / 2), HexEngine::Point(sizex, sizey));

		pm->ReadProjectList();
		pm->BringToFront();
		pm->_onCompleted = onCompletedAction;

		return pm;
	}

	// -------------------------------------------------------------------------
	// Selection / opening
	// -------------------------------------------------------------------------

	const ProjectEntry* ProjectManager::GetSelectedEntry() const
	{
		if (_selected < 0 || _selected >= (int32_t)_entries.size())
			return nullptr;
		return &_entries[(size_t)_selected];
	}

	void ProjectManager::SelectEntry(int32_t index)
	{
		_selected = (index >= 0 && index < (int32_t)_entries.size()) ? index : -1;
		UpdateDetailButtons();
	}

	void ProjectManager::UpdateDetailButtons()
	{
		const ProjectEntry* entry = GetSelectedEntry();
		const bool any = entry != nullptr;
		const bool exists = any && entry->exists;

		auto show = [](HexEngine::Element* e, bool visible) { if (e) { if (visible) e->Enable(); else e->Disable(); } };
		show(_openBtn, exists);
		show(_explorerBtn, exists);
		show(_deleteBtn, exists);
		show(_removeBtn, any);
	}

	void ProjectManager::OpenEntry(int32_t index)
	{
		if (index < 0 || index >= (int32_t)_entries.size() || !_entries[(size_t)index].exists)
			return;

		const fs::path projectPath = _entries[(size_t)index].projectFile;

		if (_onCompleted)
		{
			HexEngine::LoadingDialog* loadingDlg = new HexEngine::LoadingDialog(g_pUIManager->GetRootElement(), HexEngine::Point(g_pUIManager->GetWidth() / 2 - 220, g_pUIManager->GetHeight() / 2 - 60), HexEngine::Point(440, 120), L"Loading");

			std::thread thread([](const fs::path p, HexEngine::LoadingDialog* dlg, const std::wstring namesp, OnCompleted fn)
				{
					fn(p.parent_path(), p.filename().string(), true, namesp, dlg);
				},
				projectPath, loadingDlg, _namespaceName->GetValue(), _onCompleted);
			thread.detach();
		}

		DeleteMe();
	}

	bool ProjectManager::OnOpenSelected()
	{
		OpenEntry(_selected);
		return true;
	}

	bool ProjectManager::OnShowInExplorer()
	{
		if (const ProjectEntry* entry = GetSelectedEntry(); entry != nullptr && entry->exists)
		{
			const std::wstring args = L"/select,\"" + entry->projectFile.wstring() + L"\"";
			ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
		}
		return true;
	}

	bool ProjectManager::OnRemoveSelected()
	{
		// Only forgets the entry (Add existing brings it back), so no prompt.
		if (const ProjectEntry* entry = GetSelectedEntry(); entry != nullptr)
			RemoveFromList(entry->projectFile);
		return true;
	}

	bool ProjectManager::OnDeleteSelected()
	{
		const ProjectEntry* entry = GetSelectedEntry();
		if (entry == nullptr || !entry->exists)
			return true;

		const fs::path projectFile = entry->projectFile;

		HexEngine::ConfirmDialog::Options options;
		options.confirmLabel = L"Move to Recycle Bin";
		options.destructive = true;
		options.width = 520;

		std::weak_ptr<bool> alive = _alive;
		HexEngine::ConfirmDialog::Show(
			L"Delete project",
			std::format(L"Delete \"{}\"?\n\nThe whole project folder will be moved to the Recycle Bin:\n{}\n\nYou can restore it from the Recycle Bin if you change your mind.",
				entry->name, entry->Folder().wstring()),
			options,
			[this, alive, projectFile](bool confirmed)
			{
				if (confirmed && !alive.expired())
					DeleteProjectFolder(projectFile);
			});

		return true;
	}

	void ProjectManager::DeleteProjectFolder(const fs::path& projectFile)
	{
		std::error_code ec;
		const fs::path folder = fs::weakly_canonical(projectFile.parent_path(), ec);

		// Only ever recycle something that is clearly a single project folder:
		// it still holds the project file, it isn't a drive root, and it
		// doesn't contain the engine install or the editor's own data.
		bool safe = !ec
			&& fs::is_directory(folder, ec)
			&& fs::is_regular_file(projectFile, ec)
			&& folder.has_relative_path()
			&& folder.parent_path() != folder;

		if (safe)
		{
			const fs::path exeDir = HexEngine::FileSystem::GetExecutableDirectory();
			const fs::path userData = HexEngine::FileSystem::GetUserDataRoot();
			if (IsInside(exeDir, folder) || IsInside(userData, folder))
				safe = false;
		}

		if (!safe)
		{
			LOG_CRIT("Refused to delete project folder '%S': it doesn't look like a standalone project folder.", folder.wstring().c_str());
			::MessageBoxW(nullptr,
				L"This folder can't be deleted from here: it either isn't a standalone project folder or contains the engine itself.",
				L"Delete project", MB_OK | MB_ICONWARNING | MB_TOPMOST);
			return;
		}

		// SHFileOperation wants a double-null-terminated list.
		std::wstring from = folder.wstring();
		from.push_back(L'\0');

		SHFILEOPSTRUCTW op = {};
		op.wFunc = FO_DELETE;
		op.pFrom = from.c_str();
		// ALLOWUNDO -> Recycle Bin; WANTNUKEWARNING -> Windows asks before
		// deleting permanently if the folder can't be recycled.
		op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING;

		const int result = SHFileOperationW(&op);
		if (result != 0 || op.fAnyOperationsAborted)
		{
			LOG_WARN("Moving project folder '%S' to the Recycle Bin failed or was cancelled (code %d).", folder.wstring().c_str(), result);
			ReadProjectList();
			return;
		}

		LOG_INFO("Moved project folder '%S' to the Recycle Bin.", folder.wstring().c_str());
		RemoveFromList(projectFile);
	}

	// -------------------------------------------------------------------------
	// Projects.json
	// -------------------------------------------------------------------------

	void ProjectManager::ReadProjectList()
	{
		json data;
		{
			std::lock_guard lock(g_projectListMutex);
			data = LoadProjectListJson();
		}

		const ProjectEntry* previous = GetSelectedEntry();
		const std::string previousKey = previous != nullptr ? PathKey(previous->projectFile) : std::string();

		_entries.clear();
		std::unordered_set<std::string> seen;
		for (const auto& item : data["projects"])
		{
			if (!item.is_string())
				continue;

			const fs::path projectFile = PathFromJson(item.get<std::string>());
			if (projectFile.empty() || !seen.insert(PathKey(projectFile)).second)
				continue;

			_entries.push_back(LoadEntry(projectFile, data["lastOpened"]));
		}

		// Most recently used first; never-opened projects by save time; missing last.
		std::stable_sort(_entries.begin(), _entries.end(), [](const ProjectEntry& a, const ProjectEntry& b)
		{
			if (a.exists != b.exists)
				return a.exists;
			if (a.SortTime() != b.SortTime())
				return a.SortTime() > b.SortTime();
			return a.name < b.name;
		});

		int32_t selected = _entries.empty() ? -1 : 0;
		for (size_t i = 0; i < _entries.size() && !previousKey.empty(); ++i)
		{
			if (PathKey(_entries[i].projectFile) == previousKey)
			{
				selected = (int32_t)i;
				break;
			}
		}
		SelectEntry(selected);
	}

	void ProjectManager::AddNewProjectPath(const fs::path& path)
	{
		std::lock_guard lock(g_projectListMutex);
		json data = LoadProjectListJson();

		const std::string key = PathKey(path);
		for (const auto& item : data["projects"])
		{
			if (item.is_string() && PathKey(PathFromJson(item.get<std::string>())) == key)
				return;
		}

		data["projects"].push_back(PathToJson(path));
		SaveProjectListJson(data);
	}

	void ProjectManager::RemoveFromList(const fs::path& projectFile)
	{
		{
			std::lock_guard lock(g_projectListMutex);
			json data = LoadProjectListJson();

			const std::string key = PathKey(projectFile);
			json kept = json::array();
			for (const auto& item : data["projects"])
			{
				if (item.is_string() && PathKey(PathFromJson(item.get<std::string>())) == key)
					continue;
				kept.push_back(item);
			}
			data["projects"] = kept;
			data["lastOpened"].erase(key);

			SaveProjectListJson(data);
		}

		const int32_t keepIndex = _selected;
		ReadProjectList();
		SelectEntry(std::min(keepIndex, (int32_t)_entries.size() - 1));
	}

	void ProjectManager::RecordProjectOpened(const fs::path& projectFile)
	{
		if (projectFile.empty())
			return;

		std::lock_guard lock(g_projectListMutex);
		json data = LoadProjectListJson();

		const std::string key = PathKey(projectFile);
		bool listed = false;
		for (const auto& item : data["projects"])
		{
			if (item.is_string() && PathKey(PathFromJson(item.get<std::string>())) == key)
			{
				listed = true;
				break;
			}
		}
		if (!listed)
			data["projects"].push_back(PathToJson(projectFile));

		data["lastOpened"][key] = (int64_t)std::time(nullptr);
		SaveProjectListJson(data);
	}

	// -------------------------------------------------------------------------
	// Thumbnails
	// -------------------------------------------------------------------------

	fs::path ProjectManager::GetThumbnailPath(const fs::path& projectFolder)
	{
		return projectFolder / L".hexengine" / L"thumbnail.png";
	}

	void ProjectManager::CaptureProjectThumbnail(const fs::path& projectFolder)
	{
		if (projectFolder.empty())
			return;

		static int64_t s_lastCapture = 0;
		const int64_t now = (int64_t)std::time(nullptr);
		if (now - s_lastCapture < kThumbMinIntervalSeconds)
			return;

		auto scene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene();
		if (!scene)
			return;

		HexEngine::Camera* camera = scene->GetMainCamera();
		HexEngine::ITexture2D* renderTarget = camera != nullptr ? camera->GetRenderTarget() : nullptr;
		if (renderTarget == nullptr)
			return;

		const int32_t w = renderTarget->GetWidth();
		const int32_t h = renderTarget->GetHeight();
		const uint32_t format = renderTarget->GetFormat();
		if (w < 16 || h < 16)
			return;

		auto pixels = std::make_shared<std::vector<uint8_t>>();
		renderTarget->GetPixels(*pixels);

		float probe[3];
		if (pixels->size() < (size_t)w * h * TexelBytes(format) || !DecodeTexel(format, pixels->data(), 1.0f, probe))
		{
			LOG_WARN("Project thumbnail: couldn't read the scene view (format %u, %zu bytes).", format, pixels->size());
			return;
		}

		s_lastCapture = now;

		// HDR targets hold scRGB (1.0 = 80 nits) with UI/scene white at
		// r_hdrPaperWhiteNits; bring that white back to 1.0 for the PNG.
		float hdrScale = 1.0f;
		if (auto* commands = HexEngine::g_pEnv->_commandManager; commands != nullptr)
		{
			if (auto* paperWhite = commands->FindHVar("r_hdrPaperWhiteNits"); paperWhite != nullptr && paperWhite->_val.f32 > 1.0f)
				hdrScale = 80.0f / paperWhite->_val.f32;
		}

		const fs::path outPath = GetThumbnailPath(projectFolder);

		// Downscale + encode off the main thread.
		std::thread([pixels, format, w, h, hdrScale, outPath]()
		{
			const std::vector<uint8_t> bgr = MakeThumbnailBgr(*pixels, format, w, h, hdrScale);

			std::error_code ec;
			fs::create_directories(outPath.parent_path(), ec);

			fs::path tempPath = outPath;
			tempPath += L".tmp";

			if (WritePng(tempPath, bgr, kThumbWidth, kThumbHeight)
				&& MoveFileExW(tempPath.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING))
			{
				LOG_INFO("Project thumbnail saved to '%S'", outPath.wstring().c_str());
			}
			else
			{
				fs::remove(tempPath, ec);
				LOG_WARN("Project thumbnail: writing '%S' failed", outPath.wstring().c_str());
			}
		}).detach();
	}

	// -------------------------------------------------------------------------
	// Rendering
	// -------------------------------------------------------------------------

	void ProjectManager::Render(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		Dialog::Render(renderer, w, h);

		const Point origin = GetAbsolutePosition();

		// Grid header: "Recent projects  7"
		const int32_t headerY = origin.y + _gridHeaderPos.y + 12;
		const std::wstring title = L"Recent projects";
		PrintLine(renderer, Style::FontSize::Small, origin.x + _gridHeaderPos.x, headerY, Palette::TextBright, title);
		if (!_entries.empty())
		{
			const int32_t titleW = MeasureWidth(renderer, Style::FontSize::Small, title);
			PrintLine(renderer, Style::FontSize::Tiny, origin.x + _gridHeaderPos.x + titleW + 10, headerY, Palette::TextMuted, std::to_wstring(_entries.size()));
		}

		RenderDetails(renderer);
	}

	void ProjectManager::RenderDetails(HexEngine::GuiRenderer* renderer)
	{
		const Point origin = GetAbsolutePosition();
		const int32_t x = origin.x + _detailsPos.x;
		const int32_t y = origin.y + _detailsPos.y;
		const int32_t w = _detailsSize.x;
		const int32_t h = _detailsSize.y;

		renderer->FillQuad(x, y, w, h, Palette::Surface1);
		renderer->Frame(x, y, w, h, 1, Palette::Line);

		const ProjectEntry* entry = GetSelectedEntry();
		if (entry == nullptr)
		{
			PrintLine(renderer, Style::FontSize::Small, x + w / 2, y + h / 2, Palette::TextMuted, L"Select a project",
				HexEngine::FontAlign::CentreLR | HexEngine::FontAlign::CentreUD);
			return;
		}

		const int32_t ix = x + kDetailsPadding;
		const int32_t iw = w - kDetailsPadding * 2;
		const int32_t contentBottom = y + h - kDetailsButtonsHeight;
		int32_t cy = y + kDetailsPadding;

		// Screenshot
		const int32_t thumbH = iw * 9 / 16;
		DrawThumbnail(renderer, *entry, ix, cy, iw, thumbH, entry->exists);
		renderer->Frame(ix, cy, iw, thumbH, 1, Palette::Line);
		cy += thumbH + 14;

		// Name + path
		PrintLine(renderer, Style::FontSize::Large, ix, cy + 10, Palette::TextBright, FitText(renderer, Style::FontSize::Large, entry->name, iw));
		cy += 26;
		PrintLine(renderer, Style::FontSize::Tiny, ix, cy + 8, Palette::TextMuted, FitText(renderer, Style::FontSize::Tiny, entry->Folder().wstring(), iw, true));
		cy += 22;

		renderer->FillQuad(ix, cy, iw, 1, Palette::Line);
		cy += 10;

		if (!entry->exists)
		{
			PrintLine(renderer, Style::FontSize::Small, ix, cy + 9, Palette::Danger, L"Project file not found");
			cy += 24;
			PrintLine(renderer, Style::FontSize::Tiny, ix, cy + 8, Palette::TextMuted, L"It may have been moved or deleted.");
			cy += 18;
			PrintLine(renderer, Style::FontSize::Tiny, ix, cy + 8, Palette::TextMuted, L"Remove it, or use Add existing to find it.");
			return;
		}

		constexpr int32_t kLabelWidth = 100;
		auto row = [&](const std::wstring& label, const std::wstring& value)
		{
			if (cy + 20 > contentBottom)
				return;
			PrintLine(renderer, Style::FontSize::Tiny, ix, cy + 9, Palette::TextMuted, label);
			PrintLine(renderer, Style::FontSize::Tiny, ix + kLabelWidth, cy + 9, Palette::TextPrimary,
				FitText(renderer, Style::FontSize::Tiny, value, iw - kLabelWidth));
			cy += 21;
		};

		row(L"Last opened", entry->lastOpened > 0 ? Capitalise(FormatRelative(entry->lastOpened)) : L"Not recorded yet");
		row(L"Last saved", Capitalise(FormatRelative(entry->lastSaved)));
		row(L"Created", FormatDate(entry->created));

		std::wstring scenes = L"None";
		if (!entry->sceneNames.empty())
		{
			scenes = std::to_wstring(entry->sceneNames.size()) + L"  (" + entry->sceneNames.front();
			if (entry->sceneNames.size() > 1)
				scenes += L", " + entry->sceneNames[1];
			if (entry->sceneNames.size() > 2)
				scenes += L", ...";
			scenes += L")";
		}
		row(L"Scenes", scenes);

		std::wstring code = L"None";
		if (entry->hasCode)
			code = entry->gameDllBuilt > 0 ? L"Game.dll built " + FormatRelative(entry->gameDllBuilt) : L"Not built yet";
		row(L"Game code", code);

		if (entry->engineVersion > 0)
			row(L"Format", std::format(L"Engine version {}", entry->engineVersion));
	}

	// -------------------------------------------------------------------------
	// Create new / add existing
	// -------------------------------------------------------------------------

	static int32_t CALLBACK BrowseCallbackProc(HWND hwnd, UINT uMsg, LPARAM lParam, LPARAM lpData)
	{
		if (uMsg == BFFM_INITIALIZED)
		{
			SendMessage(hwnd, BFFM_SETSELECTION, TRUE, lpData);
		}

		return 0;
	};

	bool ProjectManager::OnBrowseFolderPath()
	{
		// Start the picker somewhere a user can actually write: an installed build
		// lives in read-only Program Files, so projects must never default there.
		std::wstring initialDirectory = HexEngine::g_pEnv->GetFileSystem().GetBaseDirectory().wstring();
		if (HexEngine::FileSystem::IsInstalledBuild())
		{
			PWSTR documents = nullptr;
			if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_CREATE, nullptr, &documents)) && documents != nullptr)
				initialDirectory = documents;
			CoTaskMemFree(documents);
		}
		wchar_t baseDirectory[MAX_PATH];
		wcscpy_s(baseDirectory, initialDirectory.c_str());

		BROWSEINFO bi = { 0 };
		bi.lpszTitle = L"Browse for folder...";
		bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
		bi.lpfn = BrowseCallbackProc;
		bi.lParam = (LPARAM)baseDirectory;

		LPITEMIDLIST pidl = SHBrowseForFolder(&bi);

		std::wstring path;

		if (pidl != 0)
		{
			wchar_t tempPath[MAX_PATH];
			//get the name of the folder and put it in path
			SHGetPathFromIDList(pidl, tempPath);

			//free memory used
			IMalloc* imalloc = 0;
			if (SUCCEEDED(SHGetMalloc(&imalloc)))
			{
				imalloc->Free(pidl);
				imalloc->Release();
			}

			path = tempPath;
		}
		else
			return true;

		if (path.length() == 0)
		{
			return true;
		}

		_projectPath->SetValue(path);
		return true;
	}

	bool ProjectManager::OnAddExisting()
	{
		wchar_t fileBuffer[MAX_PATH * 4] = {};

		OPENFILENAMEW ofn = {};
		ofn.lStructSize = sizeof(ofn);
		ofn.lpstrFilter = L"Hex Engine project (*.json)\0*.json\0All files\0*.*\0";
		ofn.lpstrFile = fileBuffer;
		ofn.nMaxFile = (DWORD)std::size(fileBuffer);
		ofn.lpstrTitle = L"Add existing project";
		ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

		if (!GetOpenFileNameW(&ofn))
			return true;

		const fs::path projectFile = fileBuffer;

		// Must look like a project file, not any old .json.
		bool valid = false;
		try
		{
			std::string contents;
			HexEngine::DiskFile file(projectFile, std::ios::in);
			if (file.Open())
			{
				file.ReadAll(contents);
				file.Close();
			}
			const json project = json::parse(contents);
			valid = project.is_object() && (project.contains("scenes") || project.contains("projectName"));
		}
		catch (...)
		{
			valid = false;
		}

		if (!valid)
		{
			::MessageBoxW(nullptr, L"That file isn't a Hex Engine project file.", L"Add existing project", MB_OK | MB_ICONWARNING | MB_TOPMOST);
			return true;
		}

		AddNewProjectPath(projectFile);
		ReadProjectList();

		const std::string key = PathKey(projectFile);
		for (size_t i = 0; i < _entries.size(); ++i)
		{
			if (PathKey(_entries[i].projectFile) == key)
			{
				SelectEntry((int32_t)i);
				break;
			}
		}
		return true;
	}

	bool ProjectManager::OnCreateProject()
	{
		if (_projectPath->GetValue().length() == 0)
		{
			LOG_CRIT("Please select a valid project path before creating a project");
			return true;
		}

		if (_projectName->GetValue().length() == 0)
		{
			LOG_CRIT("Please select a valid project name before creating a project");
			return true;
		}

		fs::path projectFilePath = _projectPath->GetValue();
		fs::path projectFolder = projectFilePath;
		projectFilePath /= (_projectName->GetValue() + L".json");

#ifndef _DEBUG
		if (fs::exists(projectFilePath))
		{
			::MessageBoxW(0, L"A Hex Engine project already exists at this location, please select another folder", L"Project Creation Error", MB_TOPMOST | MB_ICONASTERISK);
			return true;
		}
#endif

		g_pEditor->CreateFileSystem(_projectPath->GetValue());

		// add the project
		AddNewProjectPath(projectFilePath);

		std::string projectName = ws2s(_projectName->GetValue());

		if (_onCompleted)
		{
			_onCompleted(projectFolder, projectName + ".json", false, _namespaceName->GetValue(), nullptr);
		}

		DeleteMe();
		return true;
	}
}
