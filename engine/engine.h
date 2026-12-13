#pragma once

#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include "camera.h"
#include "game_settings.h"
#include "render_backend.h"
#include "entity.h"
#include "input.h"
#include "localization.h"
#include "shared.h"
#include "ui_system.h"
#include "window.h"
#include "world.h"
#include "platform/platform.h"

// How the mouse is used, same idea as Unreal's SetInputMode*:
//   GameOnly   cursor hidden and locked to the window (relative mouse), game gets all input
//   GameAndUI  cursor visible and free, game still gets keyboard/gamepad/buttons, no mouse look
//   UIOnly     cursor visible, game input actions read as idle (menus)
// The cursor is always released while the window is unfocused or minimized.
// The UI (app.ui) receives mouse and keyboard input in GameAndUI and UIOnly.
enum class InputMode
{
    GameOnly,
    GameAndUI,
    UIOnly,
};

struct EngineApp
{
    AppConfig config = {};
    AppWindow window = {};
    InputState input = {};
    std::unique_ptr<IRenderer> renderer; // active backend, created in EngineStart
    UiSystem ui; // HTML/CSS UI (ui_system.h), drawn over the scene
    Camera camera = {};
    SceneState sceneState = {};
    Platform* platform = nullptr;
    bool platformInitialized = false;
    World world = {};
    bool running = false;
    int exitCode = 0; // non-zero after a fatal runtime error
    unsigned long long prevProcessCpu = 0;
    unsigned long long prevCounter = 0;
    double performanceFrequency = 0.0;
    float fixedDt = 1.0f / 50.0f;
    float fixedAccumulator = 0.0f;
    bool sdlInitialized = false;
    bool worldInitialized = false;

    std::unique_ptr<GameSettings> settings;
    std::function<std::unique_ptr<GameSettings>()> settingsFactory; // EngineSetGameSettingsClass

    InputMode inputMode = InputMode::GameOnly;
    bool consoleOpen = false;
    InputMode inputModeBeforeConsole = InputMode::GameOnly;
    bool showMouseCursor = true; // for GameAndUI / UIOnly
    IntPoint rendererSize = {}; // last backbuffer size handed to the renderer
    unsigned long long frameDeadline = 0; // frame limiter, performance counter ticks
    int debugFrameCount = 0; // -debug-gpu-fault

    // Map loading. Queued loads (EngineLoadMap, entities, map scripts) call
    // onMapLoadBegin, draw one more frame (show a loading screen there), then
    // load, upload the level to the GPU and call onMapLoaded. The startup map
    // calls both from EngineStart, without the extra frame. Set before EngineStart.
    std::function<void(EngineApp& app, const std::string& mapName)> onMapLoadBegin;
    std::function<void(EngineApp& app, const std::string& mapName, bool loaded)> onMapLoaded;
    // Runs after the UI documents were reloaded for a new language, so any
    // Rml::ElementDocument pointers held from before are dangling.
    std::function<void(EngineApp& app)> onLanguageChanged;
    // Map loaded by EngineStart. Empty = the project's StartupMap (.kproject),
    // else ENGINE_STARTUP_MAP. Set before EngineStart to override both.
    std::string startupMap;
    uint64_t localizationGeneration = 0;
    std::string loadingMap; // announced, loads after this frame is drawn
    bool loadingFrameDrawn = false;
    uint64_t preloadedLevel = 0; // World::GetLevelGeneration the GPU has
};

// On failure the player has been told why and everything is already shut down.
bool EngineStart(EngineApp& app);
bool EngineTick(EngineApp& app);
void EngineShutdown(EngineApp& app);
void EngineRegisterEntityClass(EngineApp& app, const std::string& className, EntityFactoryFunction factory);
void EngineSetPlayerClass(EngineApp& app, const std::string& className);

// Stores the process command line (see command_line.h). Call before EngineStart.
void EngineSetCommandLine(int argc, const char* const* argv);

// Default startup map for EngineStart. kes_add_game calls this from a generated
// source file with the StartupMap of the game's .kproject.
void EngineSetProjectStartupMap(const char* mapName);
// Window title, user data folder (<company>/<name>) and build version. Set the same
// way from the Name, Company and Version of the .kproject; null or empty keeps the default.
void EngineSetProjectInfo(const char* name, const char* company, const char* version);

// Mouse / cursor
void EngineSetInputMode(EngineApp& app, InputMode mode);
InputMode EngineGetInputMode(const EngineApp& app);
void EngineSetShowMouseCursor(EngineApp& app, bool show);

// Loads a map at the end of the frame, with a loading frame first (onMapLoadBegin).
void EngineLoadMap(EngineApp& app, const std::string& mapName);

// Pause: entities stop updating and audio is paused, rendering and UI go on
// (World::SetPaused). Typically paired with InputMode::UIOnly for a pause menu.
void EngineSetPaused(EngineApp& app, bool paused);
bool EngineIsPaused(const EngineApp& app);

// Window helpers
void EngineSetWindowTitle(EngineApp& app, const char* title);
// Windowed <-> preferred fullscreen mode (also bound to Alt+Enter). Saved to settings.
void EngineToggleFullscreen(EngineApp& app);

GameSettings& EngineGetGameSettings(EngineApp& app);

// HTML/CSS UI: load documents, register onclick actions, data models...
UiSystem& EngineGetUi(EngineApp& app);

// Use a game specific GameSettings subclass. Call before EngineStart.
template<typename T>
void EngineSetGameSettingsClass(EngineApp& app)
{
    static_assert(std::is_base_of_v<GameSettings, T>, "Settings class must derive from GameSettings");
    app.settingsFactory = []() -> std::unique_ptr<GameSettings>
    { return std::make_unique<T>(); };
}

template<typename T>
void EngineRegisterEntityClass(EngineApp& app, const std::string& className)
{
    static_assert(std::is_base_of_v<Entity, T>, "Registered entity class must derive from Entity");
    static_assert(std::is_default_constructible_v<T>, "Registered entity class must be default constructible");

    EngineRegisterEntityClass(
        app,
        className,
        [](EntityManager& manager, GameContext& context) -> Entity*
        {
            (void)context;
            return manager.CreateEntity<T>();
        });
}

// Player classes are constructed from (Camera&, InputState&), (InputState&)
// (like EnginePlayerEntity, to derive from) or nothing, whichever T supports.
template<typename T>
void EngineRegisterPlayerClass(EngineApp& app, const std::string& className)
{
    static_assert(std::is_base_of_v<Entity, T>, "Registered player class must derive from Entity");
    static_assert(std::is_constructible_v<T, Camera&, InputState&> || std::is_constructible_v<T, InputState&> ||
            std::is_default_constructible_v<T>,
        "Registered player class must be constructible from (Camera&, InputState&), (InputState&) or ()");

    EngineRegisterEntityClass(
        app,
        className,
        [](EntityManager& manager, GameContext& context) -> Entity*
        {
            if constexpr (std::is_constructible_v<T, Camera&, InputState&>)
            {
                if (!context.mainCamera || !context.input)
                    return nullptr;
                return manager.CreateEntity<T>(*context.mainCamera, *context.input);
            }
            else if constexpr (std::is_constructible_v<T, InputState&>)
            {
                if (!context.input)
                    return nullptr;
                return manager.CreateEntity<T>(*context.input);
            }
            else
            {
                return manager.CreateEntity<T>();
            }
        });
    EngineSetPlayerClass(app, className);
}
