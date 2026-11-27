

#pragma once

#include "../Required.hpp"
#include "../Entity/Component/Camera.hpp"

namespace HexEngine
{
	enum class InputEvent : uint32_t
	{
		KeyDown				= HEX_BITSET(0),
		KeyUp				= HEX_BITSET(1),
		MouseDown			= HEX_BITSET(2),
		MouseDoubleClick	= HEX_BITSET(3),
		MouseUp				= HEX_BITSET(4),
		MouseWheel			= HEX_BITSET(5),
		MouseMove			= HEX_BITSET(6),
		Char				= HEX_BITSET(7),
		DragAndDrop			= HEX_BITSET(8)
	};

	DEFINE_ENUM_FLAG_OPERATORS(InputEvent);

#define InputEventMaskAllDesktop (HexEngine::InputEvent::KeyDown | HexEngine::InputEvent::KeyUp | HexEngine::InputEvent::MouseDown | HexEngine::InputEvent::MouseDoubleClick | HexEngine::InputEvent::MouseUp | HexEngine::InputEvent::MouseWheel | HexEngine::InputEvent::MouseMove | HexEngine::InputEvent::Char | HexEngine::InputEvent::DragAndDrop)

	struct InputData
	{
		union
		{
			struct
			{
				int32_t key;

			} KeyDown;

			struct
			{
				int32_t key;
			} KeyUp;

			struct
			{
				int32_t button;
				int32_t xpos;
				int32_t ypos;

			} MouseDown;

			struct
			{
				int32_t button;
				int32_t xpos;
				int32_t ypos;

			} MouseUp;

			struct
			{
				float delta;

			} MouseWheel;

			struct
			{
				float x;
				float y;
				bool absolute;
			} MouseMove;

			struct
			{
				wchar_t ch;
			} Char;

			struct
			{
				wchar_t path[MAX_PATH];
				int32_t x;
				int32_t y;
			} DragAndDrop;
		};
	};

	class IInputListener
	{
	public:
		virtual bool OnInputEvent(InputEvent event, InputData* data) = 0;
	};

	enum class MouseLockMode
	{		
		Free,
		Constrained,
		Locked, // FPS style
	};

	class HEX_API InputSystem
	{
	public:
		~InputSystem();

		void Create(HWND handle);

		LRESULT HandleWindowMessage(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);

		void EnableRawInput(bool enable);

		void EnableMouseSmoothing(bool enable);

		void OnKeyDown(int32_t key);

		void OnKeyUp(int32_t key);

		void OnMouseDown(int32_t key, int32_t x, int32_t y);

		void OnMouseDoubleClick(int32_t key);

		void OnMouseUp(int32_t key);

		void OnMouseWheel(float delta);

		void OnMouseMove(float x, float y, bool absolute);

		void OnChar(wchar_t ch);

		void OnDragAndDropFiles(const std::vector<std::wstring>& files, int32_t x, int32_t y);

		void AddInputListener(IInputListener* listener, InputEvent events);

		void RemoveInputListener(IInputListener* listener);

		math::Vector3 GetScreenToWorldRay(Camera* camera, int32_t mouseX, int32_t mouseY);

		math::Vector3 GetScreenToWorldRay(Camera* camera, int32_t screenX, int32_t screenY, int32_t screenWidth, int32_t screenHeight);

		math::Vector3 GetScreenToWorldPosition(Camera* camera, int mouseX, int mouseY);

		bool GetWorldToScreenPosition(Camera* camera, const math::Vector3& position, int32_t& x, int32_t& y, int32_t width = 0, int32_t height = 0);

		void GetMousePosition(int& x, int& y);

		// Mouse position in the GAME's logical UI space. Standalone: identical
		// to GetMousePosition. Play-in-editor (scene-view rect active): the
		// raw window-pixel position is remapped through the rect - the exact
		// inverse of the display squeeze Game3DEnvironment applies to the
		// game's UI - so a HUD element authored at logical (x, y) hit-tests
		// where it is actually drawn. Game UI hit-testing must use THIS, not
		// GetMousePosition (which stays raw for editor/gizmo consumers).
		// Positions outside the scene view land outside [0, screenSize) and
		// naturally fail hit tests.
		void GetGameMousePosition(int& x, int& y);

		void SetMousePosition(int x, int y, bool absolute = false);

		void EnableInput(bool enable);

		void ShowCursor(bool show);

		//void SetMouseMode(dx::Mouse::Mode mode);

		bool IsInputEnabled() { return _inputEnabled; }

		bool IsMouseCursorVisible() { return _mouseCursorVisible; }

		bool IsPositionWithinInputViewport(int32_t x, int32_t y);

		void FireEvent(InputEvent event, InputData* data);

		void Update(float frameTime);

		void SetMouseLockMode(MouseLockMode mode);
		MouseLockMode GetMouseLockMode() const { return _mouseLockMode; }

		/** A game with its own pause menu claims Esc: the editor then only stops play
		 * on Shift+Esc (or Stop). Reset when play stops. */
		void SetGameOwnsEscape(bool owns) { _gameOwnsEscape = owns; }
		bool GetGameOwnsEscape() const { return _gameOwnsEscape; }

		float GetXAxis() const;
		float GetYAxis() const;

		void SetInputViewport(int32_t x, int32_t y, int32_t w, int32_t h);

		// The custom input viewport (the editor's scene-view rect in window
		// pixels), when one is active. Returns false in standalone builds,
		// where input maps to the whole window. Play-in-editor GAME UI
		// confinement reads this so output drawing and input remapping stay
		// symmetric - see the OnGUI block in Game3DEnvironment.
		bool GetInputViewport(math::Viewport& vp) const
		{
			vp = _vp;
			return _hasCustomVP;
		}

		bool IsCtrlDown() const;

	private:
		void ProcessMouseMovement(float frameTime);
		void UpdateGamepad(float frameTime);   // XInput pad 0 -> key / mouse events (see SetGamepadRumble)

	private:
		HWND _targetWnd = NULL;
		std::vector<std::pair<InputEvent, IInputListener*>> _listeners;
		int _mouseX = 0;
		int _mouseY = 0;
		int _lastMouseX = 0;
		int _lastMouseY = 0;
		bool _inputEnabled = true;
		bool _mouseCursorVisible = false;
		bool _rawInputEnabled = false;
		bool _rawInputDevicesCreated = false;
		//bool _mouseSmoothingEnabled = true;

		std::vector<std::pair<float, float>> _smoothedMouseMovement;
		MouseLockMode _mouseLockMode = MouseLockMode::Free;
		bool _gameOwnsEscape = false;

		bool _isInInputLoop = false;
		std::vector<std::pair<InputEvent, IInputListener*>> _pendingListeners;
		std::vector<IInputListener*> _pendingRemoveListeners;

		float _inputAxis[2] = { 0.0f };
		bool _interruptInputImmediately = false;

		math::Viewport _vp;
		bool _hasCustomVP = false;
	};

	// ---- Gamepad (XInput pad 0) ----
	// Polled from InputSystem::Update while the game runs. The pad is mapped onto
	// the keyboard events everything already binds (so vehicles, the player,
	// menus and dialogs need no gamepad code), and the right stick onto mouse
	// look. in_gamepad 0 turns it off.
	//   Left stick / D-pad: W A S D (D-pad also Up/Down arrows in menus)
	//   RT: W (throttle)   LT: S (brake / reverse)
	//   A: Space   X: E (interact)   Y: M (map)   B: Esc   Start: Esc   Back: Tab
	//   LB: 1   RB: 2 (dialog choices)   LS click: H (bell / horn)   RS click: P (photo)
	// Rumble for `seconds` (0..1 motor strengths); no-op without a pad.
	HEX_API void SetGamepadRumble(float lowFrequency, float highFrequency, float seconds);
	HEX_API bool IsGamepadConnected();

	// Player key rebinding: a physical -> logical virtual-key table applied to
	// every keyboard KeyDown/KeyUp before it reaches listeners, binds and the
	// game, so a game that checks 'E' keeps working when the player moved
	// "interact" to F (SetKeyRemap('F', 'E'), SetKeyRemap('E', 0)).
	// logicalKey 0 swallows the key. Gamepad-synthesised keys bypass it.
	// Games clear it on shutdown so editor shortcuts are untouched.
	HEX_API void SetKeyRemap(int32_t physicalKey, int32_t logicalKey);
	HEX_API void ClearKeyRemaps();
	HEX_API int32_t RemapKey(int32_t physicalKey);
}
