#pragma once

#include "UpdateComponent.hpp"

namespace HexEngine
{
	class HEX_API DayNightCycleComponent : public UpdateComponent
	{
	public:
		CREATE_COMPONENT_ID(DayNightCycleComponent);
		DEFINE_COMPONENT_CTOR(DayNightCycleComponent);

		virtual void Update(float frameTime) override;
		// Restores the sun rotation / light multiplier / scene ambient the cycle
		// overwrote, captured before the first application. Removing the
		// component used to leave the sun wherever the clock had put it.
		virtual void Destroy() override;

		virtual void Serialize(json& data, JsonFile* file) override;
		virtual void Deserialize(json& data, JsonFile* file, uint32_t mask = 0) override;
		virtual bool CreateWidget(ComponentWidget* widget) override;
		float GetCurrentTimeHours() const { return _currentTimeHours; }
		float GetHoursPerDay() const { return _hoursPerDay; }
		float GetDayLengthSeconds() const { return _dayLengthSeconds; }
		float GetNightLengthSeconds() const { return _nightLengthSeconds; }

	private:
		void AdvanceTime(float frameTime);
		void ApplySunRotation();
		void ApplyAmbientLight();
		float ComputeDaylightFactor(float hour) const;
		void NormalizeTimelineSettings();

		void SetCurrentTimeHours(float value);
		void SetDayLengthSeconds(float value);
		void SetNightLengthSeconds(float value);
		void SetHoursPerDay(float value);
		void SetSunriseStartHour(float value);
		void SetDayStartHour(float value);
		void SetNightStartHour(float value);
		void SetSunsetEndHour(float value);
		void SetMinSegmentLength(float value);
		void SetSunYawDegrees(float value);

	private:
		bool _simulateCycle = true;
		float _dayLengthSeconds = 600.0f;
		float _nightLengthSeconds = 480.0f;
		float _currentTimeHours = 12.0f;
		float _hoursPerDay = 24.0f;
		float _sunriseStartHour = 5.0f;
		float _dayStartHour = 6.0f;
		float _nightStartHour = 18.0f;
		float _sunsetEndHour = 19.0f;
		float _minSegmentLength = 1.0f;
		float _sunYawDegrees = 0.0f;
		float _prevSunPitch = 0.0f;
		float _prevSunYaw = 0.0f;
		float _sunLightBoost = 1.0f;
		// Pre-cycle baseline (see Destroy).
		bool _baselineCaptured = false;
		class Scene* _baselineScene = nullptr;
		math::Quaternion _baselineSunRotation;
		float _baselineLightMultiplier = 1.0f;
		math::Vector4 _baselineAmbient;
		void CaptureBaseline();
		math::Color _dayAmbientLight = math::Color(0.14f, 0.14f, 0.145f, 1.0f);
		math::Color _nightAmbientLight = math::Color(9.0f / 255.0f, 14.0f / 255.0f, 44.0f / 255.0f, 1.0f);
		// Tilt of the sun's daily arc about its sunrise-sunset axis (a latitude
		// stand-in). 0 = the old path straight through the zenith: at noon every
		// shadow sat directly under its caster and no wall received direct sun,
		// so midday read flat and shadowless. 30 peaks the sun at 60 degrees.
		float _sunTiltDegrees = 30.0f;
		float _prevSunTilt = -1000.0f;
	};
}
