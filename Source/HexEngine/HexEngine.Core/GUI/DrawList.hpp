#pragma once

#include "../Graphics/UIInstance.hpp"
#include "../Graphics/TextureAtlas.hpp"
#include "../Graphics/IFontResource.hpp"

namespace HexEngine
{
	/** @brief A deferred PushPrintText: drawn by the text shader when the list is drawn. */
	struct GuiTextRun
	{
		IFontResource* font = nullptr;
		uint8_t fontSize = 0;
		int32_t x = 0;	///< Already aligned and scaled, in back-buffer pixels.
		int32_t y = 0;
		math::Color colour;
		std::wstring text;
		TextEffectSettings effects;
	};

	/** @brief One entry of a draw list, drawn in order: a batch of instanced quads, or a text run. */
	struct GuiInstanceData
	{
		UIInstance* instance = nullptr;	///< Quad batch, or nullptr for a text run.
		int32_t textRun = -1;			///< Index into DrawList::_textRuns when instance is nullptr.
	};

	class DrawList
	{
	public:
		DrawList() = default;
		DrawList(const DrawList&) = delete;
		DrawList& operator=(const DrawList&) = delete;

		/**
		 * @brief The quad batch new Push* quads go into.
		 *
		 * Text runs close the open batch, so quads pushed after a string draw after it:
		 * the list keeps submission order across quads and text.
		 */
		UIInstance* GetQuadBatch()
		{
			if (_openBatch == nullptr)
			{
				if (_usedBatches >= _batchPool.size())
					_batchPool.push_back(std::make_unique<UIInstance>());

				_openBatch = _batchPool[_usedBatches++].get();
				_openBatch->Start();

				GuiInstanceData entry;
				entry.instance = _openBatch;
				_instances.push_back(entry);
			}

			return _openBatch;
		}

		void AddTextRun(GuiTextRun&& run)
		{
			_openBatch = nullptr;
			_textRuns.push_back(std::move(run));

			GuiInstanceData entry;
			entry.textRun = static_cast<int32_t>(_textRuns.size()) - 1;
			_instances.push_back(entry);
		}

		void Clear()
		{
			_atlas.Clear();
			_instances.clear();
			_textRuns.clear();
			_openBatch = nullptr;
			_usedBatches = 0;
		}

		std::vector<GuiInstanceData> _instances;
		std::vector<GuiTextRun> _textRuns;
		TextureAtlas _atlas;

	private:
		std::vector<std::unique_ptr<UIInstance>> _batchPool;
		UIInstance* _openBatch = nullptr;
		size_t _usedBatches = 0;
	};
}
