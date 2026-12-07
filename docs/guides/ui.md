---
title: UI
description: HTML/CSS menus and HUDs with RmlUi, C++ actions, data binding and gamepad navigation.
sidebar:
  order: 13
---

Menus and HUDs are written in HTML and CSS and rendered with [RmlUi](https://github.com/mikke89/RmlUi). There is no scripting language: documents describe layout and style, and behaviour lives in C++.

- **Documents** are `.rml` files: XHTML-like markup with `<div>`, `<p>`, `<button>`, `<input>`, `<select>`, `<table>` and so on.
- **Style sheets** are `.rcss` files: CSS2 selectors and box model, plus flexbox, transitions, animations, transforms and `dp` units. See RmlUi's [RCSS reference](https://mikke89.github.io/RmlUiDoc/pages/rcss.html) for what differs from browsers.
- **Behaviour**: `onclick="action"` attributes call C++ functions, and data models bind C++ variables into the markup.

`samples/ui` (target `ui_showcase`) is a complete example: main menu, loading screen, HUD, inventory with drag and drop, branching dialogue, pause menu and tabbed settings.

## A document

```html
<rml>
<head>
    <title>Main menu</title>
    <link type="text/rcss" href="/engine/ui/kes.rcss"/>
    <link type="text/rcss" href="menu.rcss"/>
</head>
<body>
    <h1>My Game</h1>
    <button onclick="start_game">Play</button>
    <button onclick="open_menu settings">Settings</button>
    <button onclick="quit">Quit</button>
</body>
</rml>
```

RmlUi has no browser defaults: every element starts inline and unstyled. Link `/engine/ui/kes.rcss` first to get block elements, headings, form controls and scrollbars that behave like HTML.

Paths in documents:

- relative paths (`href="menu.rcss"`, `src="icons/heart.ktex"`) resolve against the document
- paths starting with `/` resolve against the content root
- images use the engine texture loader: `.ktex` or `.bmp`

`px` are backbuffer pixels. `dp` are scaled by the display's scale factor, so prefer `dp` for sizes.

The editor previews `.rml` files: right-click > **Preview** in the Asset Browser. It reloads on save.

## Loading documents

```cpp
UiSystem& ui = EngineGetUi(app);

Rml::ElementDocument* menu = ui.LoadDocument("ui/main_menu.rml");          // shown
Rml::ElementDocument* pause = ui.LoadDocument("ui/pause.rml", false);      // hidden

pause->Show(Rml::ModalFlag::Modal);
pause->Hide();
ui.CloseDocument(menu);
```

Documents receive mouse and keyboard input only in `InputMode::GameAndUI` and `InputMode::UIOnly`. A pause menu usually looks like this:

```cpp
EngineSetPaused(app, true);
EngineSetInputMode(app, InputMode::UIOnly);
pause->Show(Rml::ModalFlag::Modal);
```

## Actions

Any `on<event>` attribute (`onclick`, `onchange`, `onsubmit`, `onmouseover`, ...) is parsed as actions separated by `;`. The first word is the action name and the rest is passed as `args`:

```html
<button onclick="play_sound click; set_difficulty hard">Hard</button>
<input type="range" min="0" max="100" onchange="set_volume music"/>
```

```cpp
ui.RegisterAction("set_volume", [](Rml::Event& event, const std::string& args) {
    const float value = event.GetParameter<float>("value", 0.0f);
    // args == "music"
});
```

Actions are looked up when the event fires, so register them before or after loading the document. An unregistered action logs a warning.

## Data binding

Create data models before loading the documents that use them:

```cpp
struct Hud { int health = 100; int ammo = 30; } hud;

Rml::DataModelConstructor model = ui.GetContext()->CreateDataModel("hud");
model.Bind("health", &hud.health);
model.Bind("ammo", &hud.ammo);
Rml::DataModelHandle hudModel = model.GetModelHandle();

ui.LoadDocument("ui/hud.rml");

// after changing a value
hud.health -= 10;
hudModel.DirtyVariable("health");
```

```html
<body data-model="hud">
    <div class="health" data-class-low="health < 25">{{ health }} HP</div>
    <div data-if="ammo == 0">Reload!</div>
</body>
```

The full syntax is in RmlUi's [data binding docs](https://mikke89.github.io/RmlUiDoc/pages/data_bindings.html).

## Input

Every event goes to the UI first. When the UI uses it, game input never sees it:

- mouse presses and wheel scrolls over a UI element. The empty `<body>` of a full-screen document doesn't count, so a HUD doesn't eat game clicks.
- key presses and text while a text field has focus
- releases always reach the game too, so nothing gets stuck down

`ui.IsPointerOverUi()` and `ui.WantsTextInput()` tell you what the UI is doing.

## Navigation

Menus are navigated with keyboard and gamepad through UI actions in the input map:

| Action | Type | Default bindings | Effect |
| --- | --- | --- | --- |
| `UI_Up`, `UI_Down`, `UI_Left`, `UI_Right` | boolean | D-pad, arrow keys | move focus, repeating while held. Left/right also step a focused slider. |
| `UI_Navigate` | vector2 | left stick | same as the directions |
| `UI_Accept` | boolean | A, Enter | activate the focused element |
| `UI_Back` | boolean | B, Start, Escape | close an open `<select>`, otherwise report back |
| `UI_PrevTab`, `UI_NextTab` | boolean | LB / RB | switch tabs of a `<tabset>` |
| `UI_Scroll` | vector2 | right stick | scroll the nearest scrollable container |

The engine adds any of these your input map doesn't define. Define one in your map to change it; an empty `NativeKeys` list disables it.

Elements need `tab-index: auto` to take focus and `nav: auto` for arrow and gamepad navigation. `kes.rcss` sets both on buttons and form controls. Add them to custom widgets (an inventory slot `div`) along with a `:focus-visible` style.

When a document has nothing focused, the first navigation input focuses the last control focused there, or else the first one. With `AutoFocus=Gamepad` this also happens on its own while the gamepad is active.

Navigation input nothing used is reported for the frame, so game code doesn't check buttons itself:

```cpp
if (ui.WasBackPressed())      // UI_Back, or Escape when navigation is off
    CloseTopMenu();
if (ui.WasConfirmPressed())   // UI_Accept with nothing focusable, e.g. to skip dialogue
    SkipLine();
```

### Device-specific prompts

The last-used device is set as a class on every document's `<body>`: `input-mouse`, `input-keyboard` or `input-gamepad`.

```css
.pad-only { display: none; }
body.input-gamepad .pad-only { display: inline; }
body.input-gamepad .kbm-only { display: none; }
```

While the gamepad navigates, the mouse cursor is hidden and hover styles are cleared.

### Text fields and on-screen keyboards

A gamepad can't type. The UI reports text fields so the game can open a platform keyboard (Steam, console):

```cpp
ui.SetGamepadTextFieldCallback([](const UiTextFieldRequest& request) {
    if (request.trigger != UiTextFieldTrigger::Activated)
        return;
    Rml::ObserverPtr<Rml::Element> field = request.element->GetObserverPtr();
    ShowOnScreenKeyboard(request.value, [field](const std::string& text) {
        if (auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(field.get()))
            control->SetValue(text);   // fires "change" and updates bindings
    });
});
```

It fires when gamepad navigation moves onto a field (`Focused`) and when `UI_Accept` is pressed on one (`Activated`). `request.kind` is `Text`, `Password`, `Number` or `Multiline`. `request.element` is only valid during the call; keep an `ObserverPtr` for results that arrive later.

## Configuration

`config/DefaultUi.ini`:

```ini
[UI]
Fonts=engine/ui/fonts/LatoLatin-Regular.ttf, engine/ui/fonts/LatoLatin-Bold.ttf, ...   ; first = fallback
FallbackFonts=                ; extra faces for scripts the main fonts lack
DensityScale=1.0              ; multiplies the display scale for dp

[Navigation]
GamepadNavigation=UIOnly      ; input modes where UI_* actions drive the UI: UIOnly, GameAndUI, Never
AutoFocus=Gamepad             ; Gamepad, Always or Never
RememberFocus=True
HideCursorWithGamepad=True
RepeatDelay=0.40              ; seconds before a held direction repeats
RepeatInterval=0.11
StickPressThreshold=0.50
StickReleaseThreshold=0.35
ScrollDeadzone=0.20
ScrollSpeed=900               ; dp per second

[Sounds]                      ; content paths
Focus=
Accept=
Back=
```

With `GamepadNavigation=GameAndUI`, UI actions run alongside game actions, so a button bound to both (A for Interact and Accept) does both. Pick distinct bindings in that case.

The default font, LatoLatin, covers Latin scripts only. Add fonts to `FallbackFonts` for Cyrillic, Greek, CJK and others, or load more with `ui.LoadFontFace(path, fallback)`.

## Hot reload

In debug builds **F7** reloads every open document, its style sheets, `DefaultUi.ini` and the `.po` files. **F8** opens RmlUi's element inspector. `ReloadDocuments()` replaces documents, so look them up again with `ui.GetDocument(path)` afterwards.

## Limits

Supported decorators: `image`, `tiled-*`, `ninepatch`, `text`, `horizontal-gradient` and `vertical-gradient`. Not supported yet: `linear-gradient`, `radial-gradient` and `conic-gradient` decorators, `box-shadow`, `filter`, `backdrop-filter`, `mask-image`, and clipping of transformed elements. RmlUi skips these silently.

An `overflow: hidden` box only clips when RmlUi detects overflowing content, which absolutely positioned or animated children may not trigger. Add `clip: always` to boxes that must always clip.

Images inside elements dragged with `drag: clone` need root paths (`/ui/icons/medkit.ktex`): the clone lives in a document without a path, so relative images fail and draw as white boxes.
