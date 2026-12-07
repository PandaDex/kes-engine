---
title: UiSystem
description: Loading RmlUi documents, actions, navigation state and UI configuration.
sidebar:
  order: 13
---

```cpp
#include "ui_system.h"
#include <RmlUi/Core.h>   // for documents, elements, data models
```

The engine owns one `UiSystem`, `app.ui` (or `EngineGetUi(app)`). It's initialized in `EngineStart`, updated and drawn every tick and shut down in `EngineShutdown`. See the [UI guide](../guides/ui.md).

## Documents

| Function | |
| --- | --- |
| `Rml::ElementDocument* LoadDocument(const std::string& path, bool show = true)` | load an `.rml` |
| `Rml::ElementDocument* LoadDocumentFromMemory(const std::string& rml, const std::string& sourceUrl = "[memory]", bool show = true)` | not reloaded on language change |
| `Rml::ElementDocument* GetDocument(const std::string& path) const` | an open document by path, or null |
| `void CloseDocument(Rml::ElementDocument*)` | |
| `void CloseAllDocuments()` | |
| `void ReloadDocuments()` | reload open documents and style sheets. Pointers become invalid; look them up again. |
| `Rml::Context* GetContext() const` | for data models and the rest of the RmlUi API |

## Actions

```cpp
using UiActionCallback = std::function<void(Rml::Event& event, const std::string& args)>;

void RegisterAction(const std::string& name, UiActionCallback callback);
void UnregisterAction(const std::string& name);
```

`on<event>="name args; other args"` calls the action `name` with `args`.

## State

| Function | |
| --- | --- |
| `bool WasBackPressed() const` | `UI_Back` (or Escape) this frame, not used by an element |
| `bool WasConfirmPressed() const` | `UI_Accept` this frame with nothing focusable |
| `bool WantsTextInput() const` | a text field has focus |
| `bool IsPointerOverUi() const` | the cursor is over an element (not an empty body) |
| `UiInputDevice GetActiveInputDevice() const` | `Mouse`, `Keyboard`, `Gamepad` |
| `void SetDebuggerVisible(bool)`, `bool IsDebuggerVisible() const` | RmlUi inspector, debug builds |

## Fonts

```cpp
bool LoadFontFace(const std::string& path, bool fallback = false);
```

`.ttf` or `.otf`. Fallback faces are used for glyphs other fonts lack.

## Callbacks

```cpp
void SetGamepadTextFieldCallback(UiTextFieldCallback callback);
void SetSoundCallback(UiSoundCallback callback);
```

The text field callback receives a `UiTextFieldRequest`:

| Field | |
| --- | --- |
| `Rml::Element* element` | valid only during the call |
| `UiTextFieldKind kind` | `Text`, `Password`, `Number`, `Multiline` |
| `UiTextFieldTrigger trigger` | `Focused` (navigation moved onto it) or `Activated` (`UI_Accept` on it) |
| `std::string value`, `placeholder` | |
| `int maxLength` | -1 = none |
| `float x, y, width, height` | border box in pixels |

With a callback set, `Activated` replaces the Enter the field would otherwise get.

The sound callback plays the `[Sounds]` from `DefaultUi.ini`; the engine routes it to the audio system.

## Configuration

```cpp
void SetConfig(const UiConfig& config);
const UiConfig& GetConfig() const;
UiConfig LoadUiConfig(const std::string& path, bool* outFound = nullptr);
```

`UiConfig` mirrors `config/DefaultUi.ini`: `fonts`, `fallbackFonts`, `densityScale`, `navigation` (`UiNavigationMode::Never`, `UIOnly`, `GameAndUI`), `autoFocus` (`UiAutoFocus::Never`, `Gamepad`, `Always`), `rememberFocus`, `hideCursorWithGamepad`, `repeatDelay`, `repeatInterval`, `stickPressThreshold`, `stickReleaseThreshold`, `scrollDeadzone`, `scrollSpeed`, `focusSound`, `acceptSound`, `backSound`.

## Engine-driven

`Init`, `Shutdown`, `ProcessEvent`, `BeginFrame`, `Update`, `Render`, `SetViewportSize`, `SetDensityScale`, `SetInputEnabled` and `SetNavigationEnabled` are called by the engine.
