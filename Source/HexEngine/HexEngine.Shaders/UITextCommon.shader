"Global"
{
#ifndef UI_TEXT_COMMON_SHADER
#define UI_TEXT_COMMON_SHADER

	// Shader-driven text effects (GuiRenderer::PrintText / PushPrintText).
	//
	// Each string is one instance buffer (one instance per glyph) drawn once per
	// active layer, back to front: shadow, glow, outline, fill. Every layer of every
	// glyph is computed here from the glyph atlas, driven by per-draw constants, so
	// any font can be drawn with any effect settings.
	//
	// Glyph atlas channels: R and A = coverage (the exact FreeType anti-aliasing, used
	// for the fill and hard shadows so plain text looks the same as before); G = signed
	// distance to the glyph edge, 128 = edge, 255 = spread px inside, 0 = spread px or
	// more outside (only present once the font size has built its distance field).
	// Glyph quads are drawn 1:1 with atlas texels, so distances are screen pixels.

	Texture2D g_textAtlas : register(t0);
	SamplerState g_textLinearSampler : register(s4);

	cbuffer UITextEffectConstants : register(b6)
	{
		float4 g_textLayerColour;	// colour of the effect layer this pass draws (the fill uses the vertex colour)
		float4 g_textParams0;		// x layer (0 fill, 1 outline, 2 glow, 3 shadow), y distance spread px, z outline width px, w glow radius px
		float4 g_textParams1;		// xy shadow offset in atlas UV, z shadow softness px, w 1 = hard shadow from coverage
	};

	struct UITextVertexInput
	{
		float2 position		: POSITION;		// unit quad corner, -1..1
	};

	// Same instance stream as the UI_INSTANCED layout (UIInstanceData); the first
	// row of the rotation matrix carries the glyph cell instead of a rotation.
	struct UITextGlyphInstance
	{
		float2 center		: CENTER;
		float2 scale		: SCALE;
		float2 texcoord0	: TEXCOORDTL;
		float2 texcoord1	: TEXCOORDBR;
		float4 colourt		: COLORT;
		float4 colourb		: COLORB;
		float4 cell			: ROTATION0;	// glyph cell in atlas UV, inset to texel centres
	};

	struct UITextPixelInput
	{
		float4 position					: SV_POSITION;
		float2 texcoord					: TEXCOORD0;
		float4 colour					: COLOR;
		nointerpolation float4 cell		: TEXCOORD1;
	};

	UITextPixelInput UITextVertex(UITextVertexInput input, UITextGlyphInstance instance)
	{
		UITextPixelInput output;

		output.position = float4(instance.center + input.position * instance.scale, 0.0f, 1.0f);

		const bool right = input.position.x > 0.0f;
		const bool top = input.position.y > 0.0f;

		output.texcoord = float2(right ? instance.texcoord1.x : instance.texcoord0.x, top ? instance.texcoord0.y : instance.texcoord1.y);
		output.colour = top ? instance.colourt : instance.colourb;
		output.cell = instance.cell;

		return output;
	}

	// Samples are clamped to the glyph's own cell. Cells keep 'spread' empty texels of
	// padding, so a clamped sample reads empty space instead of a neighbouring glyph.
	float UITextCoverage(float2 uv, float4 cell)
	{
		return g_textAtlas.SampleLevel(g_textLinearSampler, clamp(uv, cell.xy, cell.zw), 0).r;
	}

	// Signed distance to the glyph edge in px, positive inside.
	float UITextDistance(float2 uv, float4 cell)
	{
		const float encoded = g_textAtlas.SampleLevel(g_textLinearSampler, clamp(uv, cell.xy, cell.zw), 0).g;
		return (encoded * (255.0f / 128.0f) - 1.0f) * g_textParams0.y;
	}

	// Straight-alpha colour of the current layer at this pixel.
	float4 UITextShade(UITextPixelInput input)
	{
		const uint layer = (uint)(g_textParams0.x + 0.5f);
		const float outlineWidth = g_textParams0.z;

		[branch]
		if (layer == 0)
		{
			// Fill: exact coverage, vertex colour (a vertical gradient when enabled).
			float4 colour = saturate(input.colour);
			colour.a *= UITextCoverage(input.texcoord, input.cell);
			return colour;
		}

		float alpha;

		[branch]
		if (layer == 1)
		{
			// Outline: the glyph grown by outlineWidth, 1 px anti-aliased edge.
			// Drawn under the fill, so only the ring around the glyph shows.
			alpha = saturate(UITextDistance(input.texcoord, input.cell) + outlineWidth + 0.5f);
		}
		else if (layer == 2)
		{
			// Glow: full strength at the (outlined) edge, smooth falloff to zero at the radius.
			const float outside = -(UITextDistance(input.texcoord, input.cell) + outlineWidth);
			const float t = saturate(outside / max(g_textParams0.w, 1e-3f));
			alpha = 1.0f - smoothstep(0.0f, 1.0f, t);
		}
		else
		{
			// Shadow: the (outlined) glyph shape read at an offset. Hard shadows use the
			// coverage so they match the fill exactly; soft ones widen the distance ramp.
			const float2 uv = input.texcoord - g_textParams1.xy;

			[branch]
			if (g_textParams1.w > 0.5f)
			{
				alpha = UITextCoverage(uv, input.cell);
			}
			else
			{
				const float ramp = g_textParams1.z + 0.5f;
				alpha = smoothstep(-ramp, ramp, UITextDistance(uv, input.cell) + outlineWidth);
			}
		}

		return float4(g_textLayerColour.rgb, g_textLayerColour.a * alpha);
	}

#endif
}
