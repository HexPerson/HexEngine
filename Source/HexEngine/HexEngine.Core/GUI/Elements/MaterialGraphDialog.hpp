#pragma once

#include "Dialog.hpp"
#include "ComponentWidget.hpp"
#include "AssetSearch.hpp"
#include "LineEdit.hpp"
#include "DragFloat.hpp"
#include "Checkbox.hpp"
#include "DropDown.hpp"
#include "../../Graphics/Material.hpp"
#include "../../Graphics/MaterialGraphCompiler.hpp"

namespace HexEngine
{
	class HEX_API MaterialGraphDialog : public Dialog
	{
	public:
		MaterialGraphDialog(Element* parent, const Point& position, const Point& size, const std::wstring& title, const std::shared_ptr<Material>& material, bool embeddedMode = false);
		virtual ~MaterialGraphDialog() override;
		virtual void Render(GuiRenderer* renderer, uint32_t w, uint32_t h) override;
		virtual bool OnInputEvent(InputEvent event, InputData* data) override;
		virtual Point GetAbsolutePosition() const override;

		bool SaveAndApply();
		bool CompileOnly();

		void OnNodeSelectionChanged(const std::string& nodeId);
		void MarkDirty();
		bool IsDirty() const { return _isDirty; }
		void SetStatusText(const std::wstring& text, bool isError);

	private:
		void RebuildPropertyPanel();
		MaterialGraphNode* GetSelectedNode();
		void EnsureGraphExists();
		void SyncParameterDefinition(const MaterialGraphNode& node);
		void SyncGraphParametersFromNodes();
		void UpdateCompileMessages(const MaterialGraphCompileResult& compileResult);
		void FocusFirstErrorNode(const MaterialGraphCompileResult& compileResult);
		// Instance mode: upsert the override entry for a parameter node's
		// edited value into _material->_graphInstance.overrides.
		void WriteInstanceOverrideFromNode(const MaterialGraphNode& node);
	private:
		std::shared_ptr<Material> _material;
		// INSTANCE MODE (graph-instance materials): the dialog displays the
		// PARENT's graph via a local copy (_instanceViewGraph - never saved)
		// and persists ONLY parameter overrides into the instance. Decided in
		// the constructor BEFORE EnsureGraphExists, which would otherwise
		// flatten the instance into a standard graph and corrupt it.
		bool _instanceMode = false;
		std::shared_ptr<Material> _parentMaterial;
		MaterialGraph _instanceViewGraph;
		Element* _canvas = nullptr;
		ComponentWidget* _properties = nullptr;
		LineEdit* _parameterName = nullptr;
		DragFloat* _scalarValue = nullptr;
		float _scalarScratch = 0.0f;
		float _vectorValue[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		DragFloat* _vectorDrags[4] = { nullptr, nullptr, nullptr, nullptr };
		AssetSearch* _texturePath = nullptr;
		LineEdit* _selectedNodeLabel = nullptr;

		// PbrOutput per-material widgets. Only enabled when the selected node
		// is a PbrOutput; otherwise hidden. They bind directly to whichever
		// PbrOutput node is currently selected via raw pointers refreshed in
		// RebuildPropertyPanel - so flipping nodes doesn't accidentally edit a
		// stale node.
		bool        _pbrAffectsGI = true;
		bool        _pbrEmissiveAffectsGI = false;
		bool        _pbrReceivesSnow = false;
		bool        _pbrHasTransparency = false;
		float       _pbrRainDripIntensity = 0.0f;
		float       _pbrCullDistance = 0.0f;
		float       _pbrModelParams[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		// Wind sway scratch (bend / flutter / height / mode) - see the
		// MaterialProperties::windSwayParams lane table.
		float       _pbrWindSwayBend = 0.0f;
		float       _pbrWindSwayFlutter = 0.0f;
		float       _pbrWindSwayHeight = 8.0f;
		float       _pbrWindSwayMode = 0.0f;
		Checkbox*   _pbrAffectsGiToggle = nullptr;
		Checkbox*   _pbrEmissiveGiToggle = nullptr;
		Checkbox*   _pbrReceivesSnowToggle = nullptr;
		Checkbox*   _pbrTransparencyToggle = nullptr;
		DragFloat*  _pbrRainDripDrag = nullptr;
		DragFloat*  _pbrCullDistanceDrag = nullptr;
		DragFloat*  _pbrModelParamDrags[4] = { nullptr, nullptr, nullptr, nullptr };
		DragFloat*  _pbrWindSwayModeDrag = nullptr;
		DragFloat*  _pbrWindSwayBendDrag = nullptr;
		DragFloat*  _pbrWindSwayFlutterDrag = nullptr;
		DragFloat*  _pbrWindSwayHeightDrag = nullptr;
		DropDown*   _pbrShadingModelDrop = nullptr;
		DropDown*   _pbrDepthStateDrop = nullptr;
		DropDown*   _pbrBlendStateDrop = nullptr;
		DropDown*   _pbrCullModeDrop = nullptr;
		DropDown*   _pbrFormatDrop = nullptr;
		std::string _selectedNodeId;
		bool _isDirty = false;
		LineEdit* _statusLine = nullptr;
		LineEdit* _compileMessages[6] = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };
		bool _statusIsError = false;
		bool _embeddedMode = false;
	};
}
