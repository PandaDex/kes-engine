#pragma once

#include <SDL3/SDL.h>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include "engine_types.h"
#include <vector>
#include "reflection.h"

enum class InputActionValueType
{
    Boolean,
    Float,
    Vector2,
    Vector3
};

enum class InputNativeKeyKind
{
    Unknown,
    Keyboard,
    MouseButton,
    Mouse2DAxis,
    Mouse_Y_Axis,
    Mouse_X_Axis,
    GamepadButton,
    GamepadLeftAxis2D,
    GamepadRightAxis2D,
    GamepadAxis,
    MouseWheelUp, // one frame per wheel step
    MouseWheelDown
};

enum class InputDevice
{
    KeyboardMouse,
    Gamepad
};

K_ENUM()
enum class InputModifierKind
{
    Deadzone,
    Negate,
    Swizzle
};

K_STRUCT()
struct InputModifier
{
    InputModifierKind kind = InputModifierKind::Deadzone;
    float scalarValue = 0.0f;
    int swizzle[3] = { 0, 1, 2 };
    bool negateX = false;
    bool negateY = false;
    bool negateZ = false;
};

struct InputBinding
{
    InputNativeKeyKind keyKind = InputNativeKeyKind::Unknown;
    SDL_Scancode keyboardKey = SDL_SCANCODE_UNKNOWN;
    SDL_GamepadButton gamepadButton = SDL_GAMEPAD_BUTTON_INVALID;
    SDL_GamepadAxis gamepadAxis = SDL_GAMEPAD_AXIS_INVALID;
    uint8_t mouseButton = 0;
    std::vector<InputModifier> modifiers;
    std::string key;
    std::string defaultKey;
    bool playerAssignable = false;
    std::string assignableKey;
};

// Game actions read as idle in InputMode::UIOnly; UI actions only while UI navigation is on. UI_* actions default to UI.
enum class InputActionContext
{
    Game,
    UI
};

struct InputAction
{
    std::string name;
    InputActionValueType valueType = InputActionValueType::Boolean;
    InputActionContext context = InputActionContext::Game;
    std::vector<InputBinding> bindings;
};

struct InputActionState
{
    bool down = false;
    bool pressed = false;
    bool released = false;

    Vector2 value2 = {};
    Vector3 value3 = {};
};

// Transparent hash: lookups by const char* / string_view don't allocate.
struct InputStringHash
{
    using is_transparent = void;
    size_t operator()(std::string_view value) const noexcept { return std::hash<std::string_view>{}(value); }
};

struct InputState
{
    bool keys[SDL_SCANCODE_COUNT] = {};
    bool previousKeys[SDL_SCANCODE_COUNT] = {};
    bool keysTapped[SDL_SCANCODE_COUNT] = {}; // went down this frame, so a press and release in one frame still counts

    bool mouseButtons[8] = {};
    bool previousMouseButtons[8] = {};
    bool mouseButtonsTapped[8] = {};
    float mouseWheel = 0.0f; // steps this frame, positive = away from the player
    float mouseDeltaX = 0.0f;
    float mouseDeltaY = 0.0f;

    // Every gamepad is opened; `gamepad` is the one used last, so any controller can take over.
    SDL_Gamepad* gamepad = nullptr;
    std::vector<SDL_Gamepad*> gamepads;

    std::vector<InputAction> actions;
    std::unordered_map<std::string, InputActionState, InputStringHash, std::equal_to<>> actionStates;

    // mouseLookEnabled = false: the cursor is free, so its motion isn't look.
    bool gameInputEnabled = true;
    bool gameInputWasEnabled = true; // last InputEvaluateActions: suppresses "pressed" for keys held while re-enabling
    bool mouseLookEnabled = true;

    // uiTextInput: typing into a text field must not navigate.
    bool uiActionsEnabled = false;
    bool uiActionsWasEnabled = false;
    bool uiTextInput = false;

    InputDevice activeDevice = InputDevice::KeyboardMouse;

    bool captureActive = false;
    InputDevice captureDevice = InputDevice::KeyboardMouse;
    std::string capturedKey;
};

void InputInit(InputState& input);
void InputShutdown(InputState& input);
void InputBeginFrame(InputState& input);
void InputProcessEvent(InputState& input, const SDL_Event& e);
void InputEndFrame(InputState& input);
// E.g. when the window loses focus and key-up events never arrive.
void InputResetState(InputState& input);

bool InputLoadActionMap(InputState& input, const char* path, std::string* outError = nullptr);
bool InputAddDefaultActions(InputState& input, std::string_view mapText, std::string* outError = nullptr);
bool InputIsKeyBound(const InputState& input, SDL_Scancode key, InputActionContext context);
void InputEvaluateActions(InputState& input);

bool InputActionDown(const InputState& input, const char* actionName);
bool InputActionPressed(const InputState& input, const char* actionName);
bool InputActionReleased(const InputState& input, const char* actionName);
Vector2 InputActionValue2D(const InputState& input, const char* actionName);
Vector3 InputActionValue3D(const InputState& input, const char* actionName);

InputDevice InputGetActiveDevice(const InputState& input);
SDL_GamepadType InputGetGamepadType(const InputState& input);

// Only "bPlayerAssignable" bindings, to a key of the same device and shape. Overrides are kept by action and default key.
struct InputBindingInfo
{
    size_t index = 0; // for InputRebind
    std::string key;
    std::string defaultKey;
    InputDevice device = InputDevice::KeyboardMouse;
    bool playerAssignable = false;
};
std::vector<InputBindingInfo> InputGetBindings(const InputState& input, const char* actionName);
bool InputRebind(InputState& input, const char* actionName, size_t bindingIndex, const char* keyName, std::string* outError = nullptr);
void InputResetBinding(InputState& input, const char* actionName, size_t bindingIndex);
void InputResetAllBindings(InputState& input);
std::vector<std::string> InputFindActionsUsingKey(const InputState& input, const char* keyName,
    InputActionContext context = InputActionContext::Game);
// Empty path = <user data>/Config/InputBindings.ini.
bool InputSaveBindingOverrides(const InputState& input, const char* path = nullptr, std::string* outError = nullptr);
bool InputLoadBindingOverrides(InputState& input, const char* path = nullptr, std::string* outError = nullptr);

// The next press of `device` is captured (and doesn't reach actions) until InputGetCapturedKey returns it once.
void InputBeginKeyCapture(InputState& input, InputDevice device);
void InputCancelKeyCapture(InputState& input);
bool InputIsCapturingKey(const InputState& input);
bool InputGetCapturedKey(InputState& input, std::string& outKeyName);
// The engine calls it before the UI sees events, so the press doesn't also click a menu.
bool InputCaptureEvent(InputState& input, const SDL_Event& e);

std::string InputGetKeyDisplayName(const InputState& input, const std::string& keyName);
std::string InputGetActionDisplayName(const InputState& input, const char* actionName, InputDevice device);

bool InputRumble(InputState& input, float lowFrequency, float highFrequency, float seconds);
bool InputRumbleTriggers(InputState& input, float left, float right, float seconds);
void InputStopRumble(InputState& input);

bool InputKeyDown(const InputState& input, SDL_Scancode key);
bool InputKeyPressed(const InputState& input, SDL_Scancode key);
bool InputKeyReleased(const InputState& input, SDL_Scancode key);
