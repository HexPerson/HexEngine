#pragma once

#include <HexEngine.Core/HexEngine.hpp>

namespace HexEngine::Weather
{
	enum class WeatherPresetId : int32_t
	{
		Custom = 0,
		Clear,
		Overcast,
		Rain,
		HeavyRain,
		Storm,
		Thunderstorm,
		Snow,
		Blizzard,
		Hot,
		Sandstorm
	};

	enum class WeatherPrecipitationType : int32_t
	{
		None = 0,
		Rain,
		Snow,
		Sand
	};

	enum class WeatherZoneShape : int32_t
	{
		Sphere = 0,
		Box
	};

	struct WeatherSurfaceResponse
	{
		float wetness = 0.0f;
		float puddleAmount = 0.0f;
		float snowCoverage = 0.0f;
		float snowMelt = 0.0f;
		float dirtAmount = 0.0f;
		float temperatureBias = 0.0f;
	};

	struct WeatherState
	{
		WeatherPresetId presetId = WeatherPresetId::Custom;
		WeatherPrecipitationType precipitationType = WeatherPrecipitationType::None;
		WeatherSurfaceResponse surface;

		math::Vector4 ambientLight = math::Vector4(0.10f, 0.10f, 0.105f, 1.0f);
		math::Color fogColour = math::Color(HEX_RGB_TO_FLOAT3(95, 95, 95));
		math::Color sunColour = math::Color(1.0f, 0.98f, 0.94f, 1.0f);
		float sunIntensity = 1.0f;

		float zenithExponent = 4.12f;
		float anisotropicIntensity = 0.38f;
		float atmosphereDensity = 0.11f;
		float rayleighStrength = 1.0f;
		float mieStrength = 1.0f;
		float ambientSkyStrength = 1.0f;
		float sunHazeStrength = 1.0f;
		float sunsetWarmStrength = 1.0f;
		float sunsetCoolStrength = 1.0f;
		float sunsetGlowStrength = 1.0f;
		float volumetricScattering = -0.43f;
		float volumetricStrength = 1.0f;

		float fogDensity = 0.0030f;
		float fogStartDistance = 45.0f;
		float fogHeightDensity = 0.0031f;
		float fogHeightFalloff = 0.0150f;
		float fogHeightPivot = 18.0f;
		float fogSkyTintInfluence = 0.26f;

		float cloudDensity = 1.0f;
		float cloudCoverage = 0.56f;
		float cloudErosion = 0.34f;
		// r_cloudShapeScale: base shape-noise frequency (1/m). 0.000643 =
		// ~1.6 km tile, billows a few hundred metres - user-tuned 2026-11-30;
		// the old 0.00024 drew fewer, bigger, softer masses.
		float cloudShapeScale = 0.000643f;
		float cloudAmbientStrength = 0.52f;
		float cloudViewAbsorption = 0.42f;
		float cloudShadowStrength = 0.6f;
		float cloudAnimationSpeed = 1.0f;
		// RDR2 sky S4/S5: per-column type bias (0 = stratus decks, 1 =
		// towering cumulus) and the high-altitude 2D cirrus layer.
		float cloudType = 0.5f;
		float cirrusAmount = 0.3f;
		float cirrusType = 0.35f;

		math::Vector3 windDirection = math::Vector3(1.0f, 0.0f, 0.15f);
		// Halved from the original tuning - the old defaults (e.g. 34 for the
		// fallback, 58 for sandstorm) produced visibly fast-moving cloud / debris
		// motion that looked more like time-lapse than weather. Per-preset values
		// in MakePresetState are halved to match.
		float windSpeed = 17.0f;

		float precipitationIntensity = 0.0f;
		float precipitationAreaRadius = 30.0f;
		float precipitationHeight = 50.0f;

		bool enableLightning = false;
		float lightningIntervalMin = 4.0f;
		float lightningIntervalMax = 10.0f;
		float lightningDuration = 0.18f;
		float lightningIntensity = 3.0f;
		bool enableAurora = false;
		float auroraIntensity = 0.0f;
		float auroraSpeed = 0.12f;
		float auroraBanding = 1.0f;
		float auroraHeight = 0.42f;
		math::Color auroraColorA = math::Color(0.10f, 0.90f, 0.65f, 1.0f);
		math::Color auroraColorB = math::Color(0.32f, 0.38f, 1.00f, 1.0f);

		float transitionSeconds = 2.0f;
	};

	// Sky moods: day-to-day variations of a preset's look, so "Clear at 17:00"
	// isn't the same sunset every day. A mood is RELATIVE: it scales / tints
	// the preset's own values (sunset trims, aerosol haze, sun + ambient hue,
	// fog, cirrus), and each preset only rolls the moods that suit it, at a
	// reach that suits it (Clear gets the full range; Storm a subtler shift
	// that never touches its coverage, which gates the storm towers).
	enum class WeatherMoodId : int32_t
	{
		Standard = 0, // the preset exactly as authored
		Golden,       // warm, rich sunset glow
		Ember,        // hot and dusty: thick aerosol, deep red-orange low sun
		Crisp,        // cold and clean: thin haze, cooler light, pink-blue dusk
		Violet,       // pastel dusk: strong anti-sun purple, extra cirrus
		Hazy,         // milky, muted, soft sun
		Streaked,     // more cirrus streaks + a few more clouds to catch the colour
		Count
	};

	// One rolled mood plus small continuous jitter, so two days with the same
	// mood still differ a little. jitter[] is uniform in [-1, 1]:
	//   [0] sunset warmth  [1] cloud coverage  [2] cirrus amount  [3] wind heading
	struct WeatherMoodRoll
	{
		WeatherMoodId mood = WeatherMoodId::Standard;
		float jitter[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	};

	const wchar_t* GetMoodDisplayName(WeatherMoodId mood);
	// Moods this preset can roll (Standard always first). Empty for Custom.
	const std::vector<WeatherMoodId>& GetPresetMoods(WeatherPresetId presetId);
	// Applies the roll to a state built from `presetId`. strength scales the
	// mood on top of the preset's own reach (0 = no change, 1 = authored).
	void ApplyWeatherMood(WeatherState& state, WeatherPresetId presetId, const WeatherMoodRoll& roll, float strength);

	const wchar_t* GetPresetDisplayName(WeatherPresetId presetId);
	const wchar_t* GetPrecipitationDisplayName(WeatherPrecipitationType type);
	const wchar_t* GetZoneShapeDisplayName(WeatherZoneShape shape);

	WeatherState MakePresetState(WeatherPresetId presetId);
	WeatherState LerpWeatherState(const WeatherState& a, const WeatherState& b, float alpha);

	void SerializeWeatherSurface(const WeatherSurfaceResponse& surface, json& data, JsonFile* file);
	void DeserializeWeatherSurface(WeatherSurfaceResponse& surface, json& data, JsonFile* file);
	void SerializeWeatherState(const WeatherState& state, json& data, JsonFile* file);
	void DeserializeWeatherState(WeatherState& state, json& data, JsonFile* file);
}
