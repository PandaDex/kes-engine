#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "game_settings.h"
#include "embedded_config.h"
#include "crash_reporter.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include "command_line.h"
#include "engine_configuration.h"
#include "file_paths.h"
#include "localization.h"
#include "logger.h"
#include "render_backend.h"
#include "window.h"
#include <iterator>
#include "profiler.h"

namespace
{
    GameSettings* gActiveSettings = nullptr;

    constexpr float kMinResolutionScale = 10.0f;
    constexpr float kMaxResolutionScale = 100.0f;
    constexpr float kMaxFrameRateLimit = 1000.0f;

    const char* WindowModeToString(WindowMode mode)
    {
        switch (mode)
        {
        case WindowMode::Fullscreen:
            return "Fullscreen";
        case WindowMode::WindowedFullscreen:
            return "WindowedFullscreen";
        default:
            return "Windowed";
        }
    }

    WindowMode WindowModeFromString(const std::string& text, WindowMode fallback)
    {
        if (text == "Fullscreen" || text == "0")
            return WindowMode::Fullscreen;
        if (text == "WindowedFullscreen" || text == "1")
            return WindowMode::WindowedFullscreen;
        if (text == "Windowed" || text == "2")
            return WindowMode::Windowed;
        return fallback;
    }

    const char* PostAntiAliasingToString(PostAntiAliasing mode)
    {
        switch (mode)
        {
        case PostAntiAliasing::FXAA:
            return "FXAA";
        case PostAntiAliasing::CMAA2:
            return "CMAA2";
        case PostAntiAliasing::TAA:
            return "TAA";
        default:
            return "Off";
        }
    }

    PostAntiAliasing PostAntiAliasingFromString(const std::string& text, PostAntiAliasing fallback)
    {
        if (SDL_strcasecmp(text.c_str(), "Off") == 0 || SDL_strcasecmp(text.c_str(), "None") == 0 || text == "0")
            return PostAntiAliasing::Off;
        if (SDL_strcasecmp(text.c_str(), "FXAA") == 0 || text == "1")
            return PostAntiAliasing::FXAA;
        if (SDL_strcasecmp(text.c_str(), "CMAA2") == 0 || text == "2")
            return PostAntiAliasing::CMAA2;
        if (SDL_strcasecmp(text.c_str(), "TAA") == 0 || text == "3")
            return PostAntiAliasing::TAA;
        return fallback;
    }

    // Values that are actually applied: saved settings plus command line overrides.
    struct EffectiveVideoMode
    {
        IntPoint resolution;
        WindowMode mode;
    };
}

GameSettings* GameSettings::GetGameSettings()
{
    return gActiveSettings;
}

void GameSettings::SetActiveInstance(bool active)
{
    if (active)
        gActiveSettings = this;
    else if (gActiveSettings == this)
        gActiveSettings = nullptr;
}

void GameSettings::AttachEngine(AppWindow* window, IRenderer* renderer, const AppConfig* defaults)
{
    m_window = window;
    m_renderer = renderer;
    m_defaults = defaults;
}

void GameSettings::AttachAudio(AudioSystem* audio)
{
    m_audio = audio;
    ApplyAudioSettings();
}

void GameSettings::SetMasterVolume(float volume)
{
    m_masterVolume = volume;
    ApplyAudioSettings();
}

void GameSettings::SetHeadphoneSpatialization(bool enabled)
{
    m_headphoneSpatialization = enabled;
    ApplyAudioSettings();
}

void GameSettings::SetAudioReflections(bool enabled)
{
    m_audioReflections = enabled;
    ApplyAudioSettings();
}

void GameSettings::SetAudioBusVolume(AudioBus bus, float volume)
{
    if (bus >= AudioBus::Count)
        return;
    m_busVolumes[static_cast<size_t>(bus)] = volume;
    ApplyAudioSettings();
}

float GameSettings::GetAudioBusVolume(AudioBus bus) const
{
    return bus < AudioBus::Count ? m_busVolumes[static_cast<size_t>(bus)] : 0.0f;
}

void GameSettings::ApplyAudioSettings()
{
    auto fix = [](float& value)
    {
        value = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 1.0f;
    };
    fix(m_masterVolume);
    for (float& volume : m_busVolumes)
        fix(volume);
    if (!m_audio)
        return;
    m_audio->SetMasterVolume(m_masterVolume);
    for (size_t bus = 0; bus < static_cast<size_t>(AudioBus::Count); ++bus)
        m_audio->SetBusVolume(static_cast<AudioBus>(bus), m_busVolumes[bus]);
    SpatialAudioSettings spatial = m_audio->GetSpatialAudioSettings();
    spatial.hrtf = m_headphoneSpatialization;
    spatial.reflections = m_audioReflections;
    m_audio->SetSpatialAudioSettings(spatial);
}

const AppConfig& GameSettings::Defaults() const
{
    static const AppConfig fallback = {};
    return m_defaults ? *m_defaults : fallback;
}

// Screen

void GameSettings::SetScreenResolution(IntPoint resolution)
{
    m_resolution = resolution;
}

IntPoint GameSettings::GetDesktopResolution() const
{
    return ::GetDesktopResolution(m_displayIndex);
}

std::vector<IntPoint> GameSettings::GetSupportedFullscreenResolutions() const
{
    return ::GetSupportedFullscreenResolutions(m_displayIndex);
}

void GameSettings::SetFullscreenMode(WindowMode mode)
{
    m_fullscreenMode = mode;
}

void GameSettings::SetPreferredFullscreenMode(WindowMode mode)
{
    m_preferredFullscreenMode = mode == WindowMode::Windowed ? WindowMode::WindowedFullscreen : mode;
}

void GameSettings::SetDisplayIndex(int displayIndex)
{
    m_displayIndex = displayIndex;
}

void GameSettings::SetFrameRateLimit(float framesPerSecond)
{
    m_frameRateLimit = framesPerSecond;
}

void GameSettings::SetResolutionScaleValue(float percent)
{
    m_resolutionScale = percent;
}

void GameSettings::SetResolutionScaleNormalized(float normalized)
{
    normalized = std::clamp(normalized, 0.0f, 1.0f);
    m_resolutionScale = kMinResolutionScale + (kMaxResolutionScale - kMinResolutionScale) * normalized;
}

float GameSettings::GetResolutionScaleNormalized() const
{
    return (std::clamp(m_resolutionScale, kMinResolutionScale, kMaxResolutionScale) - kMinResolutionScale) /
        (kMaxResolutionScale - kMinResolutionScale);
}

IntPoint GameSettings::GetRenderResolution() const
{
    const float scale = std::clamp(m_resolutionScale, kMinResolutionScale, kMaxResolutionScale) / 100.0f;
    IntPoint base = { Defaults().renderWidth, Defaults().renderHeight };
    if (m_window && m_window->pixelWidth > 0 && m_window->pixelHeight > 0)
        base = { m_window->pixelWidth, m_window->pixelHeight };
    return {
        std::max(1, static_cast<int>(std::lround(base.x * scale))),
        std::max(1, static_cast<int>(std::lround(base.y * scale)))
    };
}

GraphicsOptions GameSettings::GetGraphicsOptions() const
{
    GraphicsOptions options;
    options.msaaSamples = m_msaaSamples;
    options.postAntiAliasing = m_postAntiAliasing;
    options.shadowQuality = m_shadowQuality;
    options.anisotropy = m_anisotropy;
    options.shadowDistance = m_shadowDistance;
    options.bloom = m_bloom;
    options.ambientOcclusion = m_ambientOcclusion;
    options.contactShadows = m_contactShadows;
    options.screenSpaceReflections = m_screenSpaceReflections;
    options.depthOfField = m_depthOfField;
    options.motionBlur = m_motionBlur;
    options.lodBias = m_lodBias;
    options.occlusionCulling = m_occlusionCulling;
    return options;
}

// Dirty state

bool GameSettings::IsScreenResolutionDirty() const
{
    return !m_applied.valid || m_applied.resolution != m_resolution || m_applied.displayIndex != m_displayIndex;
}

bool GameSettings::IsFullscreenModeDirty() const
{
    return !m_applied.valid || m_applied.fullscreenMode != m_fullscreenMode;
}

bool GameSettings::IsVSyncDirty() const
{
    return !m_applied.valid || m_applied.vsync != m_vsync;
}

bool GameSettings::IsDirty() const
{
    return IsScreenResolutionDirty() || IsFullscreenModeDirty() || IsVSyncDirty();
}

// Apply

void GameSettings::ApplySettings(bool checkForCommandLineOverrides)
{
    KES_ZONE_FN(CORE);
    ApplyResolutionSettings(checkForCommandLineOverrides);
    ApplyNonResolutionSettings();

    if (checkForCommandLineOverrides)
    {
        bool vsync = m_vsync;
        if (CommandLineHasFlag("vsync"))
            vsync = true;
        if (CommandLineHasFlag("novsync"))
            vsync = false;
        if (m_renderer && vsync != m_vsync)
            m_renderer->SetVSync(vsync);
    }

    SaveSettings();
}

void GameSettings::ApplyResolutionSettings(bool checkForCommandLineOverrides)
{
    ValidateSettings();

    EffectiveVideoMode effective = { m_resolution, m_fullscreenMode };
    if (checkForCommandLineOverrides)
    {
        CommandLineGetInt("ResX", effective.resolution.x);
        CommandLineGetInt("ResY", effective.resolution.y);
        if (CommandLineHasFlag("windowed"))
            effective.mode = WindowMode::Windowed;
        if (CommandLineHasFlag("borderless") || CommandLineHasFlag("windowedfullscreen"))
            effective.mode = WindowMode::WindowedFullscreen;
        if (CommandLineHasFlag("fullscreen"))
            effective.mode = WindowMode::Fullscreen;
    }

    if (m_window)
    {
        SetAppWindowMode(*m_window, effective.mode, effective.resolution, m_displayIndex);
        if (m_renderer && IsAppWindowRenderable(*m_window))
            m_renderer->Resize(m_window->pixelWidth, m_window->pixelHeight);
    }

    m_applied.resolution = m_resolution;
    m_applied.fullscreenMode = m_fullscreenMode;
    m_applied.displayIndex = m_displayIndex;
    m_applied.valid = true;
}

void GameSettings::ApplyNonResolutionSettings()
{
    ValidateSettings();

    if (m_renderer)
    {
        m_renderer->SetGraphicsOptions(GetGraphicsOptions());
        m_renderer->SetVSync(m_vsync);
        const IntPoint renderResolution = GetRenderResolution();
        m_renderer->SetRenderResolution(renderResolution.x, renderResolution.y);
    }
    m_applied.vsync = m_vsync;
    ApplyAudioSettings();
    ApplyLanguageSettings();
    // The frame rate limit is read by the engine loop every frame.
}

void GameSettings::SetLanguage(std::string_view language)
{
    const std::string normalized = LocalizationNormalizeLanguageCode(language);
    m_language = normalized.empty() ? "auto" : normalized;
}

void GameSettings::ApplyLanguageSettings()
{
    std::string language = m_language;
    std::string commandLine;
    if (CommandLineGetValue("language", commandLine) && !commandLine.empty())
        language = commandLine;

    if (m_languageApplied && language == m_appliedLanguage)
        return;
    LocalizationSetLanguage(language);
    m_appliedLanguage = language;
    m_languageApplied = true;
}

void GameSettings::ConfirmVideoMode()
{
    m_lastConfirmedResolution = m_resolution;
    m_lastConfirmedFullscreenMode = m_fullscreenMode;
}

void GameSettings::RevertVideoMode()
{
    m_resolution = m_lastConfirmedResolution;
    m_fullscreenMode = m_lastConfirmedFullscreenMode;
}

void GameSettings::ResetToCurrentSettings()
{
    if (!m_applied.valid)
        return;
    m_resolution = m_applied.resolution;
    m_fullscreenMode = m_applied.fullscreenMode;
    m_displayIndex = m_applied.displayIndex;
    m_vsync = m_applied.vsync;
}

// Defaults / validation

void GameSettings::SetToDefaults()
{
    const AppConfig& defaults = Defaults();
    m_resolution = { defaults.windowWidth, defaults.windowHeight };
    m_lastConfirmedResolution = m_resolution;
    m_fullscreenMode = defaults.windowMode;
    m_lastConfirmedFullscreenMode = m_fullscreenMode;
    m_preferredFullscreenMode = WindowMode::WindowedFullscreen;
    m_displayIndex = 0;
    m_vsync = defaults.vsync;
    m_frameRateLimit = defaults.frameRateLimit;
    m_resolutionScale = 100.0f;
    m_preferredRenderer = RendererBackend::Auto;
    m_mouseSensitivity = 1.0f;
    m_gamepadLookSensitivity = 1.0f;
    m_invertLookY = false;
    m_gamepadVibration = true;
    m_crashReportUpload = false;
    m_language = "auto";
    m_masterVolume = 1.0f;
    m_headphoneSpatialization = true;
    m_audioReflections = true;
    std::fill(std::begin(m_busVolumes), std::end(m_busVolumes), 1.0f);
    m_shadowQuality = ShadowQuality::High;
    m_msaaSamples = 4;
    m_postAntiAliasing = PostAntiAliasing::Off;
    m_anisotropy = 8;
    m_shadowDistance = 60.0f;
    m_bloom = true;
    m_ambientOcclusion = true;
    m_contactShadows = true;
    m_screenSpaceReflections = true;
    m_depthOfField = true;
    m_motionBlur = true;
    m_lodBias = 1.0f;
    m_occlusionCulling = true;
}

void GameSettings::ValidateSettings()
{
    const int displayCount = GetDisplayCount();
    if (m_displayIndex < 0 || (displayCount > 0 && m_displayIndex >= displayCount))
        m_displayIndex = 0;

    // Resolutions: keep windowed sizes inside the desktop; zero means "desktop".
    const IntPoint desktop = ::GetDesktopResolution(m_displayIndex);
    auto fix = [&](IntPoint& value)
    {
        if (value.x <= 0 || value.y <= 0)
            value = desktop;
        value.x = std::clamp(value.x, 320, std::max(320, desktop.x * 2));
        value.y = std::clamp(value.y, 240, std::max(240, desktop.y * 2));
    };
    fix(m_resolution);
    fix(m_lastConfirmedResolution);
    if (m_fullscreenMode == WindowMode::Windowed)
    {
        m_resolution.x = std::min(m_resolution.x, desktop.x);
        m_resolution.y = std::min(m_resolution.y, desktop.y);
    }

    if (m_preferredFullscreenMode == WindowMode::Windowed)
        m_preferredFullscreenMode = WindowMode::WindowedFullscreen;

    if (!std::isfinite(m_frameRateLimit) || m_frameRateLimit < 0.0f)
        m_frameRateLimit = 0.0f;
    m_frameRateLimit = std::min(m_frameRateLimit, kMaxFrameRateLimit);

    if (!std::isfinite(m_resolutionScale))
        m_resolutionScale = 100.0f;
    m_resolutionScale = std::clamp(m_resolutionScale, kMinResolutionScale, kMaxResolutionScale);

    auto fixSensitivity = [](float& value)
    {
        if (!std::isfinite(value))
            value = 1.0f;
        value = std::clamp(value, 0.05f, 10.0f);
    };
    m_shadowQuality = static_cast<ShadowQuality>(std::clamp(static_cast<int>(m_shadowQuality), 0, 3));
    m_msaaSamples = m_msaaSamples >= 8 ? 8 : m_msaaSamples >= 4 ? 4
        : m_msaaSamples >= 2                                    ? 2
                                                                : 1;
    m_postAntiAliasing = static_cast<PostAntiAliasing>(std::clamp(static_cast<int>(m_postAntiAliasing), 0, static_cast<int>(PostAntiAliasing::TAA)));
    m_anisotropy = std::clamp(m_anisotropy, 1, 16);
    if (!std::isfinite(m_lodBias))
        m_lodBias = 1.0f;
    m_lodBias = std::clamp(m_lodBias, 0.25f, 4.0f);
    if (!std::isfinite(m_shadowDistance))
        m_shadowDistance = 60.0f;
    m_shadowDistance = std::clamp(m_shadowDistance, 5.0f, 500.0f);
    fixSensitivity(m_mouseSensitivity);
    fixSensitivity(m_gamepadLookSensitivity);
}

// Persistence

void GameSettings::SetCrashReportUploadEnabled(bool enabled)
{
    m_crashReportUpload = enabled;
    CrashReporterSetUploadConsent(enabled);
}

std::string GameSettings::GetSettingsFilePath() const
{
    // Per-user, writable location (e.g. %APPDATA%/<company>/<project>/ on Windows,
    // ~/.local/share/<company>/<project>/ on Linux).
    return (GetUserDataDirectory() / "Config" / "GameSettings.ini").string();
}

std::string GameSettings::GetDefaultSettingsFilePath() const
{
    return (GetExecutableDirectory() / "config" / "DefaultGameSettings.ini").string();
}

void GameSettings::ReadFromIni(const IniFile& ini)
{
    m_resolution.x = ini.GetInt(kSection, "ResolutionSizeX", m_resolution.x);
    m_resolution.y = ini.GetInt(kSection, "ResolutionSizeY", m_resolution.y);
    m_lastConfirmedResolution.x = ini.GetInt(kSection, "LastUserConfirmedResolutionSizeX", m_resolution.x);
    m_lastConfirmedResolution.y = ini.GetInt(kSection, "LastUserConfirmedResolutionSizeY", m_resolution.y);
    m_fullscreenMode = WindowModeFromString(ini.GetString(kSection, "FullscreenMode"), m_fullscreenMode);
    m_lastConfirmedFullscreenMode = WindowModeFromString(ini.GetString(kSection, "LastConfirmedFullscreenMode"), m_fullscreenMode);
    m_preferredFullscreenMode = WindowModeFromString(ini.GetString(kSection, "PreferredFullscreenMode"), m_preferredFullscreenMode);
    m_displayIndex = ini.GetInt(kSection, "DisplayIndex", m_displayIndex);
    m_vsync = ini.GetBool(kSection, "bUseVSync", m_vsync);
    m_frameRateLimit = ini.GetFloat(kSection, "FrameRateLimit", m_frameRateLimit);
    m_resolutionScale = ini.GetFloat(kSection, "ResolutionScale", m_resolutionScale);
    m_shadowQuality = static_cast<ShadowQuality>(ini.GetInt(kSection, "ShadowQuality", static_cast<int>(m_shadowQuality)));
    m_msaaSamples = ini.GetInt(kSection, "AntiAliasing", m_msaaSamples);
    m_postAntiAliasing = PostAntiAliasingFromString(ini.GetString(kSection, "PostAntiAliasing"), m_postAntiAliasing);
    m_anisotropy = ini.GetInt(kSection, "AnisotropicFiltering", m_anisotropy);
    m_shadowDistance = ini.GetFloat(kSection, "ShadowDistance", m_shadowDistance);
    m_bloom = ini.GetBool(kSection, "bBloom", m_bloom);
    m_ambientOcclusion = ini.GetBool(kSection, "bAmbientOcclusion", m_ambientOcclusion);
    m_contactShadows = ini.GetBool(kSection, "bContactShadows", m_contactShadows);
    m_screenSpaceReflections = ini.GetBool(kSection, "bScreenSpaceReflections", m_screenSpaceReflections);
    m_depthOfField = ini.GetBool(kSection, "bDepthOfField", m_depthOfField);
    m_motionBlur = ini.GetBool(kSection, "bMotionBlur", m_motionBlur);
    m_lodBias = ini.GetFloat(kSection, "LodBias", m_lodBias);
    m_occlusionCulling = ini.GetBool(kSection, "bOcclusionCulling", m_occlusionCulling);
    m_mouseSensitivity = ini.GetFloat(kSection, "MouseSensitivity", m_mouseSensitivity);
    m_gamepadLookSensitivity = ini.GetFloat(kSection, "GamepadLookSensitivity", m_gamepadLookSensitivity);
    m_invertLookY = ini.GetBool(kSection, "bInvertLookY", m_invertLookY);
    m_gamepadVibration = ini.GetBool(kSection, "bGamepadVibration", m_gamepadVibration);
    m_crashReportUpload = ini.GetBool(kSection, "bCrashReportUpload", m_crashReportUpload);
    m_language = ini.GetString(kSection, "Language", m_language);
    m_masterVolume = ini.GetFloat(kSection, "MasterVolume", m_masterVolume);
    for (size_t bus = 0; bus < static_cast<size_t>(AudioBus::Count); ++bus)
        m_busVolumes[bus] = ini.GetFloat(kSection, std::string(AudioBusName(static_cast<AudioBus>(bus))) + "Volume", m_busVolumes[bus]);
    m_headphoneSpatialization = ini.GetBool(kSection, "bHeadphoneSpatialization", m_headphoneSpatialization);
    m_audioReflections = ini.GetBool(kSection, "bAudioReflections", m_audioReflections);

    RendererBackend renderer = m_preferredRenderer;
    const std::string rendererName = ini.GetString(kSection, "PreferredRenderer", RendererBackendName(m_preferredRenderer));
    if (ParseRendererBackend(rendererName.c_str(), renderer))
        m_preferredRenderer = renderer;
}

void GameSettings::WriteToIni(IniFile& ini) const
{
    ini.SetInt(kSection, "Version", kSettingsVersion);
    ini.SetInt(kSection, "ResolutionSizeX", m_resolution.x);
    ini.SetInt(kSection, "ResolutionSizeY", m_resolution.y);
    ini.SetInt(kSection, "LastUserConfirmedResolutionSizeX", m_lastConfirmedResolution.x);
    ini.SetInt(kSection, "LastUserConfirmedResolutionSizeY", m_lastConfirmedResolution.y);
    ini.SetString(kSection, "FullscreenMode", WindowModeToString(m_fullscreenMode));
    ini.SetString(kSection, "LastConfirmedFullscreenMode", WindowModeToString(m_lastConfirmedFullscreenMode));
    ini.SetString(kSection, "PreferredFullscreenMode", WindowModeToString(m_preferredFullscreenMode));
    ini.SetInt(kSection, "DisplayIndex", m_displayIndex);
    ini.SetBool(kSection, "bUseVSync", m_vsync);
    ini.SetFloat(kSection, "FrameRateLimit", m_frameRateLimit);
    ini.SetFloat(kSection, "ResolutionScale", m_resolutionScale);
    ini.SetInt(kSection, "ShadowQuality", static_cast<int>(m_shadowQuality));
    ini.SetInt(kSection, "AntiAliasing", m_msaaSamples);
    ini.SetString(kSection, "PostAntiAliasing", PostAntiAliasingToString(m_postAntiAliasing));
    ini.SetInt(kSection, "AnisotropicFiltering", m_anisotropy);
    ini.SetFloat(kSection, "ShadowDistance", m_shadowDistance);
    ini.SetBool(kSection, "bBloom", m_bloom);
    ini.SetBool(kSection, "bAmbientOcclusion", m_ambientOcclusion);
    ini.SetBool(kSection, "bContactShadows", m_contactShadows);
    ini.SetBool(kSection, "bScreenSpaceReflections", m_screenSpaceReflections);
    ini.SetBool(kSection, "bDepthOfField", m_depthOfField);
    ini.SetBool(kSection, "bMotionBlur", m_motionBlur);
    ini.SetFloat(kSection, "LodBias", m_lodBias);
    ini.SetBool(kSection, "bOcclusionCulling", m_occlusionCulling);
    ini.SetFloat(kSection, "MouseSensitivity", m_mouseSensitivity);
    ini.SetFloat(kSection, "GamepadLookSensitivity", m_gamepadLookSensitivity);
    ini.SetBool(kSection, "bInvertLookY", m_invertLookY);
    ini.SetBool(kSection, "bGamepadVibration", m_gamepadVibration);
    ini.SetBool(kSection, "bCrashReportUpload", m_crashReportUpload);
    ini.SetString(kSection, "Language", m_language);
    ini.SetFloat(kSection, "MasterVolume", m_masterVolume);
    for (size_t bus = 0; bus < static_cast<size_t>(AudioBus::Count); ++bus)
        ini.SetFloat(kSection, std::string(AudioBusName(static_cast<AudioBus>(bus))) + "Volume", m_busVolumes[bus]);
    ini.SetBool(kSection, "bHeadphoneSpatialization", m_headphoneSpatialization);
    ini.SetBool(kSection, "bAudioReflections", m_audioReflections);
    ini.SetString(kSection, "PreferredRenderer", RendererBackendName(m_preferredRenderer));
}

void GameSettings::LoadSettings(bool forceReload)
{
    KES_ZONE_FN(CORE);
    if (m_loaded && !forceReload)
        return;

    SetToDefaults();

    // Project defaults shipped with the game, then the player's file on top.
    IniFile defaults;
    std::string defaultsText;
    bool embeddedDefaults = false;
    const bool haveDefaults = ReadConfigFile(GetDefaultSettingsFilePath(), defaultsText, &embeddedDefaults);
    if (haveDefaults)
        defaults.LoadFromString(defaultsText);

    IniFile user;
    const std::string userPath = GetSettingsFilePath();
    bool haveUser = user.LoadFromFile(userPath);
    if (haveUser && user.GetInt(kSection, "Version", 0) < kSettingsVersion)
    {
        EngineLogf("Settings file %s is from an older version; resetting to defaults.", userPath.c_str());
        user.Clear();
        haveUser = false;
    }

    m_ini = defaults;
    m_ini.Merge(user);

    ReadFromIni(m_ini);
    LoadCustomSettings(m_ini);
    ValidateSettings();
    m_loaded = true;

    EngineLogf("game settings loaded (%s%s): %dx%d %s, vsync %s, fps limit %.0f, resolution scale %.0f%%.",
        haveUser ? userPath.c_str() : "no user file",
        haveDefaults ? (embeddedDefaults ? ", with embedded project defaults" : ", with project defaults") : "",
        m_resolution.x, m_resolution.y, WindowModeToString(m_fullscreenMode),
        m_vsync ? "on" : "off", m_frameRateLimit, m_resolutionScale);
}

void GameSettings::SaveSettings()
{
    KES_ZONE_FN(CORE);
    WriteToIni(m_ini);
    SaveCustomSettings(m_ini);

    const std::string path = GetSettingsFilePath();
    if (!m_ini.SaveToFile(path))
        EngineLogf("Failed to save game settings to %s.", path.c_str());
}

// Custom values

void GameSettings::SetCustomString(std::string_view key, std::string_view value)
{
    m_ini.SetString(kCustomSection, key, value);
}
void GameSettings::SetCustomFloat(std::string_view key, float value)
{
    m_ini.SetFloat(kCustomSection, key, value);
}
void GameSettings::SetCustomInt(std::string_view key, int value)
{
    m_ini.SetInt(kCustomSection, key, value);
}
void GameSettings::SetCustomBool(std::string_view key, bool value)
{
    m_ini.SetBool(kCustomSection, key, value);
}
std::string GameSettings::GetCustomString(std::string_view key, std::string_view fallback) const
{
    return m_ini.GetString(kCustomSection, key, fallback);
}
float GameSettings::GetCustomFloat(std::string_view key, float fallback) const
{
    return m_ini.GetFloat(kCustomSection, key, fallback);
}
int GameSettings::GetCustomInt(std::string_view key, int fallback) const
{
    return m_ini.GetInt(kCustomSection, key, fallback);
}
bool GameSettings::GetCustomBool(std::string_view key, bool fallback) const
{
    return m_ini.GetBool(kCustomSection, key, fallback);
}
