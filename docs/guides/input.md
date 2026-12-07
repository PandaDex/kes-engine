---
title: Input
description: Input actions, the input map, rebinding, button prompts and gamepad rumble.
sidebar:
  order: 12
---

Read input through **actions** rather than raw keys. An action has a name, a value type and a list of bindings, so one action covers keyboard, mouse and gamepad, and players can rebind it.

```cpp
if (InputActionPressed(*game->input, "InputAction_Jump"))
    Jump();

Vector2 move = InputActionValue2D(*game->input, "InputAction_Move");
```

| Function | |
| --- | --- |
| `InputActionDown(input, name)` | held |
| `InputActionPressed(input, name)` | went down this frame |
| `InputActionReleased(input, name)` | went up this frame |
| `InputActionValue2D`, `InputActionValue3D` | vector value |

## The input map

Actions are defined in the project's `config/default.imap`. Edit it in the editor's Input Map tab, or by hand:

```json
"InputAction_Jump": {
    "NativeKeys": [
        {"key": "Keyboard_Space", "modifiers": [], "bPlayerAssignable": "true", "AssignableKey": "none"},
        {"key": "Gamepad_Face_Bottom", "modifiers": [], "bPlayerAssignable": "true", "AssignableKey": "none"}
    ],
    "ValueType": "boolean",
}

"InputAction_Move": {
    "NativeKeys": [
        {"key": "Gamepad_LeftAxis_2D", "modifiers": [{"name": "InputMod_deadzone", "value": "0.2"}, {"name": "InputMod_negate", "value": {"y": "true"}}], "bPlayerAssignable": "false", "AssignableKey": "none"},
        {"key": "Keyboard_W", "modifiers": [], "bPlayerAssignable": "true", "AssignableKey": "none"},
        {"key": "Keyboard_S", "modifiers": [{"name": "InputMod_negate", "value": {"y": "true"}}], "bPlayerAssignable": "true", "AssignableKey": "none"},
        {"key": "Keyboard_A", "modifiers": [{"name": "InputMod_swizzle", "value": "YXZ"}, {"name": "InputMod_negate", "value": {"x": "true"}}], "bPlayerAssignable": "true", "AssignableKey": "none"},
        {"key": "Keyboard_D", "modifiers": [{"name": "InputMod_swizzle", "value": "YXZ"}], "bPlayerAssignable": "true", "AssignableKey": "none"}
    ],
    "ValueType": "vector2",
}
```

`ValueType` is `boolean`, `vector2` or `vector3`. Buttons can feed vector actions; modifiers put their value on the right axis with the right sign, as WASD does above.

| Modifier | Value | |
| --- | --- | --- |
| `InputMod_deadzone` | `"0.2"` | ignore stick input below this |
| `InputMod_negate` | `{"x": "true", "y": "true", "z": "true"}` | flip axes |
| `InputMod_swizzle` | `"YXZ"` | reorder axes |

`bPlayerAssignable` allows rebinding. A non-`none` `AssignableKey` replaces the default key.

`"Context": "UI"` makes an action a UI action (see [UI navigation](ui.md#navigation)). Actions named `UI_*` are UI actions by default.

### Key names

| Device | Names |
| --- | --- |
| Keyboard | `Keyboard_` + the SDL scancode name without spaces: `Keyboard_E`, `Keyboard_LeftShift`, `Keyboard_KeypadEnter`, `Keyboard_Minus` |
| Mouse | `Mouse_Left`, `Mouse_Right`, `Mouse_Middle`, `Mouse_Button4`, `Mouse_Button5`, `Mouse_WheelUp`, `Mouse_WheelDown`, `Mouse_2D_Axis` |
| Gamepad buttons | `Gamepad_Face_Bottom` / `_Right` / `_Left` / `_Top`, `Gamepad_LeftBumper`, `Gamepad_RightBumper`, `Gamepad_LeftStick`, `Gamepad_RightStick`, `Gamepad_DPad_Up` / `_Down` / `_Left` / `_Right`, `Gamepad_Special_Left`, `Gamepad_Special_Right` |
| Gamepad axes | `Gamepad_LeftAxis_2D`, `Gamepad_RightAxis_2D`, `Gamepad_LeftAxis_X` / `_Y`, `Gamepad_RightAxis_X` / `_Y`, `Gamepad_LeftTrigger`, `Gamepad_RightTrigger` |

Face buttons are named by position, so `Gamepad_Face_Bottom` is A on Xbox and Cross on PlayStation.

### Actions the default player uses

| Action | Type | Default bindings |
| --- | --- | --- |
| `InputAction_Move` | vector2 | WASD, left stick |
| `InputAction_Jump` | boolean | Space, A |
| `InputAction_Sprint` | boolean | Left Shift, left stick click |
| `InputAction_MoveUp`, `InputAction_MoveDown` | boolean | Space / Left Ctrl, RB / LB (flying) |
| `InputAction_Look` | vector2 | mouse movement (an angle per frame) |
| `InputAction_LookStick` | vector2 | right stick (a turn rate) |

## Input modes

`EngineSetInputMode(app, mode)` decides who gets the mouse:

| Mode | Cursor | Game input |
| --- | --- | --- |
| `InputMode::GameOnly` (default) | hidden, locked, raw motion | everything |
| `InputMode::GameAndUI` | visible, free | keys, buttons and gamepad; no mouse look |
| `InputMode::UIOnly` | visible, free | game actions read as idle |

An action that is held when its context turns on doesn't count as pressed. The Start press that opened a pause menu doesn't also click something in it.

## Rebinding

For a controls menu:

```cpp
InputState& input = app.input;

// List an action's bindings
for (const InputBindingInfo& b : InputGetBindings(input, "InputAction_Jump"))
    AddRow(b.index, InputGetKeyDisplayName(input, b.key), b.playerAssignable);

// "Press a key"
InputBeginKeyCapture(input, InputDevice::KeyboardMouse);

// each frame while waiting
std::string key;
if (InputGetCapturedKey(input, key))
{
    std::string error;
    if (!InputRebind(input, "InputAction_Jump", bindingIndex, key.c_str(), &error))
        ShowError(error);
    InputSaveBindingOverrides(input);
}
```

- Only bindings with `bPlayerAssignable` change, and only to a key of the same device and shape (a button for a button, a stick for a stick). Modifiers stay.
- The captured press doesn't reach actions or the UI.
- `InputFindActionsUsingKey(input, key)` lists other actions on the same key, to warn about or swap duplicates.
- `InputResetBinding` and `InputResetAllBindings` go back to the defaults.
- `InputSaveBindingOverrides` writes `<user data>/Config/InputBindings.ini`. The engine loads it at startup.

## Button prompts

```cpp
std::string label = InputGetActionDisplayName(input, "InputAction_Interact", InputGetActiveDevice(input));
// "E", "Right Mouse", "X" or "Square", "LB" or "L1"
```

Keyboard names follow the player's keyboard layout. Gamepad names follow the active pad. `InputGetGamepadType(input)` tells you which pad it is, for picking glyph images.

## Rumble

```cpp
InputRumble(input, /*low*/ 0.4f, /*high*/ 0.8f, /*seconds*/ 0.2f);
InputRumbleTriggers(input, 0.0f, 0.6f, 0.1f);
InputStopRumble(input);
```

It runs on the last-used gamepad and does nothing when `GameSettings::SetGamepadVibrationEnabled(false)`.

## Raw input

`InputKeyDown`, `InputKeyPressed` and `InputKeyReleased` take an `SDL_Scancode`. `InputState` also has `mouseDeltaX`, `mouseDeltaY`, `mouseWheel` and the SDL gamepad handles. All connected gamepads are opened; the one used last is the one bindings read.
