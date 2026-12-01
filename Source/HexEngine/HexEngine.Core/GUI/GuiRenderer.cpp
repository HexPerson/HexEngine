

#include "GuiRenderer.hpp"
#include "../HexEngine.hpp"

namespace
{
	// Mirrors UITextEffectConstants in UITextCommon.shader (pixel shader register b6).
	struct TextEffectConstants
	{
		math::Vector4 layerColour;	// colour of the effect layer drawn by this pass
		math::Vector4 params0;		// x layer, y distance spread px, z outline width px, w glow radius px
		math::Vector4 params1;		// xy shadow offset in atlas UV, z shadow softness px, w 1 = hard shadow from coverage
	};

	static_assert(sizeof(TextEffectConstants) % 16 == 0, "constant buffer size must be a multiple of 16 bytes");

	constexpr uint32_t TextEffectConstantSlot = 6;

	enum TextLayer : int32_t
	{
		TextLayerFill = 0,
		TextLayerOutline = 1,
		TextLayerGlow = 2,
		TextLayerShadow = 3
	};

	math::Color LerpColour(const math::Color& a, const math::Color& b, float t)
	{
		return math::Color(
			a.x + (b.x - a.x) * t,
			a.y + (b.y - a.y) * t,
			a.z + (b.z - a.z) * t,
			a.w + (b.w - a.w) * t);
	}
}

namespace HexEngine
{
	GuiRenderer::GuiRenderer()
	{
		_basicShader = IShader::Create("EngineData.Shaders/UIBasic.hcs");
		_basicHdrShader = IShader::Create("EngineData.Shaders/UIBasicHDR.hcs");
		_instancedShader = IShader::Create("EngineData.Shaders/UIInstanced.hcs");
		_instancedHdrShader = IShader::Create("EngineData.Shaders/UIInstancedHDR.hcs");

		_textShader = IShader::Create("EngineData.Shaders/UIText.hcs");
		_textHdrShader = IShader::Create("EngineData.Shaders/UITextHDR.hcs");

		if (!_textShader)
			LOG_CRIT("GuiRenderer: EngineData.Shaders/UIText.hcs failed to load - no text will be drawn (rebuild HexEngine.Shaders)");

		_activeBasicShader = _basicShader.get();
		_activeInstancedShader = _instancedShader.get();
		_activeTextShader = _textShader.get();

		CreateInstancedBuffers();

		_textInstance = std::make_unique<UIInstance>();
		_textEffectBuffer = g_pEnv->_graphicsDevice->CreateConstantBuffer(sizeof(TextEffectConstants));

		_vertexBuffer = g_pEnv->_graphicsDevice->CreateVertexBuffer(
			4 * sizeof(GuiVertex),
			sizeof(GuiVertex),
			D3D11_USAGE_DYNAMIC,
			D3D11_CPU_ACCESS_WRITE);

		_indexBuffer = g_pEnv->_graphicsDevice->CreateIndexBuffer(
			6 * sizeof(MeshIndexFormat),
			sizeof(MeshIndexFormat),
			D3D11_USAGE_DYNAMIC,
			D3D11_CPU_ACCESS_WRITE);

		_inputLayout = IInputLayout::GetLayout_PosTexColour(_basicShader->GetShaderStage(ShaderStage::VertexShader));
		_instancedInputLayout = IInputLayout::GetLayout_UI_INSTANCED(_instancedShader->GetShaderStage(ShaderStage::VertexShader));

		_basicWhiteTex = ITexture2D::GetDefaultTexture();

		Style::CreateDefaultStyle(_style);
	}

	GuiRenderer::~GuiRenderer()
	{
		SAFE_DELETE(_vertexBuffer);
		SAFE_DELETE(_indexBuffer);
		SAFE_DELETE(_textEffectBuffer);
		SAFE_DELETE(_instancedVertexBuffer);
		SAFE_DELETE(_instancedIndexBuffer);

		//SAFE_DELETE(_quadInstance);
	}

	bool GuiRenderer::CreateInstancedBuffers()
	{
		//_quadInstance = new UIInstance;

		uint32_t numQuadsToAlloc = 1;
		auto numQuads = numQuadsToAlloc;
		auto numTriangles = numQuads * 2;
		auto numVertices = numQuads * 4;
		auto numIndexes = numTriangles * 3;

		InstancedGuiVertex fontVertices[4];

		fontVertices[0].position = math::Vector4(-1, -1, 0, 1);
		fontVertices[1].position = math::Vector4(-1, 1, 0, 1);
		fontVertices[2].position = math::Vector4(1, 1, 0, 1);
		fontVertices[3].position = math::Vector4(1, -1, 0, 1);

		_instancedVertexBuffer = g_pEnv->_graphicsDevice->CreateVertexBuffer(
			(4 * sizeof(InstancedGuiVertex)),
			sizeof(InstancedGuiVertex),
			D3D11_USAGE_DEFAULT,
			0,
			fontVertices);

		std::vector<MeshIndexFormat> indices(numIndexes);

		for (UINT i = 0; i < numIndexes / 6; ++i)
		{
			indices[i * 6] = i * 4;
			indices[i * 6 + 1] = i * 4 + 1;
			indices[i * 6 + 2] = i * 4 + 2;
			indices[i * 6 + 3] = i * 4;
			indices[i * 6 + 4] = i * 4 + 2;
			indices[i * 6 + 5] = i * 4 + 3;
		}

		_instancedIndexBuffer = g_pEnv->_graphicsDevice->CreateIndexBuffer(
			numIndexes * sizeof(MeshIndexFormat),
			sizeof(MeshIndexFormat),
			D3D11_USAGE_DEFAULT,
			0,
			indices.data());

		return true;
	}

	void GuiRenderer::StartFrame(uint32_t width, uint32_t height)
	{
		auto gfxDevice = g_pEnv->_graphicsDevice;

		const bool hdrBackBuffer = gfxDevice->GetBackBuffer() != nullptr && gfxDevice->GetBackBuffer()->GetFormat() == DXGI_FORMAT_R16G16B16A16_FLOAT;
		_activeBasicShader = hdrBackBuffer && _basicHdrShader ? _basicHdrShader.get() : _basicShader.get();
		_activeInstancedShader = hdrBackBuffer && _instancedHdrShader ? _instancedHdrShader.get() : _instancedShader.get();
		_activeTextShader = hdrBackBuffer && _textHdrShader ? _textHdrShader.get() : _textShader.get();

		gfxDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		gfxDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));

		gfxDevice->SetInputLayout(_inputLayout);
		//gfxDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);

		gfxDevice->SetIndexBuffer(_indexBuffer);
		gfxDevice->SetVertexBuffer(0, _vertexBuffer);

		if (width == 0 && height == 0)
			gfxDevice->GetBackBufferDimensions(_screenWidth, _screenHeight);
		else
		{
			_screenWidth = width;
			_screenHeight = height;
		}

		gfxDevice->SetDepthBufferState(DepthBufferState::DepthNone);
		gfxDevice->SetCullingMode(CullingMode::NoCulling);
		
		//gfxDevice->SetBlendState(BlendState::Transparency);

		//_baseDrawList.Clear();

		_currentCamera = g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera();
	}

	void GuiRenderer::EnableScaling(bool enable)
	{
		_scalingEnabled = enable;
	}

	void GuiRenderer::EndFrame()
	{
		ListDraw(&_baseDrawList);

		g_pEnv->_graphicsDevice->SetDepthBufferState(DepthBufferState::DepthDefault);
		g_pEnv->_graphicsDevice->SetCullingMode(CullingMode::BackFace);
		g_pEnv->_graphicsDevice->SetBlendState(BlendState::Opaque);
	}

	DrawList* GuiRenderer::GetDrawList()
	{
		return _drawLists.size() > 0 ?_drawLists.front() : &_baseDrawList;// _drawListOverride ? _drawListOverride : &_baseDrawList;
	}

	DrawList* GuiRenderer::PushDrawList()
	{
		auto dl = new DrawList;
		_drawLists.push_front(dl);
		return dl;
	}

	void GuiRenderer::PopDrawList()
	{
		if (_drawLists.size() > 0)
		{
			delete _drawLists.front();
			_drawLists.pop_front();
		}
	}

	void GuiRenderer::ListDraw(DrawList* list)
	{
		if (!list)
			return;

		if (list->_instances.size() == 0)
			return;

		auto gfxDevice = g_pEnv->_graphicsDevice;

		list->_atlas.Pack();
		/*if (auto tex = _atlas.GetAtlasTexture(); tex != nullptr)
		{
			tex->SaveToFile("GuiAtlas.png");
		}*/

		// Entries draw in submission order: quad batches with the instanced UI shader
		// and the list's packed atlas, text runs with the text shader.
		for (auto& entry : list->_instances)
		{
			if (entry.instance == nullptr)
			{
				if (entry.textRun >= 0 && entry.textRun < static_cast<int32_t>(list->_textRuns.size()))
				{
					const auto& run = list->_textRuns[entry.textRun];
					DrawTextRun(run.font, run.fontSize, run.x, run.y, run.colour, run.text, run.effects);
				}
				continue;
			}

			auto instanceBuffer = entry.instance;
			uint32_t numInstances = instanceBuffer->GetSize();

			if (numInstances == 0)
				continue;

			instanceBuffer->ResolveUvFromAtlas(&list->_atlas);

			gfxDevice->SetVertexShader(_activeInstancedShader->GetShaderStage(ShaderStage::VertexShader));
			gfxDevice->SetPixelShader(_activeInstancedShader->GetShaderStage(ShaderStage::PixelShader));
			gfxDevice->SetTexture2D(list->_atlas.GetAtlasTexture());
			gfxDevice->SetInputLayout(_instancedInputLayout);
			gfxDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
			gfxDevice->SetIndexBuffer(_instancedIndexBuffer);
			gfxDevice->SetVertexBuffer(0, _instancedVertexBuffer);

			instanceBuffer->Finish();

			gfxDevice->DrawIndexedInstanced(
				6,
				numInstances);
		}

		list->Clear();

		g_pEnv->_graphicsDevice->ClearScissorRect();
	}

	/*void GuiRenderer::SetDrawList(DrawList* drawList)
	{
		_drawListOverride = drawList;
	}*/

	void GuiRenderer::FillQuad(int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour)
	{
		GuiVertex vertices[4];

		if (_scalingEnabled)
		{
			// Scale the EDGES, not position + size: truncating x and width separately
			// let quads that share an edge (rounded-rect slices, pill halves) land a
			// pixel apart when the window and backbuffer sizes differ (fullscreen).
			const int32_t sx0 = RX(x, _screenWidth);
			const int32_t sy0 = RY(y, _screenHeight);
			width = RX((x + width), _screenWidth) - sx0;
			height = RY((y + height), _screenHeight) - sy0;
			x = sx0;
			y = sy0;
		}

		float x0 = (float)x;
		float y0 = (float)y;
		float x1 = x0 + (float)width;
		float y1 = y0 + (float)height;
		

		// top left
		vertices[0].position = PointToNdc(x0, y0);
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = colour;

		// top right
		vertices[1].position = PointToNdc(x1, y0);
		vertices[1].texcoord = math::Vector2(1.0f, 0.0f);
		vertices[1].colour = colour;

		// bottom left
		vertices[2].position = PointToNdc(x0, y1);
		vertices[2].texcoord = math::Vector2(0.0f, 1.0f);
		vertices[2].colour = colour;

		// bottom right
		vertices[3].position = PointToNdc(x1, y1);
		vertices[3].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[3].colour = colour;

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		MeshIndexFormat indices[6] = {
			0, 1, 2,
			2, 1, 3
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// Per object buffer
		//
		/*auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		if (perObjectBuffer)
		{
			_perObjectBuffer._material.diffuseColour = colour;
			perObjectBuffer->Write(&_perObjectBuffer, sizeof(_perObjectBuffer));
		}*/

		g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));
		g_pEnv->_graphicsDevice->SetInputLayout(_inputLayout);

		// We use basic white texture
		//
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->SetTexture2D(0, _basicWhiteTex.get());
		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		g_pEnv->_graphicsDevice->DrawIndexed(6);
	}

	void GuiRenderer::PushFillQuad(int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour)
	{
		PushFillQuad(GetDrawList(), x, y, width, height, colour);
	}

	void GuiRenderer::PushFillQuad(DrawList* list, int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour)
	{
		if (_scalingEnabled)
		{
			// Scale the EDGES, not position + size: truncating x and width separately
			// let quads that share an edge (rounded-rect slices, pill halves) land a
			// pixel apart when the window and backbuffer sizes differ (fullscreen).
			const int32_t sx0 = RX(x, _screenWidth);
			const int32_t sy0 = RY(y, _screenHeight);
			width = RX((x + width), _screenWidth) - sx0;
			height = RY((y + height), _screenHeight) - sy0;
			x = sx0;
			y = sy0;
		}

		float x0 = (float)x;
		float y0 = (float)y;
		float x1 = x0 + (float)width;
		float y1 = y0 + (float)height;

		list->_atlas.AddTexture(_basicWhiteTex.get());

		auto instanceBuffer = list->GetQuadBatch();

		float scaleX = (float)width / (float)_screenWidth;
		float scaleY = (float)height / (float)_screenHeight;

		auto centrePoint = PointToNdc(
			(float)x + ((float)width / 2.0f),
			(float)y + ((float)height / 2.0f));

		instanceBuffer->Render(
			_basicWhiteTex.get(),
			math::Vector2(centrePoint.x, centrePoint.y),
			math::Vector2(scaleX, scaleY),
			math::Vector2(0.0f, 0.0f),
			math::Vector2(1.0f, 1.0f),
			colour,
			math::Matrix::Identity);
	}

	void GuiRenderer::FillQuadVerticalGradient(int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour1, const math::Color& colour2)
	{
		GuiVertex vertices[4];

		if (_scalingEnabled)
		{
			// Scale the EDGES, not position + size: truncating x and width separately
			// let quads that share an edge (rounded-rect slices, pill halves) land a
			// pixel apart when the window and backbuffer sizes differ (fullscreen).
			const int32_t sx0 = RX(x, _screenWidth);
			const int32_t sy0 = RY(y, _screenHeight);
			width = RX((x + width), _screenWidth) - sx0;
			height = RY((y + height), _screenHeight) - sy0;
			x = sx0;
			y = sy0;
		}

		float x0 = (float)x;// +0.5f;
		float y0 = (float)y;// +0.5f;
		float x1 = x0 + (float)width;// +0.5f;
		float y1 = y0 + (float)height;// +0.5f;

		float xx0 = 2.0f * (x0 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy0 = 1.0f - 2.0f * (y0 /*- 0.5f*/) / _screenHeight;
		float xx1 = 2.0f * (x1 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy1 = 1.0f - 2.0f * (y1 /*- 0.5f*/) / _screenHeight;



		// top left

		vertices[0].position.x = xx0;
		vertices[0].position.y = yy0;
		vertices[0].position.z = 0;
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = colour1;

		// top right

		vertices[1].position.x = xx1;
		vertices[1].position.y = yy0;
		vertices[1].position.z = 0;
		vertices[1].texcoord = math::Vector2(1.0f, 0.0f);
		vertices[1].colour = colour1;

		// bottom left

		vertices[2].position.x = xx0;
		vertices[2].position.y = yy1;
		vertices[2].position.z = 0;
		vertices[2].texcoord = math::Vector2(0.0f, 1.0f);
		vertices[2].colour = colour2;

		// bottom right

		vertices[3].position.x = xx1;
		vertices[3].position.y = yy1; 
		vertices[3].position.z = 0;
		vertices[3].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[3].colour = colour2;

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		MeshIndexFormat indices[6] = {
			0, 1, 2,
			2, 1, 3
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// Per object buffer
		//
		/*auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		if (perObjectBuffer)
		{
			_perObjectBuffer._material.diffuseColour = math::Color(1,1,1,1);
			perObjectBuffer->Write(&_perObjectBuffer, sizeof(_perObjectBuffer));
		}*/

		// We use basic white texture
		//
		g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));

		g_pEnv->_graphicsDevice->SetInputLayout(_inputLayout);

		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->SetTexture2D(0, _basicWhiteTex.get());
		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		g_pEnv->_graphicsDevice->DrawIndexed(6);
	}

	void GuiRenderer::PushFillQuadVerticalGradient(int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour1, const math::Color& colour2)
	{
		PushFillQuadVerticalGradient(GetDrawList(), x, y, width, height, colour1, colour2);
	}

	void GuiRenderer::PushFillQuadVerticalGradient(DrawList* list, int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour1, const math::Color& colour2)
	{
		if (_scalingEnabled)
		{
			// Scale the EDGES, not position + size: truncating x and width separately
			// let quads that share an edge (rounded-rect slices, pill halves) land a
			// pixel apart when the window and backbuffer sizes differ (fullscreen).
			const int32_t sx0 = RX(x, _screenWidth);
			const int32_t sy0 = RY(y, _screenHeight);
			width = RX((x + width), _screenWidth) - sx0;
			height = RY((y + height), _screenHeight) - sy0;
			x = sx0;
			y = sy0;
		}

		list->_atlas.AddTexture(_basicWhiteTex.get());

		auto instanceBuffer = list->GetQuadBatch();

		float scaleX = (float)width / (float)_screenWidth;
		float scaleY = (float)height / (float)_screenHeight;

		auto centrePoint = PointToNdc(
			(float)x + ((float)width / 2.0f),
			(float)y + ((float)height / 2.0f));

		instanceBuffer->Render(
			_basicWhiteTex.get(),
			math::Vector2(centrePoint.x, centrePoint.y),
			math::Vector2(scaleX, scaleY),
			math::Vector2(0.0f, 0.0f),
			math::Vector2(1.0f, 1.0f),
			colour1,
			colour2,
			math::Matrix::Identity);
	}

	void GuiRenderer::Line(int32_t x1, int32_t y1, int32_t x2, int32_t y2, const math::Color& colour)
	{
		GuiVertex vertices[2];

		if (_scalingEnabled)
		{
			x1 = RX(x1, _screenWidth);
			y1 = RY(y1, _screenHeight);
			x2 = RX(x2, _screenWidth);
			y2 = RY(y2, _screenHeight);
		}

		vertices[0].position = PointToNdc(x1, y1);
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = colour;

		vertices[1].position = PointToNdc(x2, y2);
		vertices[1].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[1].colour = colour;

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		// Per object buffer
		//
		/*auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		if (perObjectBuffer)
		{
			_perObjectBuffer._material.diffuseColour = colour;
			perObjectBuffer->Write(&_perObjectBuffer, sizeof(_perObjectBuffer));
		}*/

		MeshIndexFormat indices[2] = {
			0, 1
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));

		g_pEnv->_graphicsDevice->SetInputLayout(_inputLayout);

		// We use basic white texture
		//
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetTexture2D(0, _basicWhiteTex.get());
		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::LineList);
		g_pEnv->_graphicsDevice->DrawIndexed(2);
	}

	void GuiRenderer::PushLine(int32_t x1, int32_t y1, int32_t x2, int32_t y2, const math::Color& colour)
	{
		GuiVertex vertices[2];

		if (_scalingEnabled)
		{
			x1 = RX(x1, _screenWidth);
			y1 = RY(y1, _screenHeight);
			x2 = RX(x2, _screenWidth);
			y2 = RY(y2, _screenHeight);
		}

		vertices[0].position = PointToNdc(x1, y1);
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = colour;

		vertices[1].position = PointToNdc(x2, y2);
		vertices[1].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[1].colour = colour;

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		// Per object buffer
		//
		/*auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		if (perObjectBuffer)
		{
			_perObjectBuffer._material.diffuseColour = colour;
			perObjectBuffer->Write(&_perObjectBuffer, sizeof(_perObjectBuffer));
		}*/

		MeshIndexFormat indices[2] = {
			0, 1
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// We use basic white texture
		//
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetTexture2D(0, _basicWhiteTex.get());
		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::LineList);
		g_pEnv->_graphicsDevice->DrawIndexed(2);
	}

	void GuiRenderer::Frame(int32_t x, int32_t y, int32_t width, int32_t height, int32_t thickness, const math::Color& colour)
	{
		if (thickness > 1)
		{
			FillQuad(x, y, width, thickness, colour); // top
			FillQuad(x + width, y, thickness, height + thickness, colour); // right
			FillQuad(x, y, thickness, height, colour); // left
			FillQuad(x, y + height, width, thickness, colour);
		}
		else
		{
			Line(x, y, x + width, y, colour); // top
			Line(x + width, y, x + width, y + height, colour); // right
			Line(x, y, x, y + height, colour); // left
			Line(x, y + height, x + width, y + height, colour); // bottom
		}
	}

	void GuiRenderer::PushFrame(int32_t x, int32_t y, int32_t width, int32_t height, int32_t thickness, const math::Color& colour)
	{
		//if (thickness > 1)
		{
			PushFillQuad(x, y, width, thickness, colour); // top
			PushFillQuad(x + width, y, thickness, height + thickness, colour); // right
			PushFillQuad(x, y, thickness, height, colour); // left
			PushFillQuad(x, y + height, width, thickness, colour);
		}
		//else
		//{
		//	Line(x, y, x + width, y, colour); // top
		//	Line(x + width, y, x + width, y + height, colour); // right
		//	Line(x, y, x, y + height, colour); // left
		//	Line(x, y + height, x + width, y + height, colour); // bottom
		//}
	}

	void GuiRenderer::FillTexturedQuad(ITexture2D* texture, int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour, float rotation)
	{
		if (_scalingEnabled)
		{
			// Scale the EDGES, not position + size: truncating x and width separately
			// let quads that share an edge (rounded-rect slices, pill halves) land a
			// pixel apart when the window and backbuffer sizes differ (fullscreen).
			const int32_t sx0 = RX(x, _screenWidth);
			const int32_t sy0 = RY(y, _screenHeight);
			width = RX((x + width), _screenWidth) - sx0;
			height = RY((y + height), _screenHeight) - sy0;
			x = sx0;
			y = sy0;
		}

		GuiVertex vertices[4];

		float x0 = (float)x;
		float y0 = (float)y;
		float x1 = x0 + (float)width;
		float y1 = y0 + (float)height;

		float xx0 = 2.0f * (x0 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy0 = 1.0f - 2.0f * (y0 /*- 0.5f*/) / _screenHeight;
		float xx1 = 2.0f * (x1 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy1 = 1.0f - 2.0f * (y1 /*- 0.5f*/) / _screenHeight;

		// top left

		vertices[0].position.x = xx0;
		vertices[0].position.y = yy0;
		vertices[0].position.z = 0;
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = colour;

		// top right

		vertices[1].position.x = xx1;
		vertices[1].position.y = yy0;
		vertices[1].position.z = 0;
		vertices[1].texcoord = math::Vector2(1.0f, 0.0f);
		vertices[1].colour = colour;

		// bottom left

		vertices[2].position.x = xx0;
		vertices[2].position.y = yy1;
		vertices[2].position.z = 0;
		vertices[2].texcoord = math::Vector2(0.0f, 1.0f);
		vertices[2].colour = colour;

		// bottom right

		vertices[3].position.x = xx1;
		vertices[3].position.y = yy1;
		vertices[3].position.z = 0;
		vertices[3].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[3].colour = colour;

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		MeshIndexFormat indices[6] = {
			0, 1, 2,
			2, 1, 3
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// Per object buffer
		//
		/*auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		if (perObjectBuffer)
		{
			_perObjectBuffer._material.diffuseColour = colour;
			perObjectBuffer->Write(&_perObjectBuffer, sizeof(_perObjectBuffer));
		}*/

		g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));

		g_pEnv->_graphicsDevice->SetInputLayout(_inputLayout);

		// We use basic white texture
		//
		g_pEnv->_graphicsDevice->SetTexture2D(texture);
		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->DrawIndexed(6);
	}

	void GuiRenderer::FillTexturedQuadWithShader(ITexture2D* texture, int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour, IShader* shader, float rotation)
	{
		if (!shader)
		{
			FillTexturedQuad(texture, x, y, width, height, colour, rotation);
			return;
		}

		auto previousShader = _activeBasicShader;
		_activeBasicShader = shader;
		FillTexturedQuad(texture, x, y, width, height, colour, rotation);
		_activeBasicShader = previousShader;
	}

	void GuiRenderer::FillTexturedQuad(ITexture2D* texture, int32_t x, int32_t y, int32_t width, int32_t height, math::Vector2 uv[2], const math::Color& colour, float rotation)
	{
		if (_scalingEnabled)
		{
			// Scale the EDGES, not position + size: truncating x and width separately
			// let quads that share an edge (rounded-rect slices, pill halves) land a
			// pixel apart when the window and backbuffer sizes differ (fullscreen).
			const int32_t sx0 = RX(x, _screenWidth);
			const int32_t sy0 = RY(y, _screenHeight);
			width = RX((x + width), _screenWidth) - sx0;
			height = RY((y + height), _screenHeight) - sy0;
			x = sx0;
			y = sy0;
		}

		GuiVertex vertices[4];

		float x0 = (float)x;
		float y0 = (float)y;
		float x1 = x0 + (float)width;
		float y1 = y0 + (float)height;

		float xx0 = 2.0f * (x0 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy0 = 1.0f - 2.0f * (y0 /*- 0.5f*/) / _screenHeight;
		float xx1 = 2.0f * (x1 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy1 = 1.0f - 2.0f * (y1 /*- 0.5f*/) / _screenHeight;

		// top left

		vertices[0].position.x = xx0;
		vertices[0].position.y = yy0;
		vertices[0].position.z = 0;
		vertices[0].texcoord = uv[0];
		vertices[0].colour = colour;

		// top right

		vertices[1].position.x = xx1;
		vertices[1].position.y = yy0;
		vertices[1].position.z = 0;
		vertices[1].texcoord = math::Vector2(uv[1].x, uv[0].y);
		vertices[1].colour = colour;

		// bottom left

		vertices[2].position.x = xx0;
		vertices[2].position.y = yy1;
		vertices[2].position.z = 0;
		vertices[2].texcoord = math::Vector2(uv[0].x, uv[1].y);
		vertices[2].colour = colour;

		// bottom right

		vertices[3].position.x = xx1;
		vertices[3].position.y = yy1;
		vertices[3].position.z = 0;
		vertices[3].texcoord = uv[1];
		vertices[3].colour = colour;

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		MeshIndexFormat indices[6] = {
			0, 1, 2,
			2, 1, 3
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// Per object buffer
		//
		/*auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		if (perObjectBuffer)
		{
			_perObjectBuffer._material.diffuseColour = colour;
			perObjectBuffer->Write(&_perObjectBuffer, sizeof(_perObjectBuffer));
		}*/

		g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));

		g_pEnv->_graphicsDevice->SetInputLayout(_inputLayout);

		// We use basic white texture
		//
		g_pEnv->_graphicsDevice->SetTexture2D(texture);
		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->DrawIndexed(6);
	}

	void GuiRenderer::FillTexturedQuadWithShader(ITexture2D* texture, int32_t x, int32_t y, int32_t width, int32_t height, math::Vector2 uv[2], const math::Color& colour, IShader* shader, float rotation)
	{
		if (!shader)
		{
			FillTexturedQuad(texture, x, y, width, height, uv, colour, rotation);
			return;
		}

		auto previousShader = _activeBasicShader;
		_activeBasicShader = shader;
		FillTexturedQuad(texture, x, y, width, height, uv, colour, rotation);
		_activeBasicShader = previousShader;
	}

	void GuiRenderer::PushFillTexturedQuad(ITexture2D* texture, int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour, float rotation)
	{
		PushFillTexturedQuad(GetDrawList(), texture, x, y, width, height, colour, rotation);
	}

	void GuiRenderer::PushFillTexturedQuad(DrawList* list, ITexture2D* texture, int32_t x, int32_t y, int32_t width, int32_t height, const math::Color& colour, float rotation)
	{
		if (!texture)
			return;

		if (_scalingEnabled)
		{
			// Scale the EDGES, not position + size: truncating x and width separately
			// let quads that share an edge (rounded-rect slices, pill halves) land a
			// pixel apart when the window and backbuffer sizes differ (fullscreen).
			const int32_t sx0 = RX(x, _screenWidth);
			const int32_t sy0 = RY(y, _screenHeight);
			width = RX((x + width), _screenWidth) - sx0;
			height = RY((y + height), _screenHeight) - sy0;
			x = sx0;
			y = sy0;
		}

		/*if (rotation != 0.0f)
		{
			float hw = (float)width * 0.5f;
			float hh = (float)height * 0.5f;

			float cx = (float)x + hw;
			float cy = (float)y + hh;

			x = cx + cos(ToRadian(rotation)) * hw;
			y = cy - sin(ToRadian(rotation)) * hh;
		}*/

		list->_atlas.AddTexture(texture);

		float x0 = (float)x;
		float y0 = (float)y;
		float x1 = x0 + (float)width;
		float y1 = y0 + (float)height;

		auto instanceBuffer = list->GetQuadBatch();

		float scaleX = (float)width / (float)_screenWidth;
		float scaleY = (float)height / (float)_screenHeight;

		auto centrePoint = PointToNdc(
			(float)x + ((float)width / 2.0f),
			(float)y + ((float)height / 2.0f));

		auto rotMat = rotation != 0.0f ? math::Matrix::CreateRotationZ(ToRadian(rotation)) : math::Matrix::Identity;

		instanceBuffer->Render(
			texture,
			math::Vector2(centrePoint.x, centrePoint.y),
			math::Vector2(scaleX, scaleY),
			math::Vector2(0.0f, 0.0f),
			math::Vector2(1.0f, 1.0f),
			colour,
			rotMat);
	}

	void GuiRenderer::FullScreenTexturedQuad(ITexture2D* texture)
	{
		GuiVertex vertices[4];

		float x0 = 0.0f;
		float y0 = 0.0f;
		float x1 = x0 + (float)_screenWidth;
		float y1 = y0 + (float)_screenHeight;

		float xx0 = 2.0f * (x0 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy0 = 1.0f - 2.0f * (y0 /*- 0.5f*/) / _screenHeight;
		float xx1 = 2.0f * (x1 /*- 0.5f*/) / _screenWidth - 1.0f;
		float yy1 = 1.0f - 2.0f * (y1 /*- 0.5f*/) / _screenHeight;

		// top left

		vertices[0].position.x = xx0;
		vertices[0].position.y = yy0;
		vertices[0].position.z = 0;
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = math::Color(1, 1, 1, 1);

		// top right

		vertices[1].position.x = xx1;
		vertices[1].position.y = yy0;
		vertices[1].position.z = 0;
		vertices[1].texcoord = math::Vector2(1.0f, 0.0f);
		vertices[1].colour = math::Color(1, 1, 1, 1);

		// bottom left

		vertices[2].position.x = xx0;
		vertices[2].position.y = yy1;
		vertices[2].position.z = 0;
		vertices[2].texcoord = math::Vector2(0.0f, 1.0f);
		vertices[2].colour = math::Color(1, 1, 1, 1);

		// bottom right

		vertices[3].position.x = xx1;
		vertices[3].position.y = yy1;
		vertices[3].position.z = 0;
		vertices[3].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[3].colour = math::Color(1, 1, 1, 1);

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		MeshIndexFormat indices[6] = {
			0, 1, 2,
			2, 1, 3
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// Per object buffer
		//
		/*auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		if (perObjectBuffer)
		{
			_perObjectBuffer._material.diffuseColour = math::Color(1,1,1,1);
			perObjectBuffer->Write(&_perObjectBuffer, sizeof(_perObjectBuffer));
		}*/

		// We use basic white texture
		//
		if(texture)
			g_pEnv->_graphicsDevice->SetTexture2D(texture);

		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->DrawIndexed(6);
	}

	void GuiRenderer::HalfScreenTexturedQuad(ITexture2D* texture)
	{
		GuiVertex vertices[4];

		float width = (float)_screenWidth * 0.5f;
		float height = (float)_screenHeight * 0.5f;

		float x0 = 0.0f;
		float y0 = 0.0f;
		float x1 = x0 + (float)width;
		float y1 = y0 + (float)height;

		float xx0 = 2.0f * (x0 /*- 0.5f*/) / width - 1.0f;
		float yy0 = 1.0f - 2.0f * (y0 /*- 0.5f*/) / height;
		float xx1 = 2.0f * (x1 /*- 0.5f*/) / width - 1.0f;
		float yy1 = 1.0f - 2.0f * (y1 /*- 0.5f*/) / height;

		// top left

		vertices[0].position.x = xx0;
		vertices[0].position.y = yy0;
		vertices[0].position.z = 0;
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = math::Color(1, 1, 1, 1);

		// top right

		vertices[1].position.x = xx1;
		vertices[1].position.y = yy0;
		vertices[1].position.z = 0;
		vertices[1].texcoord = math::Vector2(1.0f, 0.0f);
		vertices[1].colour = math::Color(1, 1, 1, 1);

		// bottom left

		vertices[2].position.x = xx0;
		vertices[2].position.y = yy1;
		vertices[2].position.z = 0;
		vertices[2].texcoord = math::Vector2(0.0f, 1.0f);
		vertices[2].colour = math::Color(1, 1, 1, 1);

		// bottom right

		vertices[3].position.x = xx1;
		vertices[3].position.y = yy1;
		vertices[3].position.z = 0;
		vertices[3].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[3].colour = math::Color(1, 1, 1, 1);

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		MeshIndexFormat indices[6] = {
			0, 1, 2,
			2, 1, 3
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// Per object buffer
		//
		//auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		//if (perObjectBuffer)
		//{
		//	PerObjectBuffer bufferData;
		//	//bufferData._material.diffuseColour = colour;
		//	perObjectBuffer->Write(&bufferData, sizeof(bufferData));
		//}

		// We use basic white texture
		//
		if (texture)
			g_pEnv->_graphicsDevice->SetTexture2D(texture);

		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->DrawIndexed(6);
	}

	void GuiRenderer::DoubleScreenTexturedQuad(ITexture2D* texture)
	{
		GuiVertex vertices[4];

		float width = (float)_screenWidth * 2.0f;
		float height = (float)_screenHeight * 2.0f;

		float x0 = 0.0f;
		float y0 = 0.0f;
		float x1 = x0 + (float)width;
		float y1 = y0 + (float)height;

		float xx0 = 2.0f * (x0 /*- 0.5f*/) / width - 1.0f;
		float yy0 = 1.0f - 2.0f * (y0 /*- 0.5f*/) / height;
		float xx1 = 2.0f * (x1 /*- 0.5f*/) / width - 1.0f;
		float yy1 = 1.0f - 2.0f * (y1 /*- 0.5f*/) / height;

		// top left

		vertices[0].position.x = xx0;
		vertices[0].position.y = yy0;
		vertices[0].position.z = 0;
		vertices[0].texcoord = math::Vector2(0.0f, 0.0f);
		vertices[0].colour = math::Color(1, 1, 1, 1);

		// top right

		vertices[1].position.x = xx1;
		vertices[1].position.y = yy0;
		vertices[1].position.z = 0;
		vertices[1].texcoord = math::Vector2(1.0f, 0.0f);
		vertices[1].colour = math::Color(1, 1, 1, 1);

		// bottom left

		vertices[2].position.x = xx0;
		vertices[2].position.y = yy1;
		vertices[2].position.z = 0;
		vertices[2].texcoord = math::Vector2(0.0f, 1.0f);
		vertices[2].colour = math::Color(1, 1, 1, 1);

		// bottom right

		vertices[3].position.x = xx1;
		vertices[3].position.y = yy1;
		vertices[3].position.z = 0;
		vertices[3].texcoord = math::Vector2(1.0f, 1.0f);
		vertices[3].colour = math::Color(1, 1, 1, 1);

		_vertexBuffer->SetVertexData((uint8_t*)vertices, sizeof(vertices));

		MeshIndexFormat indices[6] = {
			0, 1, 2,
			2, 1, 3
		};

		_indexBuffer->SetIndexData((uint8_t*)indices, sizeof(indices));

		// Per object buffer
		//
		//auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);

		//if (perObjectBuffer)
		//{
		//	PerObjectBuffer bufferData = {};
		//	//bufferData._material.diffuseColour = colour;
		//	perObjectBuffer->Write(&bufferData, sizeof(bufferData));
		//}

		// We use basic white texture
		//
		if (texture)
			g_pEnv->_graphicsDevice->SetTexture2D(texture);

		g_pEnv->_graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		g_pEnv->_graphicsDevice->SetVertexBuffer(0, _vertexBuffer);
		g_pEnv->_graphicsDevice->SetIndexBuffer(_indexBuffer);
		g_pEnv->_graphicsDevice->DrawIndexed(6);
	}

	void GuiRenderer::FullScreenTexturedQuad(ITexture2D* texture, IShader* shader)
	{
		if (shader)
		{
			g_pEnv->_graphicsDevice->SetPixelShader(shader->GetShaderStage(ShaderStage::PixelShader));
			g_pEnv->_graphicsDevice->SetVertexShader(shader->GetShaderStage(ShaderStage::VertexShader));

			FullScreenTexturedQuad(texture);

			// restore the shaders
			//
			g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));
			g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		}
		else
		{
			FullScreenTexturedQuad(texture);
		}
	}

	void GuiRenderer::HalfScreenTexturedQuad(ITexture2D* texture, IShader* shader)
	{
		if (shader)
		{
			g_pEnv->_graphicsDevice->SetPixelShader(shader->GetShaderStage(ShaderStage::PixelShader));
			g_pEnv->_graphicsDevice->SetVertexShader(shader->GetShaderStage(ShaderStage::VertexShader));

			HalfScreenTexturedQuad(texture);

			// restore the shaders
			//
			g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));
			g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		}
		else
		{
			HalfScreenTexturedQuad(texture);
		}
	}

	void GuiRenderer::DoubleScreenTexturedQuad(ITexture2D* texture, IShader* shader)
	{
		if (shader)
		{
			g_pEnv->_graphicsDevice->SetPixelShader(shader->GetShaderStage(ShaderStage::PixelShader));
			g_pEnv->_graphicsDevice->SetVertexShader(shader->GetShaderStage(ShaderStage::VertexShader));

			HalfScreenTexturedQuad(texture);

			// restore the shaders
			//
			g_pEnv->_graphicsDevice->SetPixelShader(_activeBasicShader->GetShaderStage(ShaderStage::PixelShader));
			g_pEnv->_graphicsDevice->SetVertexShader(_activeBasicShader->GetShaderStage(ShaderStage::VertexShader));
		}
		else
		{
			HalfScreenTexturedQuad(texture);
		}
	}

	math::Vector4 GuiRenderer::PointToNdc(int x, int y)
	{
		return PointToNdc((float)x, (float)y);
	}

	math::Vector4 GuiRenderer::PointToNdc(float x, float y)
	{
		math::Vector4 p;

		float cx = (float)_screenWidth;
		float cy = (float)_screenHeight;

		p.x = 2.0f * x / cx - 1.0f;
		p.y = 1.0f - 2.0f * y / cy;

		p.z = 0.0f;// z;

		return p;
	}

	void GuiRenderer::PrintText(IFontResource* font, uint8_t fontSize, int32_t x, int32_t y, const math::Color& colour, uint8_t align, const std::wstring& text)
	{
		PrintText(font, fontSize, x, y, colour, align, text, TextEffectSettings());
	}

	void GuiRenderer::PrintText(IFontResource* font, uint8_t fontSize, int32_t x, int32_t y, const math::Color& colour, uint8_t align, const std::wstring& text, const TextEffectSettings& effects)
	{
		if (!font || text.empty())
			return;

		if (font->HasFontSize(fontSize) == false)
			return;

		ResolveTextOrigin(font, fontSize, align, text, x, y);
		DrawTextRun(font, fontSize, x, y, colour, text, effects);
	}

	void GuiRenderer::PushPrintText(IFontResource* font, uint8_t fontSize, int32_t x, int32_t y, const math::Color& colour, uint8_t align, const std::wstring& text)
	{
		PushPrintText(GetDrawList(), font, fontSize, x, y, colour, align, text, TextEffectSettings());
	}

	void GuiRenderer::PushPrintText(IFontResource* font, uint8_t fontSize, int32_t x, int32_t y, const math::Color& colour, uint8_t align, const std::wstring& text, const TextEffectSettings& effects)
	{
		PushPrintText(GetDrawList(), font, fontSize, x, y, colour, align, text, effects);
	}

	void GuiRenderer::PushScissorRect(const RECT& rect)
	{
		PushScissorRect(GetDrawList(), rect);
	}

	void GuiRenderer::PushScissorRect(DrawList* list, const RECT& rect)
	{
		if (list)
		{
			//list->_scissorRects.push_back(rect);
		}
	}

	void GuiRenderer::PushPrintText(DrawList* list, IFontResource* font, uint8_t fontSize, int32_t x, int32_t y, const math::Color& colour, uint8_t align, const std::wstring& text)
	{
		PushPrintText(list, font, fontSize, x, y, colour, align, text, TextEffectSettings());
	}

	void GuiRenderer::PushPrintText(DrawList* list, IFontResource* font, uint8_t fontSize, int32_t x, int32_t y, const math::Color& colour, uint8_t align, const std::wstring& text, const TextEffectSettings& effects)
	{
		if (!list || !font || text.empty())
			return;

		if (font->HasFontSize(fontSize) == false)
			return;

		ResolveTextOrigin(font, fontSize, align, text, x, y);

		// Deferred to ListDraw, in order with the list's quads.
		GuiTextRun run;
		run.font = font;
		run.fontSize = fontSize;
		run.x = x;
		run.y = y;
		run.colour = colour;
		run.text = text;
		run.effects = effects;

		list->AddTextRun(std::move(run));
	}

	void GuiRenderer::ResolveTextOrigin(IFontResource* font, uint8_t fontSize, uint8_t align, const std::wstring& text, int32_t& x, int32_t& y)
	{
		if (align != 0)
		{
			int32_t textw, texth;
			font->MeasureText(fontSize, text, textw, texth);

			if ((align & FontAlign::CentreLR) != 0)
				x -= textw / 2;

			if ((align & FontAlign::CentreUD) != 0)
				y -= texth / 2;

			if ((align & FontAlign::Right) != 0)
				x -= textw;
		}

		if (_scalingEnabled)
		{
			x = RX(x, _screenWidth);
			y = RY(y, _screenHeight);
		}
	}

	void GuiRenderer::DrawTextRun(IFontResource* font, uint8_t fontSize, int32_t x, int32_t y, const math::Color& colour, const std::wstring& text, const TextEffectSettings& effects)
	{
		if (!font || text.empty() || !_activeTextShader || !_textEffectBuffer || !_textInstance)
			return;

		bool drawShadow = effects.Has(TextEffectFlags::Shadow) && effects.shadowColour.w > 0.0f;
		bool drawOutline = effects.Has(TextEffectFlags::Outline) && effects.outlineThickness > 0.0f && effects.outlineColour.w > 0.0f;
		bool drawGlow = effects.Has(TextEffectFlags::Glow) && effects.glowRadius > 0.0f && effects.glowColour.w > 0.0f;
		const bool gradient = effects.Has(TextEffectFlags::Gradient);

		// Outline, glow and soft shadows read the glyph distance field. A font size builds
		// it the first time a draw needs it; that replaces the atlas texture, so it has to
		// happen before GetAtlas() below. Hard shadows and plain text only need coverage.
		float spread = 0.0f;
		if ((drawOutline || drawGlow || (drawShadow && effects.shadowSoftness > 0.0f)) && font->EnsureDistanceField(fontSize))
			spread = static_cast<float>(font->GetDistanceFieldSpread(fontSize));

		// The field is clamped spread px from the glyph edge, so effects reach at most
		// spread - 1 px past it (outline first, then glow / shadow blur on top).
		const float reach = std::max(spread - 1.0f, 0.0f);
		const float outlineWidth = drawOutline ? std::min(effects.outlineThickness, reach) : 0.0f;
		drawOutline = outlineWidth > 0.0f;

		const float glowRadius = drawGlow ? std::min(effects.glowRadius, reach - outlineWidth) : 0.0f;
		drawGlow = glowRadius >= 0.5f;

		const float shadowSoftness = (drawShadow && spread > 0.0f) ?
			std::clamp(effects.shadowSoftness, 0.0f, std::max(reach - outlineWidth - 0.5f, 0.0f)) : 0.0f;
		const bool hardShadow = outlineWidth <= 0.0f && shadowSoftness <= 0.0f;

		auto atlas = font->GetAtlas(fontSize);
		if (!atlas || atlas->GetWidth() == 0 || atlas->GetHeight() == 0)
			return;

		const float invAtlasWidth = 1.0f / static_cast<float>(atlas->GetWidth());
		const float invAtlasHeight = 1.0f / static_cast<float>(atlas->GetHeight());

		// Glyph cells already include the outline/glow reach (their padding). A shadow
		// offset moves ink outside the cell, so grow every quad towards the offset.
		const float shadowX = drawShadow ? effects.shadowOffsetX : 0.0f;
		const float shadowY = drawShadow ? effects.shadowOffsetY : 0.0f;
		const int32_t growLeft = static_cast<int32_t>(std::ceil(std::max(-shadowX, 0.0f)));
		const int32_t growRight = static_cast<int32_t>(std::ceil(std::max(shadowX, 0.0f)));
		const int32_t growTop = static_cast<int32_t>(std::ceil(std::max(-shadowY, 0.0f)));
		const int32_t growBottom = static_cast<int32_t>(std::ceil(std::max(shadowY, 0.0f)));

		const math::Color bottomColour = gradient ? effects.gradientColour : colour;
		const float screenWidth = static_cast<float>(_screenWidth);
		const float screenHeight = static_cast<float>(_screenHeight);

		_textInstance->Start();

		const int32_t lineStartX = x;
		int32_t penX = x;
		int32_t lineTop = y;
		int32_t lineHeight = fontSize;

		for (auto ch : text)
		{
			if (ch == '\n')
			{
				penX = lineStartX;
				lineTop += lineHeight;
				continue;
			}

			auto glyph = font->GetGlyphFromChar(fontSize, ch);
			if (!glyph)
				continue;

			if (glyph->totalHeight > 0)
				lineHeight = glyph->totalHeight;

			if (glyph->width > 0 && glyph->height > 0)
			{
				// Quads stay 1:1 with atlas texels on whole pixels, so plain text samples
				// texel centres exactly as before.
				const float quadX = static_cast<float>(penX + glyph->offsetX - growLeft);
				const float quadY = static_cast<float>(lineTop + glyph->offsetY - growTop);
				const float quadW = static_cast<float>(glyph->width + growLeft + growRight);
				const float quadH = static_cast<float>(glyph->height + growTop + growBottom);

				const RECT& cellRect = glyph->atlasRect;

				const math::Vector2 uv0(
					static_cast<float>(cellRect.left - growLeft) * invAtlasWidth,
					static_cast<float>(cellRect.top - growTop) * invAtlasHeight);
				const math::Vector2 uv1(
					static_cast<float>(cellRect.right + growRight) * invAtlasWidth,
					static_cast<float>(cellRect.bottom + growBottom) * invAtlasHeight);

				// The glyph's own cell, inset to texel centres: the shader clamps every
				// sample to it so the linear filter never reads a neighbouring glyph.
				// Travels in the first row of the instance's rotation matrix.
				math::Matrix cell = math::Matrix::Identity;
				cell._11 = (static_cast<float>(cellRect.left) + 0.5f) * invAtlasWidth;
				cell._12 = (static_cast<float>(cellRect.top) + 0.5f) * invAtlasHeight;
				cell._13 = (static_cast<float>(cellRect.right) - 0.5f) * invAtlasWidth;
				cell._14 = (static_cast<float>(cellRect.bottom) - 0.5f) * invAtlasHeight;

				// The gradient spans the line box; quads that poke out of it extrapolate
				// (the shader saturates the colour).
				math::Color quadTopColour = colour;
				math::Color quadBottomColour = colour;
				if (gradient && lineHeight > 0)
				{
					const float lineTopF = static_cast<float>(lineTop);
					const float invLineHeight = 1.0f / static_cast<float>(lineHeight);
					quadTopColour = LerpColour(colour, bottomColour, (quadY - lineTopF) * invLineHeight);
					quadBottomColour = LerpColour(colour, bottomColour, (quadY + quadH - lineTopF) * invLineHeight);
				}

				const auto centre = PointToNdc(quadX + quadW * 0.5f, quadY + quadH * 0.5f);

				_textInstance->Render(
					atlas,
					math::Vector2(centre.x, centre.y),
					math::Vector2(quadW / screenWidth, quadH / screenHeight),
					uv0,
					uv1,
					quadTopColour,
					quadBottomColour,
					cell);
			}

			penX += (glyph->advanceX >> 6);
		}

		const uint32_t glyphCount = static_cast<uint32_t>(_textInstance->GetSize());
		if (glyphCount == 0)
			return;

		auto gfxDevice = g_pEnv->_graphicsDevice;

		gfxDevice->SetVertexShader(_activeTextShader->GetShaderStage(ShaderStage::VertexShader));
		gfxDevice->SetPixelShader(_activeTextShader->GetShaderStage(ShaderStage::PixelShader));
		gfxDevice->SetInputLayout(_instancedInputLayout);
		gfxDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
		gfxDevice->SetIndexBuffer(_instancedIndexBuffer);
		gfxDevice->SetVertexBuffer(0, _instancedVertexBuffer);

		// Uploads the glyph instances once and binds them to vertex slot 1.
		_textInstance->Finish();

		TextEffectConstants constants = {};
		constants.params0 = math::Vector4(0.0f, spread, outlineWidth, glowRadius);
		constants.params1 = math::Vector4(shadowX * invAtlasWidth, shadowY * invAtlasHeight, shadowSoftness, hardShadow ? 1.0f : 0.0f);

		// One instanced draw per active layer, back to front, so every glyph's shadow
		// sits under every glyph's glow, outline and fill.
		auto drawLayer = [&](TextLayer layer, const math::Color& layerColour)
		{
			constants.layerColour = layerColour;
			constants.params0.x = static_cast<float>(layer);

			_textEffectBuffer->Write(&constants, sizeof(constants));
			gfxDevice->SetConstantBufferPS(TextEffectConstantSlot, _textEffectBuffer);

			// Draws unbind pixel-shader resources, so the atlas is bound per layer.
			gfxDevice->SetTexture2D(atlas);
			gfxDevice->DrawIndexedInstanced(6, glyphCount);
		};

		if (drawShadow)
			drawLayer(TextLayerShadow, effects.shadowColour);

		if (drawGlow)
			drawLayer(TextLayerGlow, effects.glowColour);

		if (drawOutline)
			drawLayer(TextLayerOutline, effects.outlineColour);

		drawLayer(TextLayerFill, colour);

		gfxDevice->SetConstantBufferPS(TextEffectConstantSlot, nullptr);
	}
}
