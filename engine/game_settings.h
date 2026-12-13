#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "ini_file.h"
#include "shared.h"
#include "render_backend.h"
#include "audio_system.h"

struct AppWindow;
class IRenderer;
class AudioSystem;

// Player-facing engine settings, modelled on Unreal's UGameUserSettings.
class GameSettings
{
public:
    // Bump to reset every player's settings file to defaults (e.g. after a setting changes meaning).
    static constexpr int kSettingsVersion = 1;

    GameSettings() = default;
    virtual ~GameSettings() = default;

    static GameSettings* GetGameSettings();

    void SetScreenResolution(IntPoint resolution);
    IntPoint GetScreenResolution() const { return m_resolution; }
    IntPoint GetLastConfirmedScreenResolution() const { return m_lastConfirmedResolution; }
    IntPoint GetDesktopResolution() const;
    std::vector<IntPoint> GetSupportedFullscreenResolutions() const;

    void SetFullscreenMode(WindowMode mode);
    WindowMode GetFullscreenMode() const { return m_fullscreenMode; }
    WindowMode GetLastConfirmedFullscreenMode() const { return m_lastConfirmedFullscreenMode; }
    void SetPreferredFullscreenMode(WindowMode mode);
    WindowMode GetPreferredFullscreenMode() const { return m_preferredFullscreenMode; }

    void SetDisplayIndex(int displayIndex);
    int GetDisplayIndex() const { return m_displayIndex; }

    void SetVSyncEnabled(bool enabled) { m_vsync = enabled; }
    bool IsVSyncEnabled() const { return m_vsync; }

    // 0 = unlimited.
    void SetFrameRateLimit(float framesPerSecond);
    float GetFrameRateLimit() const { return m_frameRateLimit; }

    // Percent of the window's pixel size, like Unreal's r.ScreenPercentage.
    void SetResolutionScaleValue(float percent);
    float GetResolutionScaleValue() const { return m_resolutionScale; }
    void SetResolutionScaleNormalized(float normalized);
    float GetResolutionScaleNormalized() const;
    IntPoint GetRenderResolution() const;

    void SetShadowQuality(ShadowQuality quality) { m_shadowQuality = quality; }
    ShadowQuality GetShadowQuality() const { return m_shadowQuality; }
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

    // Multipliers on the player's base values, clamped to 0.05-10.
    void SetMouseSensitivity(float multiplier) { m_mouseSensitivity = multiplier; }
    float GetMouseSensitivity() const { return m_mouseSensitivity; }
    void SetGamepadLookSensitivity(float multiplier) { m_gamepadLookSensitivity = multiplier; }
    float GetGamepadLookSensitivity() const { return m_gamepadLookSensitivity; }
    void SetLookYInverted(bool inverted) { m_invertLookY = inverted; }
    bool IsLookYInverted() const { return m_invertLookY; }
    void SetGamepadVibrationEnabled(bool enabled) { m_gamepadVibration = enabled; }
    bool IsGamepadVibrationEnabled() const { return m_gamepadVibration; }

    // A bus volume multiplies the master volume.
    void SetMasterVolume(float volume);
    float GetMasterVolume() const { return m_masterVolume; }
    void SetAudioBusVolume(AudioBus bus, float volume);
    float GetAudioBusVolume(AudioBus bus) const;
    void SetHeadphoneSpatialization(bool enabled);
    bool GetHeadphoneSpatialization() const { return m_headphoneSpatialization; }
    void SetAudioReflections(bool enabled);
    bool GetAudioReflections() const { return m_audioReflections; }
    void ApplyAudioSettings();

    // Off until the game asks the player.
    void SetCrashReportUploadEnabled(bool enabled);
    bool IsCrashReportUploadEnabled() const { return m_crashReportUpload; }

    // "auto" follows the OS language. -language=xx overrides it without saving.
    void SetLanguage(std::string_view language);
    const std::string& GetLanguage() const { return m_language; }
    void ApplyLanguageSettings();

    // Takes effect on the next launch (the renderer can't be swapped live).
    void SetPreferredRenderer(RendererBackend backend) { m_preferredRenderer = backend; }
    RendererBackend GetPreferredRenderer() const { return m_preferredRenderer; }

    bool IsDirty() const;
    bool IsScreenResolutionDirty() const;
    bool IsFullscreenModeDirty() const;
    bool IsVSyncDirty() const;

    // Command line overrides (-ResX= -windowed -vsync -fps= ...) are applied but never saved.
    virtual void ApplySettings(bool checkForCommandLineOverrides);
    virtual void ApplyResolutionSettings(bool checkForCommandLineOverrides);
    virtual void ApplyNonResolutionSettings();

    void ConfirmVideoMode();
    void RevertVideoMode();

    virtual void LoadSettings(bool forceReload = false);
    virtual void SaveSettings();
    virtual void ValidateSettings();
    virtual void SetToDefaults();
    void ResetToCurrentSettings();

    std::string GetSettingsFilePath() const;
    std::string GetDefaultSettingsFilePath() const;

    void SetCustomString(std::string_view key, std::string_view value);
    void SetCustomFloat(std::string_view key, float value);
    void SetCustomInt(std::string_view key, int value);
    void SetCustomBool(std::string_view key, bool value);
    std::string GetCustomString(std::string_view key, std::string_view fallback = {}) const;
    float GetCustomFloat(std::string_view key, float fallback) const;
    int GetCustomInt(std::string_view key, int fallback) const;
    bool GetCustomBool(std::string_view key, bool fallback) const;

    // Called by the engine, not by game code.
    void AttachEngine(AppWindow* window, IRenderer* renderer, const AppConfig* defaults);
    void AttachAudio(AudioSystem* audio);
    void SetActiveInstance(bool active);

protected:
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

    IntPoint m_resolution = { 1280, 720 };
    IntPoint m_lastConfirmedResolution = { 1280, 720 };
    WindowMode m_fullscreenMode = WindowMode::Windowed;
    WindowMode m_lastConfirmedFullscreenMode = WindowMode::Windowed;
    WindowMode m_preferredFullscreenMode = WindowMode::WindowedFullscreen;
    int m_displayIndex = 0;
    bool m_vsync = true;
    float m_frameRateLimit = 0.0f;
    float m_resolutionScale = 100.0f;
    RendererBackend m_preferredRenderer = RendererBackend::Auto;
    ShadowQuality m_shadowQuality = ShadowQuality::High;
    int m_msaaSamples = 4;
    PostAntiAliasing m_postAntiAliasing = PostAntiAliasing::Off;
    int m_anisotropy = 8;
    float m_shadowDistance = 60.0f;
    bool m_bloom = true;
    bool m_occlusionCulling = true;
    bool m_ambientOcclusion = true;
    bool m_contactShadows = true;
    bool m_screenSpaceReflections = true;
    bool m_depthOfField = true;
    bool m_motionBlur = true;
    float m_lodBias = 1.0f;
    float m_mouseSensitivity = 1.0f;
    float m_gamepadLookSensitivity = 1.0f;
    bool m_invertLookY = false;
    bool m_gamepadVibration = true;
    bool m_crashReportUpload = false;
    std::string m_language = "auto";
    float m_masterVolume = 1.0f;
    float m_busVolumes[static_cast<size_t>(AudioBus::Count)] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    bool m_headphoneSpatialization = true;
    bool m_audioReflections = true;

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

inline GameSettings* GetGameSettings()
{
    return GameSettings::GetGameSettings();
}

template<typename T>
T* GetGameSettings()
{
    return dynamic_cast<T*>(GameSettings::GetGameSettings());
}
