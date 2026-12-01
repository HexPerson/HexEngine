
#include "Style.hpp"
#include "../../Graphics/ITexture2D.hpp"
#include "../../Graphics/IFontResource.hpp"
#include "../../Environment/IEnvironment.hpp"

namespace HexEngine
{
	void Style::CreateDefaultStyle(Style& style)
	{
		// Colours come from the brand palette (Palette.hpp); see there for the
		// surface ramp and what each token is meant for.
		style.win_back = Palette::Surface2;
		style.win_back2 = Palette::Surface1;
		style.win_render_area = Palette::Surface4;
		style.win_border = Palette::Void;
		style.win_title = Palette::TextBright;
		style.win_title_height = 24;
		style.win_title_fillstyle = FillStyle::VerticalGradient;
		style.win_title_colour1 = Palette::Surface3;
		style.win_highlight = Palette::TextPrimary;

		style.text_regular = Palette::TextPrimary;
		style.text_highlight = Palette::AccentBright;

		style.lineedit_back = Palette::Surface0;

		style.button_back = Palette::Surface3;
		style.button_back2 = Palette::Surface4;
		style.button_border = Palette::AccentFrame;
		style.button_hover = Palette::AccentStrong;
		style.button_hover_text = Palette::TextOnAccent;

		style.listbox_back = Palette::Surface1;
		style.listbox_border = Palette::Void;
		style.listbox_alternate_colour = Palette::Rgb(16, 25, 36);
		style.listbox_highlight = Palette::Selection;

		style.groupbox_border = Palette::Line;

		// Tabs: idle tabs sit in a sunken strip (tab_back); the active tab takes
		// the body colour (back) with an accent bar (tab_highlight) on top.
		style.tabview_back = Palette::Surface1;
		style.tabview_tab_highlight = Palette::Accent;
		style.tabview_tab_back = Palette::Surface0;
		style.tabview_border = Palette::Line;
		style.tabview_text_highlight = Palette::TextBright;

		style.img_win_close = ITexture2D::Create("EngineData.Textures/UI/Close.png");
		style.img_folder_closed = ITexture2D::Create("EngineData.Textures/UI/folder_closed.png");
		style.img_folder_open = ITexture2D::Create("EngineData.Textures/UI/folder_open.png");

		style.inspector_widget_back = Palette::Surface3;

		style.context_back = Palette::Surface4;
		style.context_highlight = Palette::Accent;

		style.tab_height = 24;

#if 1
		FontImportOptions fontOpts;
		fontOpts.antialias = true;
		fontOpts.dpi = 72;
		fontOpts.sizes.insert(fontOpts.sizes.end(), {
			(uint8_t)FontSize::Microscopic,
			(uint8_t)FontSize::Minute,
			(uint8_t)FontSize::Titchy,
			(uint8_t)FontSize::Tiny,
			(uint8_t)FontSize::Small,
			(uint8_t)FontSize::Regular,
			(uint8_t)FontSize::Large,
			(uint8_t)FontSize::VeryLarge,
			(uint8_t)FontSize::Huge
		});

		fontOpts.AddCharacterSet(FontImportOptions::EnglishCharacterSets);

		// Inter (SIL OFL, redistributable). Arial, the previous default, is a
		// Microsoft font that cannot ship in a public release.
		style.font = IFontResource::Create("EngineData.Fonts/Inter/Inter-Regular.ttf", &fontOpts);

#else

		FontImportOptions fontOpts;
		fontOpts.antialias = true;
		fontOpts.dpi = 72;
		fontOpts.sizes.insert(fontOpts.sizes.end(), {
			(uint8_t)FontSize::Microscopic,
			(uint8_t)FontSize::Minute,
			(uint8_t)FontSize::Titchy,
			(uint8_t)FontSize::Tiny,
			(uint8_t)FontSize::Small,
			(uint8_t)FontSize::Regular,
			(uint8_t)FontSize::Large,
			(uint8_t)FontSize::VeryLarge,
			(uint8_t)FontSize::Huge
			});

		fontOpts.AddCharacterSet(FontImportOptions::SimplifiedChineseCharacterSets);

		//style.font = (IFontResource*)g_pEnv->_resourceSystem->LoadResource("Fonts/Inter/Inter-Regular.ttf", &fontOpts);

		style.font = (IFontResource*)g_pEnv->_resourceSystem->LoadResource("EngineData.Fonts/YaHei/msyh.ttc", &fontOpts);
#endif
	}

	Style::~Style()
	{

	}
}