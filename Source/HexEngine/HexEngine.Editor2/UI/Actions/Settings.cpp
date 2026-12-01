
#include "Settings.hpp"
#include "../../Editor.hpp"
#include "../EditorUI.hpp"
#include <algorithm>
#include <cctype>
#include <shlobj.h>

namespace HexEditor
{
	namespace
	{
		using HexEngine::Point;
		using HexEngine::Style;
		namespace Palette = HexEngine::Palette;

		struct AtmospherePresetValues
		{
			float anisotropicIntensity;
			float density;
			float rayleighStrength;
			float mieStrength;
			float ambientSkyStrength;
			float sunHazeStrength;
			float sunsetWarmStrength;
			float sunsetCoolStrength;
			float sunsetGlowStrength;
		};

		static HexEngine::HVar* FindNamedHVar(const char* name)
		{
			return HexEngine::g_pEnv ? HexEngine::g_pEnv->_commandManager->FindHVar(name) : nullptr;
		}

		static void SetNamedHVarFloat(const char* name, float value)
		{
			if (HexEngine::HVar* var = FindNamedHVar(name))
			{
				var->_val.f32 = value;
				var->Clamp();
			}
		}

		static int32_t GetNamedHVarInt(const char* name, int32_t fallback = 0)
		{
			if (HexEngine::HVar* var = FindNamedHVar(name))
				return var->_val.i32;
			return fallback;
		}

		static void SetNamedHVarInt(const char* name, int32_t value)
		{
			if (HexEngine::HVar* var = FindNamedHVar(name))
			{
				var->_val.i32 = value;
				var->Clamp();
			}
		}

		static void ApplyAtmospherePreset(int32_t presetIndex)
		{
			static const AtmospherePresetValues presets[] =
			{
				{ 0.38f, 0.11f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 1.00f }, // Custom / current defaults
				{ 0.30f, 0.085f, 0.78f, 0.50f, 0.72f, 0.62f, 1.18f, 1.10f, 1.08f }, // Crisp Alpine
				{ 0.34f, 0.105f, 0.70f, 0.72f, 0.88f, 0.78f, 1.35f, 1.22f, 1.18f }, // Warm Plains
				{ 0.26f, 0.070f, 0.62f, 0.38f, 0.60f, 0.48f, 1.10f, 1.30f, 1.12f }, // High Altitude Clear
				{ 0.33f, 0.095f, 0.74f, 0.64f, 0.78f, 0.86f, 1.55f, 1.38f, 1.35f }, // Golden Hour
			};

			const int32_t clampedPreset = std::clamp(presetIndex, 0, 4);
			SetNamedHVarInt("env_atmospherePreset", clampedPreset);

			const AtmospherePresetValues& preset = presets[clampedPreset];
			SetNamedHVarFloat("env_anisotropicIntensity", preset.anisotropicIntensity);
			SetNamedHVarFloat("env_density", preset.density);
			SetNamedHVarFloat("env_rayleighStrength", preset.rayleighStrength);
			SetNamedHVarFloat("env_mieStrength", preset.mieStrength);
			SetNamedHVarFloat("env_ambientSkyStrength", preset.ambientSkyStrength);
			SetNamedHVarFloat("env_sunHazeStrength", preset.sunHazeStrength);
			SetNamedHVarFloat("env_sunsetWarmStrength", preset.sunsetWarmStrength);
			SetNamedHVarFloat("env_sunsetCoolStrength", preset.sunsetCoolStrength);
			SetNamedHVarFloat("env_sunsetGlowStrength", preset.sunsetGlowStrength);
		}

		// ASCII widen - cvar names/descriptions are plain ASCII by convention.
		static std::wstring Widen(const std::string& text)
		{
			return std::wstring(text.begin(), text.end());
		}

		static std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
			return text;
		}

		// ------------------------------------------------------------------
		// Small dimmed multi-line text element for the HVar description that
		// sits under each control row. Word-wraps to its width at construction
		// (the wrapped height must be known before Element's ctor runs, since
		// ComponentWidget snapshots the child height in OnAddChild).
		// ------------------------------------------------------------------
		class HVarDescription : public HexEngine::Element
		{
		public:
			static constexpr int32_t kFontSize = (int32_t)HexEngine::Style::FontSize::Titchy;
			static constexpr int32_t kLineHeight = 14;

			static std::vector<std::wstring> WrapLines(int32_t width, const std::wstring& text)
			{
				std::vector<std::wstring> lines;
				auto* renderer = HexEngine::g_pEnv->GetUIManager().GetRenderer();
				auto* font = renderer != nullptr ? renderer->_style.font.get() : nullptr;
				if (font == nullptr || text.empty())
					return lines;

				std::wstring current;
				std::wstring word;
				const auto flushWord = [&]()
				{
					if (word.empty())
						return;
					std::wstring candidate = current.empty() ? word : current + L" " + word;
					int32_t w = 0, h = 0;
					font->MeasureText(kFontSize, candidate, w, h);
					if (w > width && !current.empty())
					{
						lines.push_back(current);
						current = word;
					}
					else
					{
						current = candidate;
					}
					word.clear();
				};

				for (wchar_t c : text)
				{
					if (c == L' ' || c == L'\n')
					{
						flushWord();
						if (c == L'\n' && !current.empty())
						{
							lines.push_back(current);
							current.clear();
						}
					}
					else
					{
						word += c;
					}
				}
				flushWord();
				if (!current.empty())
					lines.push_back(current);
				return lines;
			}

			static int32_t MeasureHeight(int32_t width, const std::wstring& text)
			{
				const size_t lineCount = WrapLines(width, text).size();
				return (int32_t)lineCount * kLineHeight;
			}

			HVarDescription(Element* parent, const HexEngine::Point& position, int32_t width, const std::wstring& text) :
				Element(parent, position, HexEngine::Point(width, std::max(kLineHeight, MeasureHeight(width, text)))),
				_lines(WrapLines(width, text))
			{
				// Descriptions are informational - never eat clicks meant for
				// the controls around them.
				EnableInput(false);
			}

			virtual void Render(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h) override
			{
				const auto pos = GetAbsolutePosition();
				const math::Color& base = renderer->_style.text_regular;
				const math::Color dim(base.x, base.y, base.z, base.w * 0.55f);
				for (size_t i = 0; i < _lines.size(); ++i)
				{
					renderer->PrintText(
						renderer->_style.font.get(),
						(uint8_t)kFontSize,
						pos.x, pos.y + (int32_t)i * kLineHeight,
						dim,
						HexEngine::FontAlign::None,
						_lines[i]);
				}
			}

		private:
			std::vector<std::wstring> _lines;
		};

		// ------------------------------------------------------------------
		// Categories, in sidebar order. A non-null group starts a new sidebar
		// section headed by that name.
		// ------------------------------------------------------------------
		enum Category : size_t
		{
			// Rendering
			CatDisplay, CatPostFx, CatGrading, CatLighting, CatShadows, CatGi, CatReflections, CatFog,
			// World
			CatSky, CatClouds, CatWeather, CatWater, CatTerrain, CatAnimation,
			// Simulation
			CatPhysics, CatNavigation, CatAudio, CatInput, CatNetworking,
			// Tools
			CatPerf, CatDebug, CatEditor, CatMisc,
			CatCount
		};

		struct CategoryDef
		{
			const wchar_t* label;
			const wchar_t* group;
		};

		static const CategoryDef kCategories[CatCount] =
		{
			{ L"Display & Upscaling",   L"Rendering" },
			{ L"Post Processing",       nullptr },
			{ L"Colour Grading",        nullptr },
			{ L"Lighting",              nullptr },
			{ L"Shadows",               nullptr },
			{ L"Global Illumination",   nullptr },
			{ L"Reflections",           nullptr },
			{ L"Fog & Volumetrics",     nullptr },

			{ L"Sky & Atmosphere",      L"World" },
			{ L"Clouds",                nullptr },
			{ L"Weather",               nullptr },
			{ L"Water & Underwater",    nullptr },
			{ L"Terrain & Objects",     nullptr },
			{ L"Animation",             nullptr },

			{ L"Physics & Vehicles",    L"Simulation" },
			{ L"AI & Navigation",       nullptr },
			{ L"Audio",                 nullptr },
			{ L"Input & Interaction",   nullptr },
			{ L"Networking",            nullptr },

			{ L"Performance & Culling", L"Tools" },
			{ L"Debug",                 nullptr },
			{ L"Editor",                nullptr },
			{ L"Misc",                  nullptr },
		};

		// ------------------------------------------------------------------
		// Prefix -> category. Checked IN ORDER, first match wins, so specific
		// prefixes (r_sunAngularDiameter, env_volumetric) must precede broad
		// ones (r_sun, env_). Anything unmatched lands in Misc.
		// ------------------------------------------------------------------
		struct PrefixRule
		{
			const char* prefix;
			size_t category;
		};

		static const PrefixRule kRules[] =
		{
			// --- Specific families that broader prefixes would swallow ------
			{ "r_ddgi",               CatGi },
			{ "r_rt",                 CatGi },

			{ "env_volumetric",       CatFog },
			{ "r_volumetric",         CatFog },
			{ "r_fog",                CatFog },
			{ "r_froxel",             CatFog },

			{ "env_water",            CatWater },
			{ "r_ocean",              CatWater },
			{ "r_water",              CatWater },
			{ "r_caustics",           CatWater },
			{ "r_underwater",         CatWater },

			{ "r_cloud",              CatClouds },

			{ "r_gi",                 CatGi },

			{ "r_ssr",                CatReflections },
			{ "r_ibl",                CatReflections },
			{ "r_nrd",                CatReflections },
			{ "r_reflection",         CatReflections },
			{ "r_glass",              CatReflections },

			{ "r_shadow",             CatShadows },
			{ "r_penumbra",           CatShadows },
			{ "r_contactShadow",      CatShadows },
			{ "r_pointShadow",        CatShadows },
			{ "r_spotShadow",         CatShadows },
			{ "r_localShadow",        CatShadows },
			{ "r_performantShadow",   CatShadows },
			{ "r_transparentShadow",  CatShadows },
			{ "r_sunAngularDiameter", CatShadows },

			// --- Rendering --------------------------------------------------
			{ "r_hdr",                CatDisplay },
			{ "r_tonemap",            CatDisplay },
			{ "r_taa",                CatDisplay },
			{ "r_fxaa",               CatDisplay },
			{ "r_dlss",               CatDisplay },
			{ "r_fsr",                CatDisplay },
			{ "r_upscaler",           CatDisplay },
			{ "r_sharpen",            CatDisplay },
			{ "r_vsync",              CatDisplay },
			{ "r_fullscreen",         CatDisplay },
			{ "r_resolution",         CatDisplay },
			{ "r_renderer",           CatDisplay },
			{ "r_colourBlind",        CatDisplay },

			{ "r_cdl",                CatGrading },
			{ "r_grade",              CatGrading },
			{ "r_colourFilter",       CatGrading },
			{ "r_colourLut",          CatGrading },
			{ "r_colorLut",           CatGrading },
			{ "r_contrast",           CatGrading },
			{ "r_saturation",         CatGrading },
			{ "r_hue",                CatGrading },
			{ "r_whiteBalance",       CatGrading },
			{ "r_lift",               CatGrading },
			{ "r_gamma",              CatGrading },
			{ "r_gain",               CatGrading },

			{ "r_bloom",              CatPostFx },
			{ "r_motionBlur",         CatPostFx },
			{ "r_transparentVelocity", CatPostFx },
			{ "r_dof",                CatPostFx },
			{ "r_bokeh",              CatPostFx },
			{ "r_vignette",           CatPostFx },
			{ "r_chromatic",          CatPostFx },
			{ "r_filmGrain",          CatPostFx },
			{ "r_grain",              CatPostFx },
			{ "r_lens",               CatPostFx },
			{ "r_cas",                CatPostFx },
			{ "r_exposure",           CatPostFx },
			{ "r_autoExposure",       CatPostFx },

			{ "r_cluster",            CatLighting },
			{ "r_light",              CatLighting },
			{ "r_maxPointLights",     CatLighting },
			{ "r_maxSpotLights",      CatLighting },
			{ "r_physicalLightUnits", CatLighting },
			{ "r_legacyLightScale",   CatLighting },
			{ "r_emissive",           CatLighting },
			{ "r_pbr",                CatLighting },
			{ "r_sss",                CatLighting },
			{ "r_ssao",               CatLighting },
			{ "hbao_",                CatLighting },
			{ "r_ambient",            CatLighting },
			{ "r_forward",            CatLighting },
			{ "r_deferred",           CatLighting },

			// --- World ------------------------------------------------------
			{ "r_weather",            CatWeather },
			{ "r_snow",               CatWeather },
			{ "r_wet",                CatWeather },
			{ "r_puddle",             CatWeather },
			{ "r_autoPuddles",        CatWeather },
			{ "r_rain",               CatWeather },
			{ "r_drip",               CatWeather },
			{ "r_wind",               CatWeather },
			{ "r_dust",               CatWeather },
			{ "r_sand",               CatWeather },
			{ "r_shelter",            CatWeather },
			{ "r_footprint",          CatWeather },

			{ "r_terrain",            CatTerrain },
			{ "r_grass",              CatTerrain },
			{ "r_vegetation",         CatTerrain },
			{ "r_hlod",               CatTerrain },
			{ "r_lod",                CatTerrain },
			{ "r_particle",           CatTerrain },
			{ "r_decal",              CatTerrain },
			{ "r_mesh",               CatTerrain },
			{ "r_cameraViewDistance", CatTerrain },

			{ "anim_",                CatAnimation },
			{ "r_anim",               CatAnimation },
			{ "r_gpuSkinning",        CatAnimation },

			// --- Simulation -------------------------------------------------
			{ "phys_",                CatPhysics },
			{ "v_",                   CatPhysics },
			{ "r_interpolate",        CatPhysics },
			{ "cl_carrier",           CatPhysics },

			{ "nav_",                 CatNavigation },
			{ "ai_",                  CatNavigation },
			{ "city_",                CatNavigation },
			{ "cs_",                  CatNavigation },

			{ "snd_",                 CatAudio },
			{ "music_",               CatAudio },
			{ "fx_footstep",          CatAudio },

			{ "in_",                  CatInput },
			{ "m_",                   CatInput },
			{ "i_",                   CatInput },
			{ "cl_toggleSprint",      CatInput },

			{ "net_",                 CatNetworking },
			{ "sv_",                  CatNetworking },
			{ "cl_forcelag",          CatNetworking },

			// --- Tools ------------------------------------------------------
			{ "r_gpuCull",            CatPerf },
			{ "r_gpuTimings",         CatPerf },
			{ "r_profile",            CatPerf },
			{ "r_hzb",                CatPerf },
			{ "r_pvs",                CatPerf },
			{ "r_frustum",            CatPerf },
			{ "r_instance",           CatPerf },
			{ "r_batch",              CatPerf },
			{ "cl_showfps",           CatPerf },
			{ "cl_simulationRate",    CatPerf },

			{ "r_debug",              CatDebug },
			{ "r_dump",               CatDebug },
			{ "r_d3d12",              CatDebug },
			{ "r_drawNavMesh",        CatDebug },

			{ "ed_",                  CatEditor },

			// --- General atmosphere catch-alls LAST among the matchers -------
			{ "env_",                 CatSky },
			{ "r_atmosphere",         CatSky },
			{ "r_aerialPerspective",  CatSky },
			{ "r_sky",                CatSky },
			{ "r_sun",                CatSky },
			{ "r_moon",               CatSky },
			{ "r_star",               CatSky },
		};

		static size_t ClassifyHVar(const std::string& name)
		{
			for (const auto& rule : kRules)
			{
				if (name.rfind(rule.prefix, 0) == 0)
					return rule.category;
			}
			return CatMisc;
		}

		// HVars owned by bespoke controls (dropdowns with named entries) -
		// excluded from the auto rows so they don't appear twice.
		static bool IsExcludedFromAutoRows(const std::string& name)
		{
			return name == "env_atmospherePreset" || name == "r_tonemapOperator";
		}

		static bool HasEditableType(const HexEngine::HVar* var)
		{
			switch (var->GetType())
			{
			case HexEngine::HVar::Type::Bool:
			case HexEngine::HVar::Type::Float32:
			case HexEngine::HVar::Type::Int32:
			case HexEngine::HVar::Type::UInt32:
			case HexEngine::HVar::Type::Vector3:
				return true;
			default:
				return false;
			}
		}

		// --------------------------------------------------------------
		// Automatic typed row for one HVar: control labelled with the cvar
		// name, HVar description in small dimmed text underneath. Drag
		// stepping/precision derive from the registered [min, max] range.
		// --------------------------------------------------------------
		static void AddAutoRow(HexEngine::ComponentWidget* widget, int32_t cw, HexEngine::HVar* var)
		{
			const std::wstring label = Widen(var->_name);

			switch (var->GetType())
			{
			case HexEngine::HVar::Type::Bool:
			{
				new HexEngine::Checkbox(widget, widget->GetNextPos(), Point(cw, 18), label, &var->_val.b);
				break;
			}
			case HexEngine::HVar::Type::Float32:
			{
				const float range = var->_max.f32 - var->_min.f32;
				const float step = range > 0.0f ? range / 300.0f : 0.01f;
				uint32_t decimals;
				if      (step >= 1.0f)     decimals = 1;
				else if (step >= 0.1f)     decimals = 2;
				else if (step >= 0.01f)    decimals = 3;
				else if (step >= 0.001f)   decimals = 4;
				else if (step >= 0.0001f)  decimals = 5;
				else                       decimals = 6;

				new HexEngine::DragFloat(widget, widget->GetNextPos(), Point(cw, 18),
					label, &var->_val.f32, var->_min.f32, var->_max.f32, step, decimals);
				break;
			}
			case HexEngine::HVar::Type::Int32:
			{
				new HexEngine::DragInt(widget, widget->GetNextPos(), Point(cw, 18),
					label, &var->_val.i32, var->_min.i32, var->_max.i32, 1);
				break;
			}
			case HexEngine::HVar::Type::UInt32:
			{
				// The value union aliases; ranges registered on uint cvars are
				// small enough that int32 editing is safe.
				new HexEngine::DragInt(widget, widget->GetNextPos(), Point(cw, 18),
					label, &var->_val.i32, (int32_t)var->_min.ui32, (int32_t)var->_max.ui32, 1);
				break;
			}
			case HexEngine::HVar::Type::Vector3:
			{
				new HexEngine::Vector3Edit(widget, widget->GetNextPos(), Point(cw, 18),
					label, &var->_val.v3,
					[var](const math::Vector3& value)
					{
						var->_val.v3 = value;
						var->Clamp();
					});
				break;
			}
			default:
				return; // unsupported type - no row
			}

			if (!var->_description.empty())
			{
				auto rowPos = widget->GetNextPos();
				rowPos.x += 14; // indent under the control it describes
				new HVarDescription(widget, rowPos, cw - 14, Widen(var->_description));
			}
		}

		// ------------------------------------------------------------------
		// Layout
		// ------------------------------------------------------------------
		constexpr int32_t kMaxDialogWidth = 1360;
		constexpr int32_t kMaxDialogHeight = 880;
		constexpr int32_t kPad = 10;
		constexpr int32_t kSearchHeight = 26;
		constexpr int32_t kClearButtonWidth = 80;
		constexpr int32_t kSidebarWidth = 230;

		constexpr int32_t kSidebarHeaderHeight = 28;
		constexpr int32_t kSidebarRowHeight = 24;
	}

	// =========================================================================
	// Category sidebar
	// =========================================================================

	class SettingsCategoryList : public HexEngine::Element
	{
	public:
		SettingsCategoryList(Settings* owner, const Point& position, const Point& size) :
			Element(owner, position, size),
			_owner(owner)
		{}

		virtual void Render(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h) override
		{
			(void)w; (void)h;

			const Point origin = GetAbsolutePosition();
			renderer->FillQuad(origin.x, origin.y, _size.x, _size.y, Palette::Surface1);
			renderer->Frame(origin.x, origin.y, _size.x, _size.y, 1, Palette::Line);

			const std::vector<Line> lines = BuildLines();
			const int32_t contentHeight = TotalHeight(lines);
			_scrollOffset = std::clamp(_scrollOffset, 0, std::max(0, contentHeight - (_size.y - 8)));

			HexEngine::IFontResource* font = renderer->_style.font.get();
			const bool searching = _owner->IsSearching();
			const size_t selected = _owner->GetSelectedCategory();

			_hovered = kNone;
			int32_t y = origin.y + 4 - _scrollOffset;
			for (const Line& line : lines)
			{
				const int32_t lineH = line.header ? kSidebarHeaderHeight : kSidebarRowHeight;

				// Row-level clipping: only lines fully inside the panel are drawn.
				if (y >= origin.y + 2 && y + lineH <= origin.y + _size.y - 2)
				{
					if (line.header)
					{
						renderer->PrintText(font, (uint8_t)Style::FontSize::Tiny, origin.x + 12, y + lineH - 9,
							Palette::TextFaint, HexEngine::FontAlign::CentreUD, line.label);
					}
					else
					{
						const int32_t rowX = origin.x + 4;
						const int32_t rowW = _size.x - 8;
						const bool isSelected = line.category == selected;
						const bool hovered = IsMouseOverClipped(rowX, y, rowW, lineH);
						if (hovered)
							_hovered = line.category;

						if (isSelected)
						{
							renderer->FillQuad(rowX, y, rowW, lineH, Palette::Selection);
							renderer->FillQuad(rowX, y, 3, lineH, Palette::AccentBright);
						}
						else if (hovered)
						{
							renderer->FillQuad(rowX, y, rowW, lineH, Palette::Surface3);
						}

						const int32_t count = line.category == Settings::kAllMatches
							? _owner->GetTotalMatchCount()
							: _owner->GetCategoryCount(line.category);
						const bool empty = count == 0;

						const math::Color labelColour = isSelected ? Palette::TextBright
							: (searching && empty) ? Palette::TextFaint
							: Palette::TextPrimary;

						renderer->PrintText(font, (uint8_t)Style::FontSize::Small, rowX + 12, y + lineH / 2,
							labelColour, HexEngine::FontAlign::CentreUD, line.label);

						if (!(searching && empty))
						{
							renderer->PrintText(font, (uint8_t)Style::FontSize::Tiny, rowX + rowW - 10, y + lineH / 2,
								isSelected ? Palette::TextPrimary : Palette::TextMuted,
								HexEngine::FontAlign::Right | HexEngine::FontAlign::CentreUD, std::to_wstring(count));
						}
					}
				}

				y += lineH;
			}
		}

		virtual bool OnInputEvent(HexEngine::InputEvent event, HexEngine::InputData* data) override
		{
			switch (event)
			{
			case HexEngine::InputEvent::MouseDown:
				if (data->MouseDown.button == VK_LBUTTON && IsMouseOver(true))
				{
					if (_hovered != kNone)
						_owner->SelectCategory(_hovered);
					return true;
				}
				break;

			case HexEngine::InputEvent::MouseWheel:
				if (IsMouseOver(true))
				{
					_scrollOffset -= (int32_t)std::round(data->MouseWheel.delta * kSidebarRowHeight * 3);
					return true;
				}
				break;

			default:
				break;
			}
			return false;
		}

	private:
		static constexpr size_t kNone = (size_t)-2;

		struct Line
		{
			bool header = false;
			size_t category = 0;
			std::wstring label;
		};

		std::vector<Line> BuildLines() const
		{
			std::vector<Line> lines;
			if (_owner->IsSearching())
				lines.push_back({ false, Settings::kAllMatches, L"All matches" });

			for (size_t i = 0; i < CatCount; ++i)
			{
				if (kCategories[i].group != nullptr)
					lines.push_back({ true, 0, kCategories[i].group });
				lines.push_back({ false, i, kCategories[i].label });
			}
			return lines;
		}

		static int32_t TotalHeight(const std::vector<Line>& lines)
		{
			int32_t h = 0;
			for (const Line& line : lines)
				h += line.header ? kSidebarHeaderHeight : kSidebarRowHeight;
			return h;
		}

	private:
		Settings* _owner;
		size_t _hovered = kNone;
		int32_t _scrollOffset = 0;
	};

	// =========================================================================
	// Settings
	// =========================================================================

	Settings::Settings(Element* parent, const HexEngine::Point& position, const HexEngine::Point& size) :
		Dialog(parent, position, size, L"Engine Settings")
	{
	}

	Settings::~Settings()
	{
	}

	Settings* Settings::CreateSettingsDialog(Element* parent, OnCompleted onCompletedAction)
	{
		(void)onCompletedAction;

		uint32_t width, height;
		HexEngine::g_pEnv->GetScreenSize(width, height);

		// As large as fits comfortably: the dialog carries every cvar in the
		// engine, and screen real estate is what makes that browsable.
		const int32_t sizex = std::min<int32_t>(kMaxDialogWidth, (int32_t)width - 60);
		const int32_t sizey = std::min<int32_t>(kMaxDialogHeight, (int32_t)height - 60);

		const int32_t centrex = (int32_t)width >> 1;
		const int32_t centrey = (int32_t)height >> 1;

		Settings* dlg = new Settings(parent, HexEngine::Point(centrex - sizex / 2, centrey - sizey / 2), HexEngine::Point(sizex, sizey));

		dlg->BuildRows();
		dlg->BuildLayout();
		dlg->RebuildContent();
		dlg->BringToFront();

		// Ready to type straight away.
		HexEngine::g_pEnv->GetUIManager().SetInputFocus(dlg->_searchEdit);

		return dlg;
	}

	void Settings::BuildLayout()
	{
		const int32_t titleHeight = HexEngine::g_pEnv->GetUIManager().GetRenderer()->_style.win_title_height;
		const int32_t contentW = _size.x;
		const int32_t contentH = _size.y - titleHeight;

		// Search across the top.
		_searchEdit = new HexEngine::LineEdit(this, Point(kPad, kPad), Point(contentW - kPad * 3 - kClearButtonWidth, kSearchHeight), L"");
		_searchEdit->SetIcon(HexEngine::ITexture2D::Create("EngineData.Textures/UI/magnifying_glass.png"), Palette::TextMuted);
		_searchEdit->SetDoesCallbackWaitForReturn(false);
		_searchEdit->SetOnInputFn([this](HexEngine::LineEdit*, const std::wstring& text) { OnSearchChanged(text); });

		_clearSearchBtn = new HexEngine::Button(this, Point(contentW - kPad - kClearButtonWidth, kPad), Point(kClearButtonWidth, kSearchHeight), L"Clear",
			[this](HexEngine::Button*) -> bool
			{
				_searchEdit->SetValue(L"");
				OnSearchChanged(L"");
				HexEngine::g_pEnv->GetUIManager().SetInputFocus(_searchEdit);
				return true;
			});
		_clearSearchBtn->Disable();

		// Sidebar (left) + content (right).
		const int32_t bodyY = kPad + kSearchHeight + kPad;
		const int32_t bodyH = std::max(40, contentH - bodyY - kPad);

		_categoryList = new SettingsCategoryList(this, Point(kPad, bodyY), Point(kSidebarWidth, bodyH));

		_contentPos = Point(kPad + kSidebarWidth + kPad, bodyY);
		_contentSize = Point(std::max(200, contentW - kSidebarWidth - kPad * 3), bodyH);
	}

	void Settings::BuildRows()
	{
		_rows.clear();

		const auto categoryText = [](size_t category) { return Lower(ws2s(kCategories[category].label)); };

		// ---- Bespoke controls (pinned to the top of their category). ----

		// Tonemap operator dropdown (named entries for an int cvar). Keep the
		// labels in sync with TonemapOperators.shader's switch statement.
		{
			SettingRow row;
			row.category = CatDisplay;
			row.pinned = true;
			row.sortKey = "0";
			row.haystack = "tonemap operator r_tonemapoperator reinhard aces hable uncharted lottes linear agx " + categoryText(CatDisplay);
			row.build = [](HexEngine::ComponentWidget* widget, int32_t cw)
			{
				auto* tonemapDropdown = new HexEngine::DropDown(widget, widget->GetNextPos(), Point(cw, 18), L"Tonemap Operator");
				const auto setTonemapLabel = [tonemapDropdown](int32_t op)
				{
					switch (op)
					{
					case 0: tonemapDropdown->SetValue(L"Reinhard"); break;
					case 1: tonemapDropdown->SetValue(L"Reinhard Extended"); break;
					case 2: tonemapDropdown->SetValue(L"ACES (Fitted)"); break;
					case 3: tonemapDropdown->SetValue(L"Uncharted 2 / Hable"); break;
					case 4: tonemapDropdown->SetValue(L"Lottes"); break;
					case 5: tonemapDropdown->SetValue(L"Linear (debug)"); break;
					case 6: tonemapDropdown->SetValue(L"AgX"); break;
					default: tonemapDropdown->SetValue(L"ACES (Fitted)"); break;
					}
				};
				setTonemapLabel(GetNamedHVarInt("r_tonemapOperator", 2));
				const auto addTonemapItem = [&](const std::wstring& itemLabel, int32_t op)
				{
					tonemapDropdown->GetContextMenu()->AddItem(new HexEngine::ContextItem(itemLabel,
						[setTonemapLabel, op](const std::wstring&)
						{
							SetNamedHVarInt("r_tonemapOperator", op);
							setTonemapLabel(op);
						}));
				};
				addTonemapItem(L"Reinhard", 0);
				addTonemapItem(L"Reinhard Extended", 1);
				addTonemapItem(L"ACES (Fitted)", 2);
				addTonemapItem(L"Uncharted 2 / Hable", 3);
				addTonemapItem(L"Lottes", 4);
				addTonemapItem(L"Linear (debug)", 5);
				addTonemapItem(L"AgX", 6);
			};
			_rows.push_back(std::move(row));
		}

		// Atmosphere preset dropdown (writes a family of env_ cvars).
		{
			SettingRow row;
			row.category = CatSky;
			row.pinned = true;
			row.sortKey = "0";
			row.haystack = "atmosphere preset env_atmospherepreset crisp alpine warm plains high altitude clear golden hour " + categoryText(CatSky);
			row.build = [](HexEngine::ComponentWidget* widget, int32_t cw)
			{
				auto* atmospherePreset = new HexEngine::DropDown(widget, widget->GetNextPos(), Point(cw, 18), L"Atmosphere Preset");
				const auto setPresetLabel = [atmospherePreset](int32_t preset)
				{
					switch (preset)
					{
					case 1: atmospherePreset->SetValue(L"Crisp Alpine"); break;
					case 2: atmospherePreset->SetValue(L"Warm Plains"); break;
					case 3: atmospherePreset->SetValue(L"High Altitude Clear"); break;
					case 4: atmospherePreset->SetValue(L"Golden Hour"); break;
					case 0:
					default: atmospherePreset->SetValue(L"Custom"); break;
					}
				};
				setPresetLabel(GetNamedHVarInt("env_atmospherePreset", 0));
				const auto addPresetItem = [&](const std::wstring& itemLabel, int32_t preset)
				{
					atmospherePreset->GetContextMenu()->AddItem(new HexEngine::ContextItem(itemLabel,
						[setPresetLabel, preset](const std::wstring&)
						{
							if (preset == 0)
								SetNamedHVarInt("env_atmospherePreset", 0);
							else
								ApplyAtmospherePreset(preset);
							setPresetLabel(preset);
						}));
				};
				addPresetItem(L"Custom", 0);
				addPresetItem(L"Crisp Alpine", 1);
				addPresetItem(L"Warm Plains", 2);
				addPresetItem(L"High Altitude Clear", 3);
				addPresetItem(L"Golden Hour", 4);
			};
			_rows.push_back(std::move(row));
		}

		// Ocean per-scene settings (a struct on the Scene, not HVars). The
		// scene is looked up when the row is built, not captured here.
		{
			const auto addOceanRow = [&](const char* sortKey, const std::wstring& label, std::function<void(HexEngine::ComponentWidget*, int32_t)> build)
			{
				SettingRow row;
				row.category = CatWater;
				row.pinned = true;
				row.sortKey = sortKey;
				row.haystack = "ocean " + Lower(ws2s(label)) + " " + categoryText(CatWater);
				row.build = std::move(build);
				_rows.push_back(std::move(row));
			};

			const auto oceanFloat = [&](const char* sortKey, const wchar_t* label, auto member, float min, float max, float step)
			{
				addOceanRow(sortKey, label, [label, member, min, max, step](HexEngine::ComponentWidget* widget, int32_t cw)
				{
					auto scene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene();
					if (!scene)
						return;
					auto& ocean = scene->GetOcean();
					new HexEngine::DragFloat(widget, widget->GetNextPos(), Point(cw, 18), label, &(ocean.*member), min, max, step);
				});
			};

			const auto oceanColour = [&](const char* sortKey, const wchar_t* label, auto member)
			{
				addOceanRow(sortKey, label, [label, member](HexEngine::ComponentWidget* widget, int32_t cw)
				{
					auto scene = HexEngine::g_pEnv->_sceneManager->GetCurrentScene();
					if (!scene)
						return;
					auto& ocean = scene->GetOcean();
					new HexEngine::ColourPicker(widget, widget->GetNextPos(), Point(cw, 18), label, (math::Color*)&(ocean.*member).x);
				});
			};

			using OceanT = HexEngine::OceanSettings;
			oceanFloat("1", L"Fresnel Power", &OceanT::fresnelPow, 0.1f, 10.0f, 0.1f);
			oceanFloat("2", L"Shore Fade Strength", &OceanT::shoreFadeStrength, 0.1f, 50.0f, 0.1f);
			oceanFloat("3", L"Fade Factor", &OceanT::fadeFactor, 0.1f, 50.0f, 0.1f);
			oceanFloat("4", L"Reflection Strength", &OceanT::reflectionStrength, 0.1f, 1.0f, 0.01f);
			oceanFloat("5", L"Reflection Near Distance", &OceanT::reflectionNearDistance, 1.0f, 2000.0f, 1.0f);
			oceanFloat("6", L"Reflection Far Distance", &OceanT::reflectionFarDistance, 1.0f, 5000.0f, 1.0f);
			oceanColour("7", L"Deep Colour", &OceanT::deepColour);
			oceanColour("8", L"Shallow Colour", &OceanT::shallowColour);
		}

		// ---- Auto rows: the entire HVar registry. ----
		for (HexEngine::HVar* var = HexEngine::g_hvars; var != nullptr; var = var->_next)
		{
			if (IsExcludedFromAutoRows(var->_name) || !HasEditableType(var))
				continue;

			SettingRow row;
			row.category = ClassifyHVar(var->_name);
			row.sortKey = var->_name;
			row.haystack = Lower(var->_name) + " " + Lower(var->_description) + " " + categoryText(row.category);
			row.build = [var](HexEngine::ComponentWidget* widget, int32_t cw) { AddAutoRow(widget, cw, var); };
			_rows.push_back(std::move(row));
		}

		// Category order, bespoke first, then alphabetical.
		std::stable_sort(_rows.begin(), _rows.end(), [](const SettingRow& a, const SettingRow& b)
		{
			if (a.category != b.category)
				return a.category < b.category;
			if (a.pinned != b.pinned)
				return a.pinned;
			return a.sortKey < b.sortKey;
		});

		_categoryTotals.assign(CatCount, 0);
		_categoryMatches.assign(CatCount, 0);
		for (const SettingRow& row : _rows)
			++_categoryTotals[row.category];
	}

	bool Settings::RowMatches(const SettingRow& row) const
	{
		for (const std::string& term : _searchTerms)
		{
			if (row.haystack.find(term) == std::string::npos)
				return false;
		}
		return true;
	}

	void Settings::OnSearchChanged(const std::wstring& text)
	{
		const bool wasSearching = IsSearching();

		_searchText = text;
		_searchTerms.clear();
		{
			std::string current;
			for (char c : Lower(ws2s(text)))
			{
				if (c == ' ' || c == '\t')
				{
					if (!current.empty())
						_searchTerms.push_back(current);
					current.clear();
				}
				else
				{
					current.push_back(c);
				}
			}
			if (!current.empty())
				_searchTerms.push_back(current);
		}

		// A fresh search shows every match; refining keeps the chosen category.
		if (!wasSearching && IsSearching())
			_searchCategory = kAllMatches;

		_categoryMatches.assign(CatCount, 0);
		_totalMatches = 0;
		if (IsSearching())
		{
			for (const SettingRow& row : _rows)
			{
				if (RowMatches(row))
				{
					++_categoryMatches[row.category];
					++_totalMatches;
				}
			}
		}

		if (_clearSearchBtn != nullptr)
		{
			if (_searchText.empty())
				_clearSearchBtn->Disable();
			else
				_clearSearchBtn->Enable();
		}

		RebuildContent();
	}

	size_t Settings::GetSelectedCategory() const
	{
		return IsSearching() ? _searchCategory : _selectedCategory;
	}

	void Settings::SelectCategory(size_t category)
	{
		if (IsSearching())
		{
			_searchCategory = category;
		}
		else
		{
			if (category == kAllMatches || category >= CatCount)
				return;
			_selectedCategory = category;
		}

		RebuildContent();
	}

	int32_t Settings::GetCategoryCount(size_t category) const
	{
		if (category >= CatCount)
			return 0;
		return IsSearching() ? _categoryMatches[category] : _categoryTotals[category];
	}

	void Settings::RebuildContent()
	{
		if (_content != nullptr)
			_content->DeleteMe();

		_content = new HexEngine::ScrollView(this, _contentPos, _contentSize);
		HexEngine::Element* root = _content->GetContentRoot();
		const int32_t widgetW = _contentSize.x - 20;

		// One titled panel per category, stacked.
		int32_t y = 10;
		const auto buildCategory = [&](size_t category, const std::wstring& title, bool onlyMatches)
		{
			auto* widget = new HexEngine::ComponentWidget(root, Point(10, y), Point(widgetW, 10), title);
			const int32_t cw = std::max(120, widget->GetSize().x - 20);

			for (const SettingRow& row : _rows)
			{
				if (row.category != category || (onlyMatches && !RowMatches(row)))
					continue;
				row.build(widget, cw);
			}

			y += widget->GetTotalHeight() + 12;
		};

		if (!IsSearching())
		{
			buildCategory(_selectedCategory, kCategories[_selectedCategory].label, false);
			return;
		}

		for (size_t category = 0; category < CatCount; ++category)
		{
			if (_searchCategory != kAllMatches && category != _searchCategory)
				continue;
			if (_categoryMatches[category] == 0)
				continue;

			buildCategory(category, std::format(L"{}  ({})", kCategories[category].label, _categoryMatches[category]), true);
		}
	}

	bool Settings::OnInputEvent(HexEngine::InputEvent event, HexEngine::InputData* data)
	{
		// Esc in the search box clears it (a second Esc is left to the editor).
		if (event == HexEngine::InputEvent::KeyDown && data->KeyDown.key == VK_ESCAPE
			&& _searchEdit != nullptr && _searchEdit->IsInputFocus() && !_searchText.empty())
		{
			_searchEdit->SetValue(L"");
			OnSearchChanged(L"");
			return true;
		}

		return Dialog::OnInputEvent(event, data);
	}

	void Settings::PostRenderChildren(HexEngine::GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		(void)w; (void)h;

		const Point origin = GetAbsolutePosition();

		// Placeholder in the empty search box (after the magnifying glass).
		if (_searchText.empty() && _searchEdit != nullptr)
		{
			const int32_t textX = origin.x + kPad + 4 + (kSearchHeight - 3) + 4;
			renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Tiny,
				textX + 2, origin.y + kPad + kSearchHeight / 2, Palette::TextFaint, HexEngine::FontAlign::CentreUD,
				L"Search all settings by name or description");
		}

		// Nothing matched.
		const bool nothingShown = IsSearching()
			&& (_searchCategory == kAllMatches ? _totalMatches == 0 : GetCategoryCount(_searchCategory) == 0);
		if (nothingShown)
		{
			const std::wstring message = _searchCategory == kAllMatches
				? std::format(L"No settings match \"{}\"", _searchText)
				: std::format(L"No matches in {}. Pick \"All matches\" to search everywhere.", kCategories[_searchCategory].label);

			renderer->PrintText(renderer->_style.font.get(), (uint8_t)Style::FontSize::Small,
				origin.x + _contentPos.x + _contentSize.x / 2, origin.y + _contentPos.y + 60, Palette::TextMuted,
				HexEngine::FontAlign::CentreLR | HexEngine::FontAlign::CentreUD, message);
		}
	}
}
