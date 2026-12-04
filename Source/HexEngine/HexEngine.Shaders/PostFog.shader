"InputLayout"
{
	PosTexColour
}
"VertexShaderIncludes"
{
	UICommon
}
"PixelShaderIncludes"
{
	UICommon
	ShadowUtils
	Atmosphere
	AtmospherePhysical
	// SkyViewLutParamsToUv: the fog samples the sky-view LUT directly.
	AtmosphereCommon
	// DdgiSkyOpenness: the lightning flash only tints fog under open sky.
	DDGICommon
}
"VertexShader"
{
	UIPixelInput ShaderMain(UIVertexInput input)
	{
		UIPixelInput output;

		output.position = input.position;
		output.texcoord = input.texcoord;
		output.positionSS = output.position;

		return output;
	}
}
"PixelShader"
{
	GBUFFER_RESOURCE(0, 1, 2, 3, 4);
	// Sky-view LUT (t5). The fog used to sample a dedicated full-res "base sky"
	// render target that cost a second full sky pass plus a copy every frame;
	// the LUT IS that sun-disc-free sky, sampled here in the pixel's view
	// direction with the same weather overcast tint the sky dome applies.
	Texture2D g_atmSkyViewLUT : register(t5);
	Texture2D g_depthTexture : register(t6);

	SamplerState g_textureSampler : register(s0);
	SamplerComparisonState g_cmpSampler : register(s1);
	SamplerState g_pointSampler : register(s2);

	// Same cbuffer the sky dome reads (AtmosphereLUTs::SetSkyRenderParams).
	// .w of the pad = 1 when the LUT subsystem is live; zero when nothing bound.
	cbuffer SkyRenderParams : register(b6)
	{
		float4 g_skyOvercastColour;
		float  g_skyOvercastAmount;
		float3 g_skyRenderPad; // .x = LUT available
		// HDR sky params (tail-appended; layout must match AtmosphereLUTs.cpp
		// SkyRenderParamsCB and SkySphere.shader). x = reserved (radiance
		// lever acts at LUT generation), y = sun disc diameter deg,
		// z = sun disc intensity, w = star intensity.
		float4 g_skyHdrParams;
		float4 g_skyCirrusParams; // cirrus layer (unused here; layout match)
	};

	float4 ShaderMain(UIPixelInput input) : SV_TARGET
	{
		float2 texcoord = input.texcoord;

		float2 screenPos = float2(input.position.x / (float)g_screenWidth, input.position.y / (float)g_screenHeight);

		// Sample the gbuffer
		//
		float4 pixelColour = GBUFFER_DIFFUSE.Sample(g_pointSampler, screenPos);
		float depthSample = g_depthTexture.Sample(g_pointSampler, screenPos).r;

		// don't fog over emissive pixels
		if (depthSample >= 0.999999f)
		{
			return float4(pixelColour.rgb, 1.0f);
		}

		float2 ndcXY = float2(screenPos.x * 2.0f - 1.0f, (1.0f - screenPos.y) * 2.0f - 1.0f);
		float4 clipPos = float4(ndcXY, depthSample, 1.0f);
		float4 worldPosH = mul(clipPos, g_viewProjectionMatrixInverse);
		float3 worldPos = worldPosH.xyz / max(worldPosH.w, 1e-5f);

		float fogDist = length(worldPos - g_eyePos.xyz);
		float startDistance = max(0.0f, g_atmosphere.fogStartDistance);
		float distanceDensity = max(0.0f, g_atmosphere.fogDensity);
		float heightDensity = max(0.0f, g_atmosphere.fogHeightDensity);
		float heightFalloff = max(0.0001f, g_atmosphere.fogHeightFalloff);
		float heightPivot = g_atmosphere.fogHeightPivot;
		float skyTintInfluence = saturate(g_atmosphere.fogSkyTintInfluence);
		float farDesatStrength = saturate(g_atmosphere.fogFarDesaturate);
		float atmosphereBlendStart = max(startDistance, g_atmosphere.fogAtmosphereBlendStart);
		float atmosphereBlendRange = max(1.0f, g_atmosphere.fogAtmosphereBlendRange);
		float sunsetRange = max(0.02f, g_atmosphere.fogSunsetRange);
		float sunsetWarmthStrength = saturate(g_atmosphere.fogSunsetWarmthStrength);
		float farAtmosphereMatchStrength = saturate(g_atmosphere.fogFarAtmosphereMatchStrength);

		float effectiveDist = max(0.0f, fogDist - startDistance);
		if (effectiveDist <= 0.0001f)
			return float4(pixelColour.rgb, 1.0f);

		// Distance-based fog extinction. Suppressed when AP is active -
		// the aerial-perspective volume is doing the distance haze
		// physically, so adding fog density on top compounds the tinting
		// and over-blues nearby geometry (200m-1km objects get 50%+
		// replaced by fog colour at default r_fogDensity=0.003).
		const bool apActive = g_atmosphere.fogUseAerialPerspective >= 0.5f;
		float distExtinction = apActive ? 0.0f : (effectiveDist * distanceDensity);
		// Height fog is preserved when AP is active but dampened. The
		// current height-fog formula multiplies density by effectiveDist,
		// which means ground-level horizontal views (eye and pixel both
		// near ground, default heightPivot=0) accumulate the full ~1km of
		// "low altitude air" along the ray and hit fogFactor=0.9 even at
		// 1 km of view distance - looks identical to old distance fog.
		// The 0.20 scale keeps the artistic effect (visible mist in
		// valleys when looking down into them from above) while removing
		// the spurious horizontal-view-through-ground haze.
		const float heightFogApScale = apActive ? 0.20f : 1.0f;
		float rayHeightDelta = worldPos.y - g_eyePos.y;
		float heightRayMid = g_eyePos.y + rayHeightDelta * 0.5f;
		float heightRaySpan = abs(rayHeightDelta) * 0.5f + 1.0f;
		float heightBandBase = exp2(-(heightRayMid - heightPivot) * heightFalloff);
		float heightVariation = saturate(rayHeightDelta * heightFalloff / heightRaySpan);
		float heightExtinction = heightBandBase * heightDensity * effectiveDist * heightFogApScale;
		heightExtinction *= lerp(1.0f, 0.82f, heightVariation);
		float extinction = distExtinction + heightExtinction;
		float fogFactor = saturate(1.0f - exp2(-extinction));

		float3 rayDir = normalize(worldPos - g_eyePos.xyz);
		float3 sunDir = normalize(-g_lightDirection.xyz);

		float3 ambientFogBase = max(g_atmosphere.ambientLight.rgb, float3(0.001f, 0.001f, 0.001f));
		// Sky colour the fog tints toward: the sky-view LUT in this pixel's view
		// direction (sun-disc free by construction), lerped toward the weather
		// overcast tint exactly as SkySphere does. Falls back to the ambient
		// when the LUT subsystem isn't live.
		float3 farSkyColour = ambientFogBase;
		if (g_skyRenderPad.x > 0.5f)
		{
			const float2 skyUv = SkyViewLutParamsToUv(rayDir, sunDir);
			// No radiance scale here: r_skyRadianceScale is baked into the LUT
			// at generation (sunIntensity), so this sample already matches the
			// HDR sky dome.
			farSkyColour = g_atmSkyViewLUT.SampleLevel(g_textureSampler, skyUv, 0).rgb;
			farSkyColour = lerp(farSkyColour, g_skyOvercastColour.rgb, saturate(g_skyOvercastAmount));
		}

		float heightFogWeight = saturate(heightExtinction / max(extinction, 0.001f));
		float sunElevation = -g_lightDirection.y;
		float nightWeight = saturate((-sunElevation + 0.02f) / 0.20f);
		float distanceAtmosphereBlend = saturate((fogDist - atmosphereBlendStart) / atmosphereBlendRange);

		float3 fogColour;
		float3 surfaceAttenuation;

		if (apActive)
		{
			// AP-active path. The aerial-perspective volume is producing
			// physically-correct distance haze for opaque geometry after
			// this pass runs. To avoid compounding, we skip the analytic
			// atmosphere integration entirely and pick a fog colour
			// driven only by the sky texture (which already reflects the
			// LUT-based sky shading) and the ambient floor. Height fog,
			// lightning, and the final fogFactor composite still apply,
			// so authored low-altitude haze and storm effects survive.
			float fogSkyAmount = saturate(skyTintInfluence * 0.62f + distanceAtmosphereBlend * 0.20f);
			fogSkyAmount = lerp(fogSkyAmount, fogSkyAmount * 0.70f, nightWeight);
			fogColour = lerp(ambientFogBase, farSkyColour, fogSkyAmount);
			// No spectral transmittance available without the analytic
			// march - use a scalar attenuation. AP will refine the
			// per-channel transmittance for distant pixels itself.
			surfaceAttenuation = float3(1.0f, 1.0f, 1.0f);
		}
		else
		{
			// Original analytic path - kept for backward compat when the
			// LUT system is disabled (r_atmosphereLUTs 0 or LUT init
			// failed). The full Hillaire-style integration runs here.
			const int fogSteps = 12;
			PhysicalAtmosphereSample raySample = IntegrateAtmospherePhysical(
				g_eyePos.xyz + rayDir * startDistance,
				rayDir,
				effectiveDist,
				sunDir,
				fogSteps,
				false);

			const float3 fogProbeOrigin = float3(0.0f, 0.0f, 0.0f);
			float3 zenithDir = float3(0.0f, 1.0f, 0.0f);
			float3 antiSunDir = normalize(float3(-sunDir.x, 0.18f, -sunDir.z));
			float3 nearSunDir = normalize(float3(sunDir.x, 0.16f, sunDir.z));

			PhysicalAtmosphereSample zenithProbe = IntegrateAtmospherePhysical(fogProbeOrigin, zenithDir, g_frustumDepths[3], sunDir, 18, false);
			PhysicalAtmosphereSample horizonProbe = IntegrateAtmospherePhysical(fogProbeOrigin, antiSunDir, g_frustumDepths[3], sunDir, 18, false);
			PhysicalAtmosphereSample sunsetProbe = IntegrateAtmospherePhysical(fogProbeOrigin, nearSunDir, g_frustumDepths[3], sunDir, 18, false);

			float raySampleLuma = max(dot(raySample.inscatter, float3(0.299f, 0.587f, 0.114f)), 0.001f);
			float3 viewRayFog = raySample.inscatter / raySampleLuma;

			float sunsetWeight = saturate((sunsetRange - sunElevation) / max(sunsetRange, 0.02f)) * (1.0f - saturate((-0.02f - sunElevation) / 0.10f));
			float horizonColourMix = lerp(0.80f, 0.54f, nightWeight);
			float3 directionalFog = lerp(horizonProbe.inscatter, raySample.inscatter, saturate(0.28f + distanceAtmosphereBlend * 0.34f));
			float3 farMatchedFog = lerp(directionalFog, farSkyColour, farAtmosphereMatchStrength * distanceAtmosphereBlend);
			float3 heightDominantFog = lerp(farMatchedFog, horizonProbe.inscatter, heightFogWeight * 0.72f);
			float3 baseAtmosphereFog = lerp(heightDominantFog, zenithProbe.inscatter, nightWeight * 0.18f);
			baseAtmosphereFog = lerp(baseAtmosphereFog, horizonProbe.inscatter, horizonColourMix * 0.22f);
			float sunsetBlend = sunsetWeight * distanceAtmosphereBlend * sunsetWarmthStrength * 0.18f;
			float3 physicalFogColour = lerp(baseAtmosphereFog, sunsetProbe.inscatter, sunsetBlend);

			float3 coolNightFog = lerp(zenithProbe.inscatter, ambientFogBase, 0.10f);
			physicalFogColour = lerp(physicalFogColour, coolNightFog, nightWeight * 0.65f);

			float physicalLuma = max(dot(physicalFogColour, float3(0.299f, 0.587f, 0.114f)), 0.001f);
			float baseLuma = max(dot(ambientFogBase, float3(0.299f, 0.587f, 0.114f)), 0.001f);
			float3 physicalHue = physicalFogColour / physicalLuma;
			float hueStrength = saturate((physicalHue.b - max(physicalHue.r, physicalHue.g)) * 0.45f);
			physicalHue = lerp(physicalHue, viewRayFog, 0.18f + heightFogWeight * 0.22f);
			physicalHue = lerp(physicalHue, normalize(max(physicalFogColour, 0.0001f)) * 1.732f, hueStrength * 0.18f);
			physicalFogColour = saturate(physicalHue * max(physicalLuma, baseLuma * 0.35f));

			float fogSkyAmount = saturate(skyTintInfluence * 0.62f + distanceAtmosphereBlend * (0.20f + farAtmosphereMatchStrength * 0.26f));
			fogSkyAmount = lerp(fogSkyAmount, fogSkyAmount * 0.70f, nightWeight);
			fogColour = lerp(ambientFogBase, physicalFogColour, fogSkyAmount);
			fogColour = lerp(fogColour, farSkyColour, farAtmosphereMatchStrength * distanceAtmosphereBlend * saturate(fogFactor + heightFogWeight * 0.35f));
			float fogLuma = dot(fogColour, float3(0.299f, 0.587f, 0.114f));
			float dayWeight = 1.0f - nightWeight;
			float distanceDesat = farDesatStrength * distanceAtmosphereBlend * lerp(0.30f, 0.10f, dayWeight);
			fogColour = lerp(fogColour, fogLuma.xxx, distanceDesat);

			surfaceAttenuation = lerp(float3(1.0f, 1.0f, 1.0f), raySample.transmittance, fogFactor);
		}

		// Lightning flash adds a forward-scattering bright tint to the fog
		// colour regardless of which path computed the base colour above.
		// Only air under open sky flashes: the more open of the two ends of the
		// view ray (from a doorway the street outside still flashes, from
		// inside the subway or the cinema nothing does). The CPU no longer
		// adds the flash to the ambient / fog colour - that lit every room -
		// so the base term here carries it (0.10 -> 0.16).
		float lightningFlash = saturate(g_weatherSurface.lightningFlash);
		if (lightningFlash > 0.0001f)
		{
			const float3 up = float3(0.0f, 1.0f, 0.0f);
			const float openEye = DdgiSkyOpenness(g_eyePos.xyz, up, up, up);
			const float openPixel = DdgiSkyOpenness(worldPos, up, -rayDir, up);
			lightningFlash *= max(openEye, openPixel);
			float3 lightningDir = normalize(g_weatherSurface.lightningBoltDirection.xyz + float3(1e-5f, 1e-5f, 1e-5f));
			float forwardScatter = saturate(dot(rayDir, lightningDir) * 0.5f + 0.5f);
			float3 lightningFog = float3(0.62f, 0.76f, 1.0f) * lightningFlash;
			fogColour += lightningFog * (0.16f + 0.24f * fogFactor + 0.22f * heightFogWeight + 0.16f * forwardScatter);
		}

		float3 foggedAlbedo = pixelColour.rgb * surfaceAttenuation;
		foggedAlbedo = lerp(foggedAlbedo, fogColour, fogFactor);

		// Draw distance: fade geometry into the sky over the last stretch before
		// the far plane (r_cameraViewDistance), so a short view distance ends in
		// haze instead of a hard cut-off line against the sky. Measured along this
		// pixel's ray, so the fade meets the clip exactly at any view angle.
		float4 farPosH = mul(float4(ndcXY, 1.0f, 1.0f), g_viewProjectionMatrixInverse);
		float farRayDist = length(farPosH.xyz / max(abs(farPosH.w), 1e-5f) - g_eyePos.xyz);
		float farFade = smoothstep(0.78f, 0.97f, fogDist / max(farRayDist, 1.0f));
		foggedAlbedo = lerp(foggedAlbedo, farSkyColour, farFade);

		// No saturate() here. This pass writes into the linear-HDR beauty RT well before
		// bloom, auto-exposure and tonemapping, so clamping to 1.0 silently threw away all
		// highlight headroom on every fogged pixel - which is most of the frame. Guard only
		// against negatives/NaN, which the fog maths can produce at grazing angles.
		return float4(max(foggedAlbedo, 0.0f.xxx), 1.0f);
	}
}
