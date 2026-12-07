---
title: Settings and window
description: Player settings, the settings-menu flow, custom settings, window modes, input modes and pause.
sidebar:
  order: 15
---

## GameSettings

`GameSettings` holds the player-facing settings: video, graphics quality, audio, controls, language. It's modelled on Unreal's `UGameUserSettings`. The engine creates it at startup; get it anywhere with `GetGameSettings()`.

Values are layered, lowest priority first:

1. `AppConfig` defaults set in game code (`app.config`)
2. `config/DefaultGameSettings.ini`, the project defaults
3. `<user data>/Config/GameSettings.ini`, the player's file

Command-line overrides (`-ResX=`, `-windowed`, `-vsync`, `-language=`, ...) apply on top for one run and are never saved.

### Settings menu flow

```cpp
GameSettings* settings = GetGameSettings();
settings->SetScreenResolution({ 1920, 1080 });
settings->SetFullscreenMode(WindowMode::Fullscreen);
settings->SetVSyncEnabled(false);
settings->ApplySettings(false);   // apply resolution + everything else, then save

// "Keep these settings?"
settings->ConfirmVideoMode();     // or: settings->RevertVideoMode(); settings->ApplySettings(false);
settings->SaveSettings();
```

`IsDirty()` (and `IsScreenResolutionDirty`, `IsFullscreenModeDirty`, `IsVSyncDirty`) compares against what's applied. `ResetToCurrentSettings()` throws away unapplied changes. `SetToDefaults()` goes back to the project defaults.

### What's there

| Area | Setters |
| --- | --- |
| Video | `SetScreenResolution`, `SetFullscreenMode`, `SetPreferredFullscreenMode` (what Alt+Enter goes to), `SetDisplayIndex`, `SetVSyncEnabled`, `SetFrameRateLimit` (0 = unlimited), `SetResolutionScaleValue` (percent) |
| Graphics | `SetShadowQuality`, `SetShadowDistance`, `SetAntiAliasingSamples`, `SetPostAntiAliasing`, `SetAnisotropicFiltering`, `SetLodBias`, `SetBloom`, `SetAmbientOcclusion`, `SetContactShadows`, `SetScreenSpaceReflections`, `SetDepthOfField`, `SetMotionBlur`, `SetOcclusionCulling` |
| Renderer | `SetPreferredRenderer`. Takes effect on the next launch. |
| Audio | `SetMasterVolume`, `SetAudioBusVolume(bus, volume)`, `SetHeadphoneSpatialization`, `SetAudioReflections` |
| Controls | `SetMouseSensitivity`, `SetGamepadLookSensitivity` (multipliers, 0.05-10), `SetLookYInverted`, `SetGamepadVibrationEnabled` |
| Language | `SetLanguage("pl")` or `"auto"` |
| Privacy | `SetCrashReportUploadEnabled`, see [Crash reporting](crash-reporting.md) |

Audio, controls and vibration apply immediately. The rest apply with `ApplySettings`. Resolution helpers: `GetDesktopResolution()`, `GetSupportedFullscreenResolutions()`.

Bump `GameSettings::kSettingsVersion` to reset every player's file to defaults on the next launch, for example after changing what a setting means.

### Custom settings

Key/value pairs, stored in a `[CustomSettings]` section:

```cpp
settings->SetCustomFloat("FieldOfView", 90.0f);
float fov = settings->GetCustomFloat("FieldOfView", 90.0f);
```

Or a subclass with real fields:

```cpp
class MySettings : public GameSettings
{
public:
    float fieldOfView = 90.0f;

protected:
    void SetToDefaults() override
    {
        GameSettings::SetToDefaults();
        fieldOfView = 90.0f;
    }
    void LoadCustomSettings(const IniFile& ini) override
    {
        fieldOfView = ini.GetFloat("MySettings", "FieldOfView", fieldOfView);
    }
    void SaveCustomSettings(IniFile& ini) const override
    {
        ini.SetFloat("MySettings", "FieldOfView", fieldOfView);
    }
};

EngineSetGameSettingsClass<MySettings>(app);   // before EngineStart
GetGameSettings<MySettings>()->fieldOfView = 100.0f;
```

## Window

| `WindowMode` | |
| --- | --- |
| `Fullscreen` | exclusive. Switches the display to the closest supported mode. |
| `WindowedFullscreen` | borderless window at desktop resolution |
| `Windowed` | resizable window |

The engine handles the rest:

- **Alt+Enter** toggles between windowed and the preferred fullscreen mode and saves the choice (`EngineToggleFullscreen`).
- The renderer follows the window's pixel size, so HiDPI and moving between displays work.
- While minimized nothing renders and the loop sleeps on events.
- When the window loses focus, held keys are released and the mouse is freed.
- A window resized by dragging remembers its size.

`EngineSetWindowTitle(app, title)` changes the title. By default it's the project `Name`.

## Input modes

`EngineSetInputMode(app, mode)` sets who gets the mouse:

| Mode | Cursor | Game input | UI input |
| --- | --- | --- | --- |
| `GameOnly` (default) | hidden, locked, raw motion | everything | none |
| `GameAndUI` | visible, free | keys, buttons, gamepad; no mouse look | yes |
| `UIOnly` | visible, free | actions read as idle | yes |

`EngineSetShowMouseCursor(app, false)` hides the cursor in the two UI modes.

## Pause

`EngineSetPaused(app, true)` stops entity updates and physics, and pauses every sound except music and UI sounds. Rendering and the UI keep running. Pair it with `InputMode::UIOnly` for a pause menu.

## Map loading

```cpp
EngineLoadMap(app, "maps/level2.fmapc");
```

Loads are queued and run at the end of the frame:

1. `app.onMapLoadBegin(app, mapName)` is called. Show a loading screen here.
2. One more frame is drawn, so the loading screen is visible.
3. The map loads, then its meshes, textures and pipelines are uploaded to the GPU so the first frames don't stall.
4. `app.onMapLoaded(app, mapName, loaded)` is called.

Entities load maps with `game->LoadMap(...)`, which queues the same way. If a map fails to load, the current level stays.

The startup map is `app.startupMap` if set before `EngineStart`, else the project's `StartupMap`, else `ENGINE_STARTUP_MAP`.
