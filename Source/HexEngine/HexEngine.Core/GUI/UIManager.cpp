
#include "UIManager.hpp"
#include "Elements/UiDraw.hpp"
#include <algorithm>
#include "Elements\Dialog.hpp"
#include "../Environment/IEnvironment.hpp"
#include "../Scene/SceneManager.hpp"
#include "../Environment/LogFile.hpp"
#include <algorithm>
#include <unordered_set>

namespace HexEngine
{
	UIManager::UIManager()
	{		
	}

	UIManager::~UIManager()
	{
		g_pEnv->_inputSystem->RemoveInputListener(this);

		SAFE_UNLOAD(_blurredBackground);
		SAFE_DELETE(_blurEffect);
	}

	void UIManager::Create(uint32_t width, uint32_t height)
	{
		g_pEnv->_inputSystem->AddInputListener(this, InputEventMaskAllDesktop);

		// Set the default style
		//
		//Style::CreateDefaultStyle(Element::style);

		_width = width;
		_height = height;

		_rootElement = new Element(nullptr, Point(), Point(_width, _height));

		
	}

	void UIManager::Resize(uint32_t width, uint32_t height)
	{
		float widthScale = (float)_width / (float)width;
		float heightScale = (float)_height / (float)height ;

		ForEachElement([widthScale, heightScale](Element* element) {

			const auto& oldSize = element->GetSize();
			Point newSize;
			newSize.x = (int32_t)((float)oldSize.x * widthScale);
			newSize.y = (int32_t)((float)oldSize.y * heightScale);

			//element->SetSize(newSize);
			});

		_height = height;
		_width = width;

		if (_blurredBackground)
		{
			SAFE_DELETE(_blurredBackground);

			_blurredBackground = g_pEnv->_graphicsDevice->CreateTexture(g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera()->GetRenderTarget());
		}
	}

	void UIManager::EnableBackgroundBlur(bool enable)
	{
		_backgroundBlurEnabled = enable;
	}

	void UIManager::BlurBackbuffer()
	{
		std::vector<ITexture2D*> currentRT;

		g_pEnv->_graphicsDevice->GetRenderTargets(currentRT);

		if (_blurredBackground == nullptr)
		{
			_blurredBackground = g_pEnv->_graphicsDevice->CreateTexture(g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera()->GetRenderTarget());
		}

		_blurredBackground->ClearRenderTargetView(math::Color(0));

		if (_blurEffect == nullptr)
		{
			_blurEffect = new BlurEffect(_blurredBackground, BlurType::Gaussian, 6);
		}

		GFX_PERF_BEGIN(0xFFFFFFFF, L"Background Blur");
		{
			g_pEnv->_sceneManager->GetCurrentScene()->GetMainCamera()->GetRenderTarget()->CopyTo(_blurredBackground);

			_blurEffect->Render(&_renderer, true);

			g_pEnv->_graphicsDevice->SetRenderTargets(currentRT);
		}
		GFX_PERF_END();
	}

	void UIManager::Render()
	{
		if (_backgroundBlurEnabled)
			BlurBackbuffer();

		HandleDeletions();

		//renderer->EnableScaling(true);

		_tooltipCandidate = nullptr;
		RenderElement(_rootElement, GetRenderer());
		RenderTooltip(GetRenderer());

		//renderer->EnableScaling(false);		
	}

	ITexture2D* UIManager::GetBlurredBackground() const
	{
		return _blurredBackground;
	}

	void UIManager::Update(float frameTime)
	{
		HandleDeletions();
	}

	void UIManager::HandleDeletions()
	{
		std::unique_lock lock(_lock);
		std::unordered_set<Element*> deletedThisPass;

		while (_pendingDeletion.size() > 0)
		{
			Element* deletion = _pendingDeletion.front();
			_pendingDeletion.erase(_pendingDeletion.begin());

			if (deletion == nullptr)
				continue;

			if (deletedThisPass.find(deletion) != deletedThisPass.end())
				continue;

			deletedThisPass.insert(deletion);

			if (deletion->GetParent())
				deletion->GetParent()->OnRemoveChild(deletion);

			SAFE_DELETE(deletion);
		}
	}

	void UIManager::Lock()
	{
		_lock.lock();
	}

	void UIManager::Unlock()
	{
		_lock.unlock();
	}

	//void UIManager::HandleDeletetionImpl(Element* element)
	//{
	//	if (element->WantsDeletion())
	//	{
	//		delete element;
	//	}

	//	for (uint32_t i = 0; i < element->GetChildren().size(); ++i)
	//	{
	//		auto it = element->GetChildren().at(i);

	//		HandleDeletetionImpl(it);
	//	}
	//}

	Element* UIManager::GetRootElement() const
	{
		return _rootElement;
	}

	void UIManager::RenderElement(Element* element, GuiRenderer* renderer)
	{
		if (element->IsEnabled() == false || element->WantsDeletion() == true)
			return;

		element->PreRender(renderer, _width, _height);
		element->Render(renderer, _width, _height);	
		element->PostRender(renderer, _width, _height);

		// Later elements draw on top, so the last hovered one wins.
		if (!element->GetTooltip().empty() && element->IsMouseOver(true))
			_tooltipCandidate = element;

		for (auto& child : element->GetChildren())
		{
			RenderElement(child, renderer);
		}

		element->PostRenderChildren(renderer, _width, _height);
	}

	void UIManager::RenderTooltip(GuiRenderer* renderer)
	{
		constexpr uint64_t kDelayMs = 450;
		constexpr int32_t kPadX = 7;
		constexpr int32_t kPadY = 4;
		constexpr int32_t kCursorOffsetX = 12;
		constexpr int32_t kCursorOffsetY = 20;

		if (_tooltipCandidate != _tooltipElement)
		{
			_tooltipElement = _tooltipCandidate;
			_tooltipSince = GetTickCount64();
		}

		if (_tooltipElement == nullptr || GetTickCount64() - _tooltipSince < kDelayMs)
			return;

		// Not while a button is held (dragging, scrubbing).
		if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 || (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0)
			return;

		const std::wstring& text = _tooltipElement->GetTooltip();
		auto* font = renderer->_style.font.get();
		int32_t textW = 0, textH = 0;
		font->MeasureText((uint8_t)Style::FontSize::Tiny, text, textW, textH);

		int32_t mx = 0, my = 0;
		g_pEnv->_inputSystem->GetMousePosition(mx, my);

		const int32_t w = textW + kPadX * 2;
		const int32_t h = std::max(textH, 14) + kPadY * 2;
		int32_t x = mx + kCursorOffsetX;
		int32_t y = my + kCursorOffsetY;
		if (x + w > (int32_t)_width - 4)
			x = std::max(4, (int32_t)_width - 4 - w);
		if (y + h > (int32_t)_height - 4)
			y = my - h - 6;	// above the cursor near the bottom edge

		UiDraw::FloatingPanel(renderer, x, y, w, h, Palette::Surface4);
		renderer->PrintText(font, (uint8_t)Style::FontSize::Tiny, x + kPadX, y + h / 2, Palette::TextPrimary, FontAlign::CentreUD, text);
	}

	bool UIManager::OnInputEvent(InputEvent event, InputData* data)
	{
		HandleDeletions();

		return SendInputToElement(_rootElement, event, data);
	}

	bool UIManager::SendInputToElement(Element* element, InputEvent event, InputData* data)
	{
		if (element->WantsDeletion())
			return false;

		if (!element->IsEnabled())
			return true;

		std::vector<Element*> childrenReversed = element->GetChildren();
		std::reverse(childrenReversed.begin(), childrenReversed.end());

		for (auto& child : childrenReversed)
		{
			if (SendInputToElement(child, event, data) == false)
				return false;
		}

		if (element->OnInputEvent(event, data))
		{
			if(event == InputEvent::KeyDown && data->KeyDown.key == VK_RETURN)
				LOG_DEBUG("Element '%s', handled input", typeid(*element).name());

			return false;
		}

		return true;
	}

	void UIManager::ForEachElement(std::function<void(Element*)> doAction)
	{
		ForEachElementImpl(_rootElement, doAction);
	}

	void UIManager::ForEachElementImpl(Element* element, std::function<void(Element*)> doAction)
	{
		doAction(element);

		for (auto& child : element->GetChildren())
			ForEachElementImpl(child, doAction);
	}

	void UIManager::SetInputFocus(Element* element)
	{
		ForEachElement([](Element* e) {
			e->SetHasInputFocus(false);
			});

		element->SetHasInputFocus(true);
		_inputFocs = element;
	}

	Element* UIManager::GetInputFocus() const
	{
		return _inputFocs;
	}

	void UIManager::MarkForDeletion(Element* element)
	{
		std::unique_lock lock(_lock);

		if (element == nullptr)
			return;

		if (_inputFocs == element)
			_inputFocs = nullptr;
		if (_tooltipElement == element)
			_tooltipElement = nullptr;
		if (_tooltipCandidate == element)
			_tooltipCandidate = nullptr;

		if (std::find(_pendingDeletion.begin(), _pendingDeletion.end(), element) == _pendingDeletion.end())
		{
			_pendingDeletion.push_back(element);
		}
	}

	uint32_t UIManager::GetWidth() const
	{
		return _width;
	}

	uint32_t UIManager::GetHeight() const
	{
		return _height;
	}

	GuiRenderer* UIManager::GetRenderer()
	{
		return &_renderer;
	}
}
