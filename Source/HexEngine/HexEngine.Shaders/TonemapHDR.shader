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
	Global
	TonemapOperators
}
"VertexShader"
{
	UIPixelInput ShaderMain(UIVertexInput input)
	{
		UIPixelInput output;

		output.position = input.position;
		output.texcoord = input.texcoord;

		return output;
	}
}
"PixelShader"
{
	Texture2D shaderTexture : register(t0);
	// P4.7: 3D colour LUT, same binding and authoring contract as the SDR
	// path (display-referred, gamma-encoded input). Applied on the
	// tonemapped [0,1] base range BEFORE the nit scaling, so one LUT grades
	// SDR and HDR identically in the mid-range; the HDR highlight extension
	// above paper white is deliberately left ungraded.
	Texture3D g_colourLut : register(t1);
	// P4.9: blue-noise at t2 (see the SDR path). HDR gets film grain but NO
	// dither - a 10/16-bit HDR swap chain doesn't band.
	Texture2D g_blueNoise : register(t2);
	SamplerState PointSampler : register(s2);
	SamplerState LinearSampler : register(s4);

	// Film grain on the perceptual [0,1] range; frame-scrambled blue noise,
	// luminance-weighted toward the mid-tones. Matches the SDR grain.
	float3 ApplyGrain(float3 c, float2 pixel)
	{
		const float grain = g_grainParams.x;
		if (grain <= 0.0f)
			return c;
		const float size = max(g_grainParams.y, 0.25f);
		const float2 fo = float2((g_frame * 113u) & 63u, (g_frame * 71u) & 63u);
		const float2 guv = ((pixel / size) + fo) / 64.0f;
		const float n = g_blueNoise.SampleLevel(PointSampler, guv, 0).r;
		const float luma = dot(c, float3(0.299f, 0.587f, 0.114f));
		const float response = 1.0f - abs(2.0f * luma - 1.0f);
		return c + (n - 0.5f) * grain * response;
	}

	float3 ApplyColourLut(float3 c)
	{
		const float n = g_lutParams.y;
		if (n < 2.0f || g_lutParams.x <= 0.0f)
			return c;
		// LUTs are authored display-encoded: encode, sample, decode.
		const float3 encoded = pow(saturate(c), 1.0f / 2.2f);
		const float3 uvw = encoded * ((n - 1.0f) / n) + (0.5f / n);
		const float3 graded = g_colourLut.SampleLevel(LinearSampler, uvw, 0).rgb;
		return lerp(c, pow(graded, 2.2f), saturate(g_lutParams.x));
	}

	float3 ApplyHdrDisplayMap(float3 colour, float2 pixel)
	{
		// Output is scRGB linear (1.0 = 80 nits per Windows definition), but
		// what _looks_ like "white" on screen depends on the system paper-
		// white target, which differs by presentation path: DWM composition
		// rescales against the Windows "SDR content brightness" slider while
		// Independent Flip hands the linear values to the display verbatim.
		// To make both paths produce the same brightness we map our tonemap
		// output into absolute nits using the user-configured paper-white
		// and peak-nit targets, then convert nits -> scRGB at the end.
		colour = max(colour, 0.0f);

		// Tone curve: the selected operator over the FULL input range, exactly
		// as the SDR path runs it, so the grade (contrast, saturation, LUT) and
		// the shoulder look the same in SDR and HDR. This used to tonemap
		// min(colour, 1): every channel above 1.0 clipped flat before the curve,
		// so sunlit surfaces lost their colour and contrast and a bright midday
		// read washed out, while a weak per-channel log term pushed the clipped
		// values towards white in the headroom.
		const int op = (int)g_tonemapOperator;
		float3 baseRange = saturate(ApplyTonemap(colour, op));
		baseRange = ApplyColourLut(baseRange);
		// Film grain on the perceptual [0,1] base range (before nit scaling),
		// so its strength matches the SDR path; the nit multiply carries it up.
		baseRange = ApplyGrain(baseRange, pixel);
		baseRange = max(baseRange, 0.0f);

		// Highlights: lift the top of the tonemapped range into the headroom
		// between paper white and display peak. Driven by luminance and applied
		// as one scale to all three channels, so hue and saturation survive;
		// below the knee the image is the SDR image at paper white, and a
		// tonemapped white (luma 1) lands exactly on the display peak.
		const float peakRatio = max(g_hdrPeakNits / max(g_hdrPaperWhiteNits, 1.0f), 1.0f);
		const float luma = dot(baseRange, float3(0.2126f, 0.7152f, 0.0722f));
		const float kKnee = 0.55f;
		const float t = saturate((luma - kKnee) / (1.0f - kKnee));
		const float expand = 1.0f + (peakRatio - 1.0f) * t * t;

		// Absolute nits, then scRGB (1.0 = 80 nits).
		const float3 totalNits = min(baseRange * (g_hdrPaperWhiteNits * expand), g_hdrPeakNits);
		return totalNits / 80.0f;
	}

	float4 ShaderMain(UIPixelInput input) : SV_Target
	{
		float4 colour = shaderTexture.Sample(PointSampler, input.texcoord);
		// Opaque: the finished frame lands in a camera target that game UI may
		// sample (e.g. a map); beauty's alpha is meaningless (0) by this point.
		return float4(ApplyHdrDisplayMap(colour.rgb, input.position.xy), 1.0f);
	}
}
