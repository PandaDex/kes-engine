#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "ini_file.h"
#include "shared.h"
#include "render_backend.h" // GraphicsOptions, ShadowQuality
#include "audio_system.h" // AudioBus

struct AppWindow;
class IRenderer;
class AudioSystem;

// Player-facing engine settings, modelled on Unreal's UGameUserSettings.
//
// Typical settings-menu flow (same as in Unreal):
//
//   GameSettings* settings = GetGameSettings();
//   settings->SetScreenResolution({ 1920, 1080 });
//   settings->SetFullscreenMode(WindowMode::WindowedFullscreen);
//   settings->SetVSyncEnabled(false);
//   settings->ApplySettings(false);          // apply + save
//   // ...ask "Keep these settings?"...
//   settings->ConfirmVideoMode();             // or RevertVideoMode() + ApplySettings(false)
//   settings->SaveSettings();
//
// Storage: <user config dir>/Config/GameSettings.ini (SDL_GetPrefPath),
// layered on top of <exe>/config/DefaultGameSettings.ini and the
// AppConfig defaults.
//
// Games add their own settings either with the Custom* key/value helpers or
// by subclassing and registering the class before EngineStart:
//
//   class MySettings : public GameSettings
//   {
//   public:
//       float fieldOfView = 90.0f;
//   protected:
//       void SetToDefaults() override { GameSettings::SetToDefaults(); fieldOfView = 90.0f; }
//       void LoadCustomSettings(const IniFile& ini) override { fieldOfView = ini.GetFloat("MySettings", "FieldOfView", fieldOfView); }
//       void SaveCustomSettings(IniFile& ini) const override { ini.SetFloat("MySettings", "FieldOfView", fieldOfView); }
//   };
//   EngineSetGameSettingsClass<MySettings>(app);
//   ...
//   GetGameSettings<MySettings>()->fieldOfView = 100.0f;
class GameSettings
{
public:
    // Bump to reset every player's settings file to defaults on the next launch
    // (e.g. after changing what a setting means).
    static constexpr int kSettingsVersion = 1;

    GameSettings() = default;
    virtual ~GameSettings() = default;

    // Engine-owned instance, valid between EngineStart and EngineShutdown.
    static GameSettings* GetGameSettings();

    // Screen
    void SetScreenResolution(IntPoint resolution);
    IntPoint GetScreenResolution() const { return m_resolution; }
    IntPoint GetLastConfirmedScreenResolution() const { return m_lastConfirmedResolution; }
    IntPoint GetDesktopResolution() const;
    std::vector<IntPoint> GetSupportedFullscreenResolutions() const;

    void SetFullscreenMode(WindowMode mode);
    WindowMode GetFullscreenMode() const { return m_fullscreenMode; }
    WindowMode GetLastConfirmedFullscreenMode() const { return m_lastConfirmedFullscreenMode; }
    // Fullscreen flavour used when toggling out of Windowed (Alt+Enter).
    void SetPreferredFullscreenMode(WindowMode mode);
    WindowMode GetPreferredFullscreenMode() const { return m_preferredFullscreenMode; }

    void SetDisplayIndex(int displayIndex);
    int GetDisplayIndex() const { return m_displayIndex; }

    void SetVSyncEnabled(bool enabled) { m_vsync = enabled; }
    bool IsVSyncEnabled() const { return m_vsync; }

    // 0 = unlimited.
    void SetFrameRateLimit(float framesPerSecond);
    float GetFrameRateLimit() const { return m_frameRateLimit; }

    // Internal render resolution as a percentage of the window's pixel size
    // (Unreal's r.ScreenPercentage; AppConfig::renderWidth/Height before the
    // window exists). Normalized maps 0..1 to the min..100% range.
    void SetResolutionScaleValue(float percent);
    float GetResolutionScaleValue() const { return m_resolutionScale; }
    void SetResolutionScaleNormalized(float normalized);
    float GetResolutionScaleNormalized() const;
    IntPoint GetRenderResolution() const;

    // Graphics quality, applied with ApplyNonResolutionSettings (IRenderer::SetGraphicsOptions).
    void SetShadowQuality(ShadowQuality quality) { m_shadowQuality = quality; }
    ShadowQuality GetShadowQuality() const { return m_shadowQuality; }
    // MSAA samples: 1 (off), 2, 4 or 8; clamped to what the GPU supports.
    void SetAntiAliasingSamples(int samples) { m_msaaSamples = samples; }
    int GetAntiAliasingSamples() const { return m_msaaSamples; }
    void SetPostAntiAliasing(PostAntiAliasing mode) { m_postAntiAliasing = mode; }
    PostAntiAliasing GetPostAntiAliasing() const { return m_postAntiAliasing; }
    void SetAnisotropicFiltering(int level) { m_anisotropy = level; }
    int GetAnisotropicFiltering() const { return m_anisotropy; }
    void SetShadowDistance(float meters) { m_shadowDistance = meters; }
    float GetShadowDistance() const { return m_shadowDistance; }
    void SetBloom(bool enabled) { m_bloom = enabled; }
    bool GetBloom() const { return m_bloom; }
    void SetOcclusionCulling(bool enabled) { m_occlusionCulling = enabled; }
    bool GetOcclusionCulling() const { return m_occlusionCulling; }
    void SetAmbientOcclusion(bool enabled) { m_ambientOcclusion = enabled; }
    bool GetAmbientOcclusion() const { return m_ambientOcclusion; }
    void SetContactShadows(bool enabled) { m_contactShadows = enabled; }
    bool GetContactShadows() const { return m_contactShadows; }
    void SetScreenSpaceReflections(bool enabled) { m_screenSpaceReflections = enabled; }
    bool GetScreenSpaceReflections() const { return m_screenSpaceReflections; }
    void SetDepthOfField(bool enabled) { m_depthOfField = enabled; }
    bool GetDepthOfField() const { return m_depthOfField; }
    void SetMotionBlur(bool enabled) { m_motionBlur = enabled; }
    bool GetMotionBlur() const { return m_motionBlur; }
    void SetLodBias(float bias) { m_lodBias = bias; }
    float GetLodBias() const { return m_lodBias; }
    GraphicsOptions GetGraphicsOptions() const;

    // Look controls, applied live (multipliers on the player's base values,
    // clamped to 0.05-10).
    void SetMouseSensitivity(float multiplier) { m_mouseSensitivity = multiplier; }
    float GetMouseSensitivity() const { return m_mouseSensitivity; }
    void SetGamepadLookSensitivity(float multiplier) { m_gamepadLookSensitivity = multiplier; }
    float GetGamepadLookSensitivity() const { return m_gamepadLookSensitivity; }
    void SetLookYInverted(bool inverted) { m_invertLookY = inverted; }
    bool IsLookYInverted() const { return m_invertLookY; }
    // Gamepad rumble (InputRumble), applied live.
    void SetGamepadVibrationEnabled(bool enabled) { m_gamepadVibration = enabled; }
    bool IsGamepadVibrationEnabled() const { return m_gamepadVibration; }

    // Audio volumes (0-1), applied live. A bus volume multiplies the master
    // volume: Effects, Music, Ambient, Voice and Ui (audio_system.h).
    void SetMasterVolume(float volume);
    float GetMasterVolume() const { return m_masterVolume; }
    void SetAudioBusVolume(AudioBus bus, float volume);
    float GetAudioBusVolume(AudioBus bus) const;
    // Steam Audio, applied live: binaural HRTF (headphones) or speaker panning, and reflections.
    void SetHeadphoneSpatialization(bool enabled);
    bool GetHeadphoneSpatialization() const { return m_headphoneSpatialization; }
    void SetAudioReflections(bool enabled);
    bool GetAudioReflections() const { return m_audioReflections; }
    void ApplyAudioSettings();

    // Player consent to upload crash reports (docs/guides/crash-reporting.md). Off until
    // the game asks; applied live.
    void SetCrashReportUploadEnabled(bool enabled);
    bool IsCrashReportUploadEnabled() const { return m_crashReportUpload; }

    // "auto" follows the OS language. -language=xx overrides it without saving.
    void SetLanguage(std::string_view language);
    const std::string& GetLanguage() const { return m_language; }
    void ApplyLanguageSettings();

    // Takes effect on the next launch (the renderer can't be swapped live).
    void SetPreferredRenderer(RendererBackend backend) { m_preferredRenderer = backend; }
    RendererBackend GetPreferredRenderer() const { return m_preferredRenderer; }

    // Dirty state (compared with what is currently applied)
    bool IsDirty() const;
    bool IsScreenResolutionDirty() const;
    bool IsFullscreenModeDirty() const;
    bool IsVSyncDirty() const;

    // Apply / persistence
    // ApplySettings = ApplyResolutionSettings + ApplyNonResolutionSettings + SaveSettings.
    // Command line overrides (-ResX= -ResY= -windowed -fullscreen -borderless
    // -vsync -novsync -fps=) affect what is applied but are never saved.
    virtual void ApplySettings(bool checkForCommandLineOverrides);
    virtual void ApplyResolutionSettings(bool checkForCommandLineOverrides);
    virtual void ApplyNonResolutionSettings();

    // Video mode confirmation, for "keep these settings?" prompts.
    void ConfirmVideoMode();
    void RevertVideoMode();

    virtual void LoadSettings(bool forceReload = false);
    virtual void SaveSettings();
    virtual void ValidateSettings();
    virtual void SetToDefaults();
    // Discards unapplied changes: reloads the values that are currently in effect.
    void ResetToCurrentSettings();

    std::string GetSettingsFilePath() const;
    std::string GetDefaultSettingsFilePath() const;

    // Custom key/value settings, saved in [CustomSettings]
    void SetCustomString(std::string_view key, std::string_view value);
    void SetCustomFloat(std::string_view key, float value);
    void SetCustomInt(std::string_view key, int value);
    void SetCustomBool(std::string_view key, bool value);
    std::string GetCustomString(std::string_view key, std::string_view fallback = {}) const;
    float GetCustomFloat(std::string_view key, float fallback) const;
    int GetCustomInt(std::string_view key, int fallback) const;
    bool GetCustomBool(std::string_view key, bool fallback) const;

    // Engine wiring (called by the engine, not by game code)
    void AttachEngine(AppWindow* window, IRenderer* renderer, const AppConfig* defaults);
    void AttachAudio(AudioSystem* audio);
    void SetActiveInstance(bool active);

protected:
    // Subclass hooks for game specific settings stored in the same file.
    virtual void LoadCustomSettings(const IniFile& ini) { (void)ini; }
    virtual void SaveCustomSettings(IniFile& ini) const { (void)ini; }

    static constexpr const char* kSection = "GameSettings";
    static constexpr const char* kCustomSection = "CustomSettings";

    const AppConfig& Defaults() const;
    AppWindow* Window() const { return m_window; }
    IRenderer* Renderer() const { return m_renderer; }

private:
    struct AppliedState
    {
        IntPoint resolution;
        WindowMode fullscreenMode = WindowMode::Windowed;
        int displayIndex = 0;
        bool vsync = true;
        bool valid = false;
    };

    void ReadFromIni(const IniFile& ini);
    void WriteToIni(IniFile& ini) const;

    // Saved values (Unreal key names in comments where they match).
    IntPoint m_resolution = { 1280, 720 }; // ResolutionSizeX/Y
    IntPoint m_lastConfirmedResolution = { 1280, 720 }; // LastUserConfirmedResolutionSizeX/Y
    WindowMode m_fullscreenMode = WindowMode::Windowed; // FullscreenMode
    WindowMode m_lastConfirmedFullscreenMode = WindowMode::Windowed; // LastConfirmedFullscreenMode
    WindowMode m_preferredFullscreenMode = WindowMode::WindowedFullscreen; // PreferredFullscreenMode
    int m_displayIndex = 0;
    bool m_vsync = true; // bUseVSync
    float m_frameRateLimit = 0.0f; // FrameRateLimit
    float m_resolutionScale = 100.0f; // ResolutionScale (percent)
    RendererBackend m_preferredRenderer = RendererBackend::Auto;
    ShadowQuality m_shadowQuality = ShadowQuality::High; // ShadowQuality (0-3)
    int m_msaaSamples = 4; // AntiAliasing
    PostAntiAliasing m_postAntiAliasing = PostAntiAliasing::Off; // PostAntiAliasing
    int m_anisotropy = 8; // AnisotropicFiltering
    float m_shadowDistance = 60.0f; // ShadowDistance
    bool m_bloom = true; // bBloom
    bool m_occlusionCulling = true; // bOcclusionCulling
    bool m_ambientOcclusion = true; // bAmbientOcclusion
    bool m_contactShadows = true; // bContactShadows
    bool m_screenSpaceReflections = true; // bScreenSpaceReflections
    bool m_depthOfField = true; // bDepthOfField
    bool m_motionBlur = true; // bMotionBlur
    float m_lodBias = 1.0f; // LodBias
    float m_mouseSensitivity = 1.0f; // MouseSensitivity
    float m_gamepadLookSensitivity = 1.0f; // GamepadLookSensitivity
    bool m_invertLookY = false; // bInvertLookY
    bool m_gamepadVibration = true; // bGamepadVibration
    bool m_crashReportUpload = false; // bCrashReportUpload
    std::string m_language = "auto"; // Language
    float m_masterVolume = 1.0f; // MasterVolume
    float m_busVolumes[static_cast<size_t>(AudioBus::Count)] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f }; // <Bus>Volume
    bool m_headphoneSpatialization = true; // bHeadphoneSpatialization
    bool m_audioReflections = true; // bAudioReflections

    std::string m_appliedLanguage;
    bool m_languageApplied = false;

    IniFile m_ini; // whole document, so unknown sections survive a save
    bool m_loaded = false;
    AppliedState m_applied;

    AppWindow* m_window = nullptr;
    IRenderer* m_renderer = nullptr;
    const AppConfig* m_defaults = nullptr;
    AudioSystem* m_audio = nullptr;
};

// Global accessor (Unreal: UGameUserSettings::GetGameUserSettings()).
inline GameSettings* GetGameSettings()
{
    return GameSettings::GetGameSettings();
}

template<typename T>
T* GetGameSettings()
{
    return dynamic_cast<T*>(GameSettings::GetGameSettings());
}
