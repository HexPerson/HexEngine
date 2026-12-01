#pragma once

#include "Dialog.hpp"
#include "Button.hpp"

namespace HexEngine
{
	/**
	 * Modal-style yes/no prompt: a message (wrapped to the dialog width) and
	 * two buttons. The result callback fires exactly once:
	 *   - confirm button             -> onResult(true)
	 *   - cancel button, Esc, or the title-bar close button -> onResult(false)
	 * Enter confirms unless the dialog is destructive (so a stray Enter can't
	 * delete anything).
	 *
	 *   ConfirmDialog::Options opts;
	 *   opts.confirmLabel = L"Delete";
	 *   opts.destructive = true;
	 *   ConfirmDialog::Show(L"Delete project", L"Move it to the Recycle Bin?", opts,
	 *       [](bool confirmed) { if (confirmed) ... });
	 */
	class HEX_API ConfirmDialog : public Dialog
	{
	public:
		struct Options
		{
			std::wstring confirmLabel = L"OK";
			std::wstring cancelLabel = L"Cancel";
			bool destructive = false;	// confirm button drawn in the danger colour, Enter disabled
			int32_t width = 460;		// height is derived from the wrapped message
		};

		using OnResult = std::function<void(bool confirmed)>;

		/** Creates the dialog on the UI root, centred on screen, in front of everything. */
		static ConfirmDialog* Show(const std::wstring& title, const std::wstring& message, const Options& options, OnResult onResult);

		ConfirmDialog(Element* parent, const Point& position, const std::wstring& title, const std::wstring& message, const Options& options, OnResult onResult);
		virtual ~ConfirmDialog();

		virtual void Render(GuiRenderer* renderer, uint32_t w, uint32_t h) override;
		virtual bool OnInputEvent(InputEvent event, InputData* data) override;

	private:
		void Finish(bool confirmed);

		static std::vector<std::wstring> WrapMessage(GuiRenderer* renderer, const std::wstring& message, int32_t maxWidth);

	private:
		std::vector<std::wstring> _lines;
		Options _options;
		OnResult _onResult;
		bool _finished = false;
		Button* _confirmButton = nullptr;
		Button* _cancelButton = nullptr;
	};
}
