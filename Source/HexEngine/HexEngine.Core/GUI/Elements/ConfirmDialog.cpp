#include "ConfirmDialog.hpp"
#include "../GuiRenderer.hpp"
#include "../UIManager.hpp"

namespace HexEngine
{
	namespace
	{
		constexpr int32_t kPadding = 20;
		constexpr int32_t kLineHeight = 20;
		constexpr int32_t kButtonHeight = 26;
		constexpr int32_t kButtonGap = 8;
		constexpr int32_t kMinButtonWidth = 96;
		constexpr Style::FontSize kFont = Style::FontSize::Small;

		int32_t MeasureWidth(GuiRenderer* renderer, const std::wstring& text)
		{
			int32_t w = 0, h = 0;
			if (renderer != nullptr && !text.empty())
				renderer->_style.font->MeasureText((int32_t)kFont, text, w, h);
			return w;
		}
	}

	ConfirmDialog* ConfirmDialog::Show(const std::wstring& title, const std::wstring& message, const Options& options, OnResult onResult)
	{
		auto& ui = g_pEnv->GetUIManager();
		ConfirmDialog* dlg = new ConfirmDialog(ui.GetRootElement(), Point(), title, message, options, onResult);

		uint32_t screenW = 0, screenH = 0;
		g_pEnv->GetScreenSize(screenW, screenH);
		const Point size = dlg->GetSize();
		dlg->SetPosition(Point((int32_t)screenW / 2 - size.x / 2, (int32_t)screenH / 2 - size.y / 2));

		dlg->BringToFront();
		return dlg;
	}

	ConfirmDialog::ConfirmDialog(Element* parent, const Point& position, const std::wstring& title, const std::wstring& message, const Options& options, OnResult onResult) :
		Dialog(parent, position, Point(options.width, 100), title),
		_options(options),
		_onResult(onResult)
	{
		GuiRenderer* renderer = g_pEnv->GetUIManager().GetRenderer();
		const int32_t titleHeight = renderer != nullptr ? renderer->_style.win_title_height : 24;

		_lines = WrapMessage(renderer, message, _options.width - kPadding * 2);

		const int32_t textHeight = (int32_t)_lines.size() * kLineHeight;
		const int32_t contentHeight = kPadding + textHeight + kPadding + kButtonHeight + kPadding;
		SetSize(Point(_options.width, titleHeight + contentHeight));

		// Buttons bottom-right: [cancel] [confirm]. Positions are relative to
		// the content area (Dialog::GetAbsolutePosition skips the title bar).
		const int32_t confirmW = std::max(kMinButtonWidth, MeasureWidth(renderer, _options.confirmLabel) + 40);
		const int32_t cancelW = std::max(kMinButtonWidth, MeasureWidth(renderer, _options.cancelLabel) + 40);
		const int32_t buttonY = contentHeight - kPadding - kButtonHeight;
		const int32_t confirmX = _options.width - kPadding - confirmW;
		const int32_t cancelX = confirmX - kButtonGap - cancelW;

		_cancelButton = new Button(this, Point(cancelX, buttonY), Point(cancelW, kButtonHeight), _options.cancelLabel,
			[this](Button*) -> bool { Finish(false); return true; });

		_confirmButton = new Button(this, Point(confirmX, buttonY), Point(confirmW, kButtonHeight), _options.confirmLabel,
			[this](Button*) -> bool { Finish(true); return true; });
		_confirmButton->SetHighlightOverride(_options.destructive ? Palette::DangerDeep : Palette::AccentStrong);
	}

	ConfirmDialog::~ConfirmDialog()
	{
		// Closed through the title-bar X (or torn down with its parent):
		// that's a cancel, and the caller is still owed an answer.
		if (!_finished)
		{
			_finished = true;
			if (_onResult)
				_onResult(false);
		}
	}

	void ConfirmDialog::Finish(bool confirmed)
	{
		if (_finished)
			return;

		_finished = true;
		OnResult callback = _onResult;
		DeleteMe();

		if (callback)
			callback(confirmed);
	}

	bool ConfirmDialog::OnInputEvent(InputEvent event, InputData* data)
	{
		if (event == InputEvent::KeyDown && !_finished && !WantsDeletion())
		{
			if (data->KeyDown.key == VK_ESCAPE)
			{
				Finish(false);
				return true;
			}

			if (data->KeyDown.key == VK_RETURN && !_options.destructive)
			{
				Finish(true);
				return true;
			}
		}

		return Dialog::OnInputEvent(event, data);
	}

	void ConfirmDialog::Render(GuiRenderer* renderer, uint32_t w, uint32_t h)
	{
		Dialog::Render(renderer, w, h);

		const Point origin = GetAbsolutePosition();
		for (size_t i = 0; i < _lines.size(); ++i)
		{
			if (_lines[i].empty())
				continue;

			renderer->PrintText(
				renderer->_style.font.get(),
				(uint8_t)kFont,
				origin.x + kPadding,
				origin.y + kPadding + (int32_t)i * kLineHeight + kLineHeight / 2,
				renderer->_style.text_regular,
				FontAlign::CentreUD,
				_lines[i]);
		}
	}

	std::vector<std::wstring> ConfirmDialog::WrapMessage(GuiRenderer* renderer, const std::wstring& message, int32_t maxWidth)
	{
		std::vector<std::wstring> lines;

		// Paragraphs are split on '\n' (blank lines kept); each is word-wrapped.
		size_t start = 0;
		while (start <= message.size())
		{
			const size_t end = std::min(message.find(L'\n', start), message.size());
			const std::wstring paragraph = message.substr(start, end - start);

			std::wstring line;
			size_t pos = 0;
			while (pos < paragraph.size())
			{
				const size_t space = paragraph.find(L' ', pos);
				const size_t wordEnd = space == std::wstring::npos ? paragraph.size() : space;
				const std::wstring word = paragraph.substr(pos, wordEnd - pos);

				const std::wstring candidate = line.empty() ? word : line + L" " + word;
				if (!line.empty() && MeasureWidth(renderer, candidate) > maxWidth)
				{
					lines.push_back(line);
					line = word;
				}
				else
				{
					line = candidate;
				}
				pos = wordEnd + 1;
			}
			lines.push_back(line);

			if (end >= message.size())
				break;
			start = end + 1;
		}

		return lines;
	}
}
