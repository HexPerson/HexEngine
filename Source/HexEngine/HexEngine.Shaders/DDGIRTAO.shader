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
	DDGICommon
	RtCommon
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
	// Ray-traced ambient occlusion for the DDGI probe term, at HALF
	// resolution (DDGI.cpp), denoised by DDGISSGIBlur and bilaterally
	// upsampled by DDGIApply - the same path as the SSGI gather.
	//
	// The 1 m probe grid cannot resolve contact shading. Screen-space AO
	// (HBAO+) only sees what is on screen, so it fades at the screen edge and
	// misses occluders behind the camera or behind other surfaces; here short
	// rays go through the DDGI BVH instead, so a bench under a canopy, a car
	// against a wall or the inside corner of a doorway darken the same from
	// any angle. Characters and other skinned meshes are not in the BVH, so
	// DDGIApply takes the darker of this and HBAO+ where both exist.
	//
	// Output: r = open fraction (1 = unoccluded), gb = r, a = eye distance of
	// the pixel (0 = sky / no data) - the layout DDGISSGIBlur and the apply
	// upsample expect.
	//
	// Parameters come from the RTAO cbuffer at b9 (DDGI.cpp):
	//   x: ray length (m), y: rays per pixel, z: falloff exponent, w: unused

	GBUFFER_RESOURCE(0, 1, 2, 3, 4);
	SamplerState g_pointSampler : register(s2);

	cbuffer RtaoConstants : register(b9)
	{
		float4 g_rtaoParams;
	};

	float4 ShaderMain(UIPixelInput input) : SV_Target
	{
		const float2 uv = input.texcoord;
		const float4 albedo = GBUFFER_DIFFUSE.SampleLevel(g_pointSampler, uv, 0);
		const float4 normalDepth = GBUFFER_NORMAL.SampleLevel(g_pointSampler, uv, 0);
		const float4 posWS = GBUFFER_POSITION.SampleLevel(g_pointSampler, uv, 0);
		if (albedo.a == -1.0f || normalDepth.w <= 0.0f || posWS.a > 0.0f)
			return 0.0f.xxxx;
		float3 n = normalDepth.xyz;
		const float nl = dot(n, n);
		if (nl <= 1e-6f)
			return 0.0f.xxxx;
		n *= rsqrt(nl);
		const float eyeDist = max(length(posWS.xyz - g_eyePos.xyz), 1e-3f);

		// No BVH bound (RT off, scene still uploading): fully open.
		uint tlasNodes = 0, tlasStride = 0;
		g_rtTlasNodes.GetDimensions(tlasNodes, tlasStride);
		if (tlasNodes == 0)
			return float4(1.0f, 1.0f, 1.0f, eyeDist);

		const float rayLength = max(g_rtaoParams.x, 0.05f);
		const uint rays = (uint)clamp(g_rtaoParams.y, 1.0f, 16.0f);
		const float falloffPow = max(g_rtaoParams.z, 0.25f);

		// Offset off the surface: a fixed few cm plus a little with distance,
		// so the depth precision of far pixels does not self-occlude.
		const float3 origin = posWS.xyz + n * (0.02f + eyeDist * 0.0015f);

		// Tangent frame around the normal.
		const float3 tangent = normalize(abs(n.y) < 0.95f ? cross(n, float3(0.0f, 1.0f, 0.0f)) : cross(n, float3(1.0f, 0.0f, 0.0f)));
		const float3 bitangent = cross(n, tangent);

		// Interleaved gradient noise per half-res pixel, rotated every frame
		// by golden-ratio steps: neighbours get well-spread directions for the
		// 5x5 denoise, and TAA integrates the per-frame rotation.
		const float2 px = floor(input.position.xy);
		const float ign = frac(52.9829189f * frac(dot(px, float2(0.06711056f, 0.00583715f))));
		const float ign2 = frac(52.9829189f * frac(dot(px + 23.0f, float2(0.00583715f, 0.06711056f))));
		const float frame = (float)(g_frame % 64u);

		float occlusion = 0.0f;
		[loop]
		for (uint i = 0u; i < rays; ++i)
		{
			// Cosine-weighted hemisphere sample (stratified in azimuth).
			const float u1 = frac(ign2 + ((float)i + 0.5f) / (float)rays + frame * 0.7548777f);
			const float u2 = frac(ign + (float)i * 0.6180340f + frame * 0.6180340f);
			const float r = sqrt(u1);
			const float phi = 6.2831853f * u2;
			const float3 dir = normalize(tangent * (r * cos(phi)) + bitangent * (r * sin(phi)) + n * sqrt(max(1.0f - u1, 0.0f)));

			// Wind-swayed meshes (tree canopies) are skipped: the BVH holds
			// them unswayed, so the rasterised canopy sits partly inside its
			// own static copy and every ray from there hit it at t ~ 0 - big
			// black facets that crawl with the wind. Their contact shading
			// comes from HBAO+ instead (DDGIApply takes the darker).
			const RtHit hit = RtTraceSkipFlags(origin, dir, rayLength, false, 0u, kRtInstanceWindSway);
			if (hit.instance == 0xffffffffu)
				continue;
			// Near hits occlude fully, hits towards the end of the ray fade
			// out, so the AO has no hard edge at the ray length.
			const float t = saturate(hit.t / rayLength);
			occlusion += 1.0f - pow(t, falloffPow);
		}
		const float open = saturate(1.0f - occlusion / (float)rays);
		return float4(open, open, open, eyeDist);
	}
}
