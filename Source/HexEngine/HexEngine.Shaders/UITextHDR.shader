"InputLayout"
{
	UI_INSTANCED
}
"VertexShaderIncludes"
{
	UITextCommon
}
"PixelShaderIncludes"
{
	UITextCommon
}
"VertexShader"
{
	UITextPixelInput ShaderMain(UITextVertexInput input, UITextGlyphInstance instance)
	{
		return UITextVertex(input, instance);
	}
}
"PixelShader"
{
	// Same UI brightness mapping as UIInstancedHDR / UIBasicHDR: sRGB-authored
	// colours to linear, scaled for the HDR back buffer.
	static const float kHdrUiScale = 1.9f;

	float4 ShaderMain(UITextPixelInput input) : SV_Target
	{
		float4 colour = UITextShade(input);
		return float4(pow(saturate(colour.rgb), 2.2f) * kHdrUiScale, colour.a);
	}
}
