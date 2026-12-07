---
title: GameSettings
description: Player settings, applying and saving them, custom settings and subclassing.
sidebar:
  order: 14
---

```cpp
#include "game_settings.h"
```

```cpp
GameSettings* GetGameSettings();
template<typename T> T* GetGameSettings();   // a subclass, or null
GameSettings& EngineGetGameSettings(EngineApp& app);
```

Valid between `EngineStart` and `EngineShutdown`. See the [Settings guide](../guides/settings.md).

## Video

| Function | |
| --- | --- |
| `SetScreenResolution(IntPoint)`, `GetScreenResolution()` | |
| `GetLastConfirmedScreenResolution()` | |
| `GetDesktopResolution()`, `GetSupportedFullscreenResolutions()` | of the current display |
| `SetFullscreenMode(WindowMode)`, `GetFullscreenMode()`, `GetLastConfirmedFullscreenMode()` | |
| `SetPreferredFullscreenMode(WindowMode)` | what Alt+Enter switches to |
| `SetDisplayIndex(int)` | |
| `SetVSyncEnabled(bool)`, `IsVSyncEnabled()` | |
| `SetFrameRateLimit(float)` | 0 = unlimited |
| `SetResolutionScaleValue(float percent)`, `SetResolutionScaleNormalized(float 0..1)` | internal render resolution |
| `GetRenderResolution()` | |
| `SetPreferredRenderer(RendererBackend)` | next launch |

## Graphics

| Function | |
| --- | --- |
| `SetShadowQuality(ShadowQuality)` | `Off`, `Low`, `Medium`, `High` |
| `SetShadowDistance(float)` | meters |
| `SetAntiAliasingSamples(int)` | MSAA 1, 2, 4, 8 |
| `SetPostAntiAliasing(PostAntiAliasing)` | `Off`, `FXAA`, `CMAA2`, `TAA` |
| `SetAnisotropicFiltering(int)` | 1-16 |
| `SetLodBias(float)` | |
| `SetBloom`, `SetAmbientOcclusion`, `SetContactShadows`, `SetScreenSpaceReflections`, `SetDepthOfField`, `SetMotionBlur`, `SetOcclusionCulling` | `bool` |
| `GetGraphicsOptions()` | all of the above as the renderer's `GraphicsOptions` |

Each setter has a matching getter.

## Audio, controls, language

Applied immediately.

| Function | |
| --- | --- |
| `SetMasterVolume(float)`, `SetAudioBusVolume(AudioBus, float)` | 0-1 |
| `SetHeadphoneSpatialization(bool)`, `SetAudioReflections(bool)` | Steam Audio |
| `SetMouseSensitivity(float)`, `SetGamepadLookSensitivity(float)` | multipliers, 0.05-10 |
| `SetLookYInverted(bool)` | |
| `SetGamepadVibrationEnabled(bool)` | |
| `SetCrashReportUploadEnabled(bool)` | |
| `SetLanguage(std::string_view)` | a code or `"auto"`. Applied by `ApplySettings`. |

## Applying and saving

| Function | |
| --- | --- |
| `ApplySettings(bool checkForCommandLineOverrides)` | `ApplyResolutionSettings` + `ApplyNonResolutionSettings` + `SaveSettings` |
| `ApplyResolutionSettings(bool)` | window mode, resolution, display, vsync |
| `ApplyNonResolutionSettings()` | graphics, audio, language |
| `ConfirmVideoMode()`, `RevertVideoMode()` | for "Keep these settings?" prompts |
| `SaveSettings()`, `LoadSettings(bool forceReload = false)` | |
| `SetToDefaults()` | project defaults |
| `ResetToCurrentSettings()` | drop unapplied changes |
| `ValidateSettings()` | clamp values to valid ranges |
| `IsDirty()`, `IsScreenResolutionDirty()`, `IsFullscreenModeDirty()`, `IsVSyncDirty()` | compared to what's applied |
| `GetSettingsFilePath()`, `GetDefaultSettingsFilePath()` | |

`kSettingsVersion`: bump it to reset every player's file on the next launch.

## Custom settings

```cpp
void SetCustomString(std::string_view key, std::string_view value);
void SetCustomFloat(std::string_view key, float value);
void SetCustomInt(std::string_view key, int value);
void SetCustomBool(std::string_view key, bool value);
std::string GetCustomString(std::string_view key, std::string_view fallback = {}) const;
float GetCustomFloat(std::string_view key, float fallback) const;
int GetCustomInt(std::string_view key, int fallback) const;
bool GetCustomBool(std::string_view key, bool fallback) const;
```

Stored in `[CustomSettings]` of the player's file.

## Subclassing

Override these to store your own fields in the same file:

| Function | |
| --- | --- |
| `virtual void SetToDefaults()` | call the base first |
| `virtual void LoadCustomSettings(const IniFile& ini)` (protected) | |
| `virtual void SaveCustomSettings(IniFile& ini) const` (protected) | |

`ApplySettings`, `ApplyResolutionSettings`, `ApplyNonResolutionSettings`, `LoadSettings`, `SaveSettings` and `ValidateSettings` are virtual too. Register the class with `EngineSetGameSettingsClass<T>(app)` before `EngineStart`.
