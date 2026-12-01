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
	float4 ShaderMain(UITextPixelInput input) : SV_Target
	{
		return UITextShade(input);
	}
}
