---
title: Input
description: Input actions, raw keys, rebinding, button prompts and rumble.
sidebar:
  order: 12
---

```cpp
#include "input.h"
```

All functions take the `InputState`: `app.input`, or `*game->input` in an entity. See the [Input guide](../guides/input.md).

## Actions

| Function | |
| --- | --- |
| `bool InputActionDown(const InputState&, const char* action)` | held |
| `bool InputActionPressed(const InputState&, const char* action)` | went down this frame |
| `bool InputActionReleased(const InputState&, const char* action)` | went up this frame |
| `Vector2 InputActionValue2D(const InputState&, const char* action)` | |
| `Vector3 InputActionValue3D(const InputState&, const char* action)` | |

Game actions read as idle in `InputMode::UIOnly`. UI actions read only while UI navigation is on. An action held when its context turns on doesn't count as pressed.

## Raw input

| Function | |
| --- | --- |
| `bool InputKeyDown(const InputState&, SDL_Scancode)` | |
| `bool InputKeyPressed(const InputState&, SDL_Scancode)` | |
| `bool InputKeyReleased(const InputState&, SDL_Scancode)` | |

`InputState` fields:

| Field | |
| --- | --- |
| `keys[]`, `previousKeys[]` | by scancode |
| `mouseButtons[8]`, `previousMouseButtons[8]` | by SDL button index |
| `mouseDeltaX`, `mouseDeltaY` | this frame |
| `mouseWheel` | steps this frame, positive = away from the player |
| `gamepad` | the last-used `SDL_Gamepad*` |
| `gamepads` | every connected one |

## Device

```cpp
enum class InputDevice { KeyboardMouse, Gamepad };

InputDevice InputGetActiveDevice(const InputState&);
SDL_GamepadType InputGetGamepadType(const InputState&);
```

## Rebinding

| Function | |
| --- | --- |
| `std::vector<InputBindingInfo> InputGetBindings(const InputState&, const char* action)` | `index`, `key`, `defaultKey`, `device`, `playerAssignable` |
| `bool InputRebind(InputState&, const char* action, size_t index, const char* key, std::string* outError = nullptr)` | only player-assignable bindings, to a key of the same device and shape |
| `void InputResetBinding(InputState&, const char* action, size_t index)` | |
| `void InputResetAllBindings(InputState&)` | |
| `std::vector<std::string> InputFindActionsUsingKey(const InputState&, const char* key, InputActionContext context = Game)` | |
| `bool InputSaveBindingOverrides(const InputState&, const char* path = nullptr, std::string* outError = nullptr)` | default path `<user data>/Config/InputBindings.ini` |
| `bool InputLoadBindingOverrides(InputState&, const char* path = nullptr, std::string* outError = nullptr)` | the engine calls it at startup |

Key capture:

| Function | |
| --- | --- |
| `void InputBeginKeyCapture(InputState&, InputDevice)` | the next press of that device is captured and doesn't reach actions or UI |
| `bool InputGetCapturedKey(InputState&, std::string& outKey)` | true once, when a key was captured |
| `void InputCancelKeyCapture(InputState&)` | |
| `bool InputIsCapturingKey(const InputState&)` | |

## Prompts

```cpp
std::string InputGetKeyDisplayName(const InputState&, const std::string& keyName);
std::string InputGetActionDisplayName(const InputState&, const char* action, InputDevice device);
```

Display text such as `E`, `Right Mouse`, `A` / `Cross`, `LB` / `L1`. Keyboard names follow the layout; gamepad names follow the active pad. `InputGetActionDisplayName` uses the action's first binding on that device and returns empty when there is none.

## Rumble

```cpp
bool InputRumble(InputState&, float lowFrequency, float highFrequency, float seconds);
bool InputRumbleTriggers(InputState&, float left, float right, float seconds);
void InputStopRumble(InputState&);
```

Strengths 0-1, on the active gamepad. False without a pad that supports it or when vibration is off in `GameSettings`.

## Loading maps

```cpp
bool InputLoadActionMap(InputState&, const char* path, std::string* outError = nullptr);
bool InputAddDefaultActions(InputState&, std::string_view mapText, std::string* outError = nullptr);
```

The engine loads `config/default.imap` at startup. `InputAddDefaultActions` adds the actions of `mapText` that aren't defined yet, which is how the engine supplies default UI actions.
