#include "engine.h"
#include "on_screen_debug.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_timer.h>
#include "build_info.h"
#include "console.h"
#include "command_line.h"
#include "crash_reporter.h"
#include "engine_configuration.h"
#include "file_paths.h"
#include "logger.h"
#include "pak_file_system.h"
#include "profiler.h"

#if PLATFORM_GDK
#include "platform/platform_gdk.h"
#elif PLATFORM_WINDOWS
#include "platform/platform_win.h"
#endif

#if PLATFORM_LINUX
#include "platform/platform_linux.h"
#endif

namespace
{
    // Tries each candidate backend in order (requested one first, then the
    // platform priority list). The window is recreated per attempt because
    // backends need different window flags (e.g. SDL_WINDOW_VULKAN).
    bool CreateWindowAndRenderer(EngineApp& app)
    {
        KES_ZONE_FN(CORE);
        GameSettings& settings = *app.settings;

        // AppConfig::renderer wins over the player's saved preference.
        const RendererBackend preferred = app.config.renderer != RendererBackend::Auto
            ? app.config.renderer
            : settings.GetPreferredRenderer();

        const std::vector<RendererBackend> candidates = BuildRendererCandidateList(preferred);
        for (RendererBackend backend : candidates)
        {
            const char* backendName = RendererBackendName(backend);

            // Created windowed and hidden; ApplySettings switches to the saved
            // window mode before the window is shown.
            WindowDesc desc = {};
            desc.title = BuildInfoName();
            desc.width = settings.GetScreenResolution().x;
            desc.height = settings.GetScreenResolution().y;
            desc.mode = WindowMode::Windowed;
            desc.displayIndex = settings.GetDisplayIndex();
            desc.extraFlags = GetRendererWindowFlags(backend);
            if (!CreateAppWindow(app.window, desc))
                return false;
            EngineLogf("Application window created: \"%s\" (%dx%d, pixels %dx%d).", BuildInfoName(),
                app.window.width, app.window.height, app.window.pixelWidth, app.window.pixelHeight);

            AppConfig rendererConfig = app.config;
            rendererConfig.windowWidth = app.window.pixelWidth;
            rendererConfig.windowHeight = app.window.pixelHeight;
            rendererConfig.vsync = settings.IsVSyncEnabled();
            const IntPoint renderResolution = settings.GetRenderResolution();
            rendererConfig.renderWidth = renderResolution.x;
            rendererConfig.renderHeight = renderResolution.y;

            std::unique_ptr<IRenderer> renderer = CreateRenderer(backend);
            bool rendererReady = false;
            {
                KES_ZONE(RENDER, "Renderer init");
                KES_ZONE_TEXT(RENDER, backendName, std::strlen(backendName));
                rendererReady = renderer && renderer->Init(app.window.handle, rendererConfig);
            }
            if (rendererReady)
            {
                app.renderer = std::move(renderer);
                app.rendererSize = { app.window.pixelWidth, app.window.pixelHeight };
                EngineLogf("Renderer initialized: %s.", backendName);
                return true;
            }

            EngineLogf("Renderer \"%s\" failed to initialize.", backendName);
            renderer.reset();
            DestroyAppWindow(app.window);
        }

        EngineLog("No renderer backend could be initialized.");
        return false;
    }

    void ResizeRendererToWindow(EngineApp& app)
    {
        KES_ZONE_FN(RENDER);
        if (!app.renderer || !IsAppWindowRenderable(app.window))
            return;
        const IntPoint size = { app.window.pixelWidth, app.window.pixelHeight };
        if (size == app.rendererSize)
            return;
        if (app.renderer->Resize(size.x, size.y))
            app.rendererSize = size;
        // The internal resolution follows the window (times the resolution scale).
        if (app.settings)
        {
            const IntPoint renderResolution = app.settings->GetRenderResolution();
            app.renderer->SetRenderResolution(renderResolution.x, renderResolution.y);
        }
        app.ui.SetViewportSize(size.x, size.y);
    }

    // Locked for mouse look in GameOnly. Otherwise shown (EngineSetShowMouseCursor),
    // except while the gamepad navigates the UI (DefaultUi.ini HideCursorWithGamepad).
    void ApplyCursor(EngineApp& app)
    {
        bool visible = false;
        bool locked = true;
        if (app.inputMode != InputMode::GameOnly)
        {
            const bool gamepadNavigating = app.ui.IsNavigationEnabled() &&
                app.ui.GetActiveInputDevice() == UiInputDevice::Gamepad;
            visible = app.showMouseCursor && !(gamepadNavigating && app.ui.GetConfig().hideCursorWithGamepad);
            locked = false;
        }
        if (app.window.cursorVisible != visible || app.window.mouseLocked != locked)
            SetAppWindowCursor(app.window, visible, locked);
    }

    // Uploads a newly loaded level's assets before its first frame.
    void PreloadLevel(EngineApp& app)
    {
        if (!app.renderer || !app.worldInitialized || app.preloadedLevel == app.world.GetLevelGeneration())
            return;
        KES_ZONE(RENDER, "Preload level");
        app.renderer->PreloadAssets(app.world.GetAssets());
        app.preloadedLevel = app.world.GetLevelGeneration();
    }

    // RmlUi translates text only while parsing, so documents have to be reloaded.
    void ApplyLanguageChange(EngineApp& app)
    {
        const uint64_t generation = LocalizationGetGeneration();
        if (generation == app.localizationGeneration)
            return;
        app.localizationGeneration = generation;
        app.ui.ReloadDocuments();
        if (app.onLanguageChanged)
            app.onLanguageChanged(app);
    }

    // Runs a load announced last frame, once that frame (the loading screen) was drawn.
    void RunQueuedMapLoad(EngineApp& app)
    {
        if (app.loadingMap.empty() || !app.loadingFrameDrawn)
            return;
        const std::string mapName = std::move(app.loadingMap);
        app.loadingMap.clear();
        app.loadingFrameDrawn = false;
        const bool loaded = app.world.LoadMap(mapName.c_str());
        PreloadLevel(app);
        if (app.onMapLoaded)
            app.onMapLoaded(app, mapName, loaded);
        // The load's duration isn't game time: no catch-up steps after it.
        app.prevCounter = SDL_GetPerformanceCounter();
        app.fixedAccumulator = 0.0f;
    }

    bool IsUiNavigationMode(const EngineApp& app)
    {
        switch (app.ui.GetConfig().navigation)
        {
        case UiNavigationMode::UIOnly:
            return app.inputMode == InputMode::UIOnly;
        case UiNavigationMode::GameAndUI:
            return app.inputMode != InputMode::GameOnly;
        default:
            return false;
        }
    }

    void ApplyInputMode(EngineApp& app)
    {
        app.ui.SetInputEnabled(app.inputMode != InputMode::GameOnly);
        // UI_* actions drive the UI (DefaultUi.ini GamepadNavigation).
        const bool navigation = IsUiNavigationMode(app);
        app.ui.SetNavigationEnabled(navigation);
        app.input.uiActionsEnabled = navigation;
        app.input.gameInputEnabled = app.inputMode != InputMode::UIOnly;
        app.input.mouseLookEnabled = app.inputMode == InputMode::GameOnly;
        ApplyCursor(app);
    }

    void RegisterEngineConsoleCommands(EngineApp& app)
    {
        ConsoleRegisterCommand("quit", "Close the game", [&app](const ConsoleArgs&) { app.running = false; });
        ConsoleRegisterCommand("map", "Load a map (maps/<name>.mapc), or print the current one", [&app](const ConsoleArgs& args)
        {
            if (args.empty())
                return ConsolePrint(app.world.GetCurrentMapName());
            EngineLoadMap(app, args[0]);
        });
        ConsoleRegisterCommand("pause", "Pause or resume the world", [&app](const ConsoleArgs&)
            { EngineSetPaused(app, !EngineIsPaused(app)); });
        ConsoleRegisterCommand("ui_debugger", "Show or hide the RmlUi debugger", [&app](const ConsoleArgs&)
            { app.ui.SetDebuggerVisible(!app.ui.IsDebuggerVisible()); });
        ConsoleRegisterVariable("r_wireframe", "Draw the scene as wireframe", &app.sceneState.wireframe);
        ConsoleRegisterVariable("r_disableocclusion", "Turn occlusion culling off", &app.sceneState.occlusionDisabled);
    }

    void SyncConsole(EngineApp& app)
    {
        if (ConsoleIsOpen() == app.consoleOpen)
            return;
        app.consoleOpen = ConsoleIsOpen();
        if (app.consoleOpen)
        {
            app.inputModeBeforeConsole = app.inputMode;
            EngineSetInputMode(app, InputMode::UIOnly);
        }
        else
            EngineSetInputMode(app, app.inputModeBeforeConsole);
    }

    // Function-local so the generated project file can set it during static init.
    std::string& ProjectStartupMap()
    {
        static std::string map;
        return map;
    }

    UiConfig LoadProjectUiConfig()
    {
        bool found = false;
        const std::string path = GetDefaultUiConfigPath();
        UiConfig config = LoadUiConfig(path, &found);
        if (!found)
            EngineLogf("UI config not found (%s); using engine defaults.", path.c_str());
        return config;
    }

    // Sleeps until the next frame slot when a frame rate limit is set.
    void LimitFrameRate(EngineApp& app)
    {
        KES_ZONE(CORE, "Frame rate limit");
        const float limit = app.settings ? app.settings->GetFrameRateLimit() : 0.0f;
        const unsigned long long now = SDL_GetPerformanceCounter();
        if (limit <= 0.0f)
        {
            app.frameDeadline = now;
            return;
        }

        const unsigned long long period = static_cast<unsigned long long>(app.performanceFrequency / limit);
        unsigned long long target = app.frameDeadline + period;
        // Fell more than a frame behind (hitch, breakpoint): don't try to catch up.
        if (now > target + period)
            target = now;

        if (now < target)
        {
            const double remainingSeconds = static_cast<double>(target - now) / app.performanceFrequency;
            SDL_DelayPrecise(static_cast<Uint64>(remainingSeconds * 1e9));
        }
        app.frameDeadline = target;
    }

    bool IsAltEnter(const SDL_Event& event)
    {
        return event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
            (event.key.scancode == SDL_SCANCODE_RETURN || event.key.scancode == SDL_SCANCODE_KP_ENTER) &&
            (event.key.mod & SDL_KMOD_ALT) != 0;
    }

    // The device can't be recovered without reloading every GPU resource, so
    // tell the player what happened and leave instead of showing a dead window.
    void ExitOnGpuFailure(EngineApp& app)
    {
        std::string error = app.renderer->GetFatalError();
#if ENGINE_ALLOW_DEBUG_MODE
        int faultFrame = 0;
        if (error.empty() && CommandLineGetInt("debug-gpu-fault", faultFrame) && ++app.debugFrameCount == faultFrame)
            error = "simulated with -debug-gpu-fault";
#endif
        if (error.empty())
            return;

        EngineLogf("Fatal GPU error: %s", error.c_str());
        CrashReporterReportFatal("Fatal GPU error: " + error);
        app.running = false;
        app.exitCode = 1;

        SetAppWindowCursor(app.window, true, false);
        SDL_HideWindow(app.window.handle);
        const std::string message = "The graphics device stopped responding, so the game has to close.\n\n"
                                    "Updating your graphics driver may help.\n\n" +
            error;
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, BuildInfoName(), message.c_str(), nullptr);
    }

    bool IsKeyPress(const SDL_Event& event, SDL_Scancode scancode)
    {
        return event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode == scancode;
    }
}

void EngineSetProjectStartupMap(const char* mapName)
{
    ProjectStartupMap() = mapName ? mapName : "";
}

void EngineSetProjectInfo(const char* name, const char* company, const char* version)
{
    BuildInfoSetProject(name, company, version);
}

void EngineSetCommandLine(int argc, const char* const* argv)
{
    CommandLineInit(argc, argv);
}

bool EngineStart(EngineApp& app)
{
    KES_PROFILE_THREAD_NAME("Main");
    KES_ZONE(CORE, "Engine startup");
    KES_PROFILE_APP_INFO(BuildInfoName(), std::strlen(BuildInfoName()));
    // `reason` is shown to the player; null when the failing code already did.
    const auto failStartup = [&app](const char* reason) -> bool
    {
        EngineLog("Startup failed. Beginning shutdown cleanup.");
        if (reason)
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, BuildInfoName(), reason, nullptr);
        EngineShutdown(app);
        return false;
    };

#if PLATFORM_GDK
    app.platform = new platform_gdk();
#elif PLATFORM_WINDOWS
    app.platform = new platform_win();
#elif PLATFORM_LINUX
    app.platform = new platform_linux();
#endif

    // An installed GDK package is read-only.
#if PLATFORM_GDK
    const String logRoot = GetUserDataDirectory().string();
#else
    const String logRoot = app.platform->get_executable_path();
#endif
    // The executable's folder may not be writable (Program Files).
    if (!LoggerInitialize(logRoot) && !LoggerInitialize(GetUserDataDirectory().string()))
        std::printf("[Engine] Logger initialization failed. Continuing with console-only logging.\n");
    RegisterEngineConsoleCommands(app);

    EngineLogf("Engine startup begin (platform: %s).", app.platform->get_name());
    EngineLogf("Build: %s.", BuildInfoDescription().c_str());

    {
        const std::u8string crashDirectory = (GetUserDataDirectory() / "crashes").u8string();
        CrashReporterConfig crashConfig;
        crashConfig.databaseDirectory.assign(crashDirectory.begin(), crashDirectory.end());
        crashConfig.logFilePath = GetCurrentLogFilePath();
        if (CrashReporterInitialize(crashConfig) && CrashReporterCrashedLastRun())
            EngineLog("The previous run crashed.");
    }

    if (!app.platform->initialize())
        return failStartup(nullptr);
    app.platformInitialized = true;

    std::string pakError;
    bool paksMounted = false;
    {
        KES_ZONE(IO, "Mount content paks");
        paksMounted = MountContentPakFiles(&pakError, app.platform->get_executable_path());
    }
    if (!paksMounted)
    {
        EngineLogf("Pak mount failed: %s", pakError.c_str());
        return failStartup("The game data could not be read. Reinstalling or verifying the game files may help.");
    }

    EngineLogf("Mounted %zu pak(s) from %s.", GetMountedPakFileCount(), ENGINE_CONTENT_DIRECTORY);
    for (const std::string& path : GetMountedPakFilePaths())
        EngineLogf("  %s", path.c_str());
    for (const std::string& message : GetPakMountMessages())
        EngineLogf("Pak: %s", message.c_str());

    bool sdlInitOk = false;
    {
        KES_ZONE(CORE, "SDL_Init");
        sdlInitOk = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD);
    }
    if (!sdlInitOk)
    {
        EngineLogf("SDL_Init failed: %s", SDL_GetError());
        return failStartup("The game could not start its video or audio systems.");
    }
    app.sdlInitialized = true;
    EngineLog("SDL subsystems initialized.");

    InputInit(app.input);
    {
        // UI_* navigation actions the project's input map doesn't define.
        std::string error;
        if (!InputAddDefaultActions(app.input, kUiDefaultActionMap, &error))
            EngineLogf("Default UI input actions not added: %s", error.c_str());
        if (!InputLoadBindingOverrides(app.input, nullptr, &error))
            EngineLogf("Player input bindings not loaded: %s", error.c_str());
    }
    EngineLog("Input initialized.");

    // Settings need SDL video (display queries) and come before the window.
    app.settings = app.settingsFactory ? app.settingsFactory() : std::make_unique<GameSettings>();
    app.settings->AttachEngine(nullptr, nullptr, &app.config);
    app.settings->SetActiveInstance(true);
    {
        KES_ZONE(CORE, "Load settings");
        app.settings->LoadSettings();
    }
    CrashReporterSetUploadConsent(app.settings->IsCrashReportUploadEnabled());

#if ENGINE_ALLOW_DEBUG_MODE
    // Before the window, so the crash path can be tested without a GPU.
    if (CommandLineHasFlag("debug-crash-upload"))
        CrashReporterSetUploadConsent(true);
    if (CommandLineHasFlag("debug-crash"))
    {
        EngineLog("Crashing on purpose (-debug-crash).");
        volatile int* volatile target = nullptr;
        *target = 1;
    }
#endif

    if (!CreateWindowAndRenderer(app))
        return failStartup("No supported graphics device was found.\n\nThe game needs Vulkan 1.1 or Direct3D 11. Updating your graphics driver may help.");
    CrashReporterSetTag("renderer", RendererBackendName(app.renderer->GetBackend()));

    // Window mode, resolution, vsync and render resolution from the settings
    app.settings->AttachEngine(&app.window, app.renderer.get(), &app.config);
    {
        KES_ZONE(WINDOW, "Apply video settings");
        app.settings->ApplySettings(true);
    }
    ResizeRendererToWindow(app);

    // Non-fatal: the game still runs without UI (e.g. missing fonts are only
    // a warning, a failed RmlUi init just logs).
    if (!app.ui.Init(app.window.handle, app.renderer.get(), app.window.pixelWidth, app.window.pixelHeight,
            &app.input, LoadProjectUiConfig()))
        EngineLog("UI system failed to initialize; continuing without UI.");
    app.localizationGeneration = LocalizationGetGeneration();
    app.ui.SetSoundCallback([&app](const std::string& path)
        {
        if (app.worldInitialized)
            app.world.GetAudio().PlayUi(path.c_str()); });

    EngineLogf("Main camera initialized at position (%.2f, %.2f, %.2f).", app.camera.x, app.camera.y, app.camera.z);

    bool worldInitOk = false;
    {
        KES_ZONE(WORLD, "World init");
        worldInitOk = app.world.Init(&app.camera, &app.input);
    }
    if (!worldInitOk)
        return failStartup("The game world could not be initialized.");
    app.worldInitialized = true;
    app.settings->AttachAudio(&app.world.GetAudio());
    app.world.SetDeferMapLoads(true);
    EngineLog("World initialized.");
    if (app.startupMap.empty())
        app.startupMap = ProjectStartupMap().empty() ? ENGINE_STARTUP_MAP : ProjectStartupMap();
    EngineLogf("Startup map: %s", app.startupMap.c_str());
    if (app.onMapLoadBegin)
        app.onMapLoadBegin(app, app.startupMap);
    const bool startupLoaded = app.world.LoadMap(app.startupMap.c_str());
    if (!startupLoaded)
    {
        EngineLogf("Startup map %s could not be loaded; starting with an empty level.", app.startupMap.c_str());
        const std::string message = "The startup map \"" + app.startupMap + "\" could not be loaded:\n" +
            app.world.GetLastMapLoadError() + "\n\nStarting with an empty level.\nLog: " + GetCurrentLogFilePath();
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, BuildInfoName(), message.c_str(), nullptr);
    }
    PreloadLevel(app);
    if (app.onMapLoaded)
        app.onMapLoaded(app, app.startupMap, startupLoaded);
    app.performanceFrequency = static_cast<double>(SDL_GetPerformanceFrequency());
    app.prevCounter = SDL_GetPerformanceCounter();
    app.frameDeadline = app.prevCounter;
    app.running = true;
    ShowAppWindow(app.window);
    ApplyInputMode(app);
    EngineLog("Engine startup complete.");
    return true;
}

bool EngineTick(EngineApp& app)
{
    if (!app.running)
        return false;

    KES_ZONE(CORE, "EngineTick");

    // Nothing to draw while minimized: block until an event arrives instead of
    // spinning the CPU (and the GPU on some drivers) at full speed.
    if (!IsAppWindowRenderable(app.window))
    {
        KES_ZONE(WINDOW, "Minimized wait");
        SDL_WaitEventTimeout(nullptr, 100);
    }

    {
        KES_ZONE(INPUT, "Event pump");
        InputBeginFrame(app.input);
        app.ui.BeginFrame();

        SDL_Event event = {};
        int eventCount = 0;
        for (;;)
        {
            bool gotEvent = false;
            {
                KES_ZONE(INPUT, "SDL_PollEvent");
                gotEvent = SDL_PollEvent(&event);
            }
            if (!gotEvent)
                break;
            ++eventCount;

            // A rebinding prompt's key capture first, then UI: a click on a
            // button or typing into a text field doesn't also reach game input.
            if (ConsoleProcessEvent(event))
                continue;
            const bool uiConsumed = InputCaptureEvent(app.input, event) || app.ui.ProcessEvent(event);
            if (!uiConsumed)
                InputProcessEvent(app.input, event);

            const uint32_t windowEvents = AppWindowHandleEvent(app.window, event);
            if (windowEvents & AppWindowEvent_PixelSizeChanged)
                ResizeRendererToWindow(app);
            if ((windowEvents & AppWindowEvent_FocusChanged) && !app.window.focused)
                InputResetState(app.input); // key-up events won't arrive while unfocused
            if ((windowEvents & AppWindowEvent_CloseRequested) || event.type == SDL_EVENT_QUIT)
                app.running = false;

            if (IsAltEnter(event))
                EngineToggleFullscreen(app);

#if ENGINE_ALLOW_DEBUG_MODE
            if (!uiConsumed && IsKeyPress(event, SDL_SCANCODE_F4))
                EngineSetInputMode(app, app.inputMode == InputMode::GameOnly ? InputMode::GameAndUI : InputMode::GameOnly);
            // F7: reload UI documents, style sheets, DefaultUi.ini and .po files, F8: RmlUi debugger
            if (!uiConsumed && IsKeyPress(event, SDL_SCANCODE_F7))
            {
                app.ui.SetConfig(LoadProjectUiConfig());
                ApplyInputMode(app);
                LocalizationReload();
                if (app.localizationGeneration == LocalizationGetGeneration())
                    app.ui.ReloadDocuments(); // otherwise ApplyLanguageChange does it
            }
            if (!uiConsumed && IsKeyPress(event, SDL_SCANCODE_F8))
            {
                const bool show = !app.ui.IsDebuggerVisible();
                app.ui.SetDebuggerVisible(show);
                if (show && app.inputMode == InputMode::GameOnly)
                    EngineSetInputMode(app, InputMode::GameAndUI); // the debugger needs the cursor
            }
#endif
        }
        InputEndFrame(app.input);
        KES_ZONE_VALUE(INPUT, eventCount);
        KES_PROFILE_PLOT("SDL events / frame", static_cast<int64_t>(eventCount));
    }

    RunQueuedMapLoad(app);
    ApplyLanguageChange(app);

    const Uint64 now = SDL_GetPerformanceCounter();
    float dt = static_cast<float>((now - app.prevCounter) / app.performanceFrequency);
    app.prevCounter = now;
    if (dt > 0.25f)
        dt = 0.25f;

    KES_PROFILE_PLOT("Frame time (ms)", static_cast<double>(dt) * 1000.0);

    RendererUpdateScene(app.sceneState, app.input);
    app.sceneState.deltaTime = dt;

    {
        KES_ZONE(WORLD, "Fixed update loop");
        int fixedSteps = 0;
        app.fixedAccumulator += dt;
        while (app.fixedAccumulator >= app.fixedDt)
        {
            app.world.FixedUpdate(app.fixedDt);
            app.fixedAccumulator -= app.fixedDt;
            ++fixedSteps;
        }
        app.world.GetGameContext().fixedStepAlpha = app.fixedAccumulator / app.fixedDt;
        KES_ZONE_VALUE(WORLD, fixedSteps);
        KES_PROFILE_PLOT("Fixed steps / frame", static_cast<int64_t>(fixedSteps));
    }

    app.world.Update(dt);
    OnScreenDebugUpdate(app.ui, dt);
    SyncConsole(app);
    ConsoleUpdate(app.ui);
    SyncConsole(app);
    app.ui.Update();
    ApplyCursor(app); // follows the active input device

    // A load queued this frame: announce it, then draw this frame (the
    // loading screen) before the load blocks.
    if (app.loadingMap.empty() && app.world.HasPendingMapLoad())
    {
        app.loadingMap = app.world.TakePendingMapLoad();
        app.loadingFrameDrawn = false;
        if (app.onMapLoadBegin)
            app.onMapLoadBegin(app, app.loadingMap);
        app.ui.Update();
    }
    PreloadLevel(app); // also covers World::LoadMap called directly by game code

    if (IsAppWindowRenderable(app.window))
    {
        KES_ZONE(RENDER, "Render frame");
        {
            KES_ZONE(RENDER, "RenderScene");
            app.renderer->RenderScene(app.sceneState, app.camera, app.world.GetScene(), app.world.GetAssets());
        }
        {
            KES_ZONE(RENDER, "BeginBackbufferOverlay");
            app.renderer->BeginBackbufferOverlay();
        }
        {
            KES_ZONE(UI, "Render UI");
            app.ui.Render();
        }
        {
            KES_ZONE(RENDER, "Present");
            app.renderer->Present();
        }
    }
    ExitOnGpuFailure(app);
    if (!app.loadingMap.empty())
        app.loadingFrameDrawn = true;

    LimitFrameRate(app);
    KES_PROFILE_FRAME();
    return app.running;
}

void EngineLoadMap(EngineApp& app, const std::string& mapName)
{
    if (app.worldInitialized && !mapName.empty())
        app.world.QueueMapLoad(mapName);
}

void EngineRegisterEntityClass(EngineApp& app, const std::string& className, EntityFactoryFunction factory)
{
    app.world.RegisterEntityClass(className, std::move(factory));
}

void EngineSetPlayerClass(EngineApp& app, const std::string& className)
{
    app.world.SetPlayerClassName(className);
}

void EngineSetInputMode(EngineApp& app, InputMode mode)
{
    app.inputMode = mode;
    ApplyInputMode(app);
}

InputMode EngineGetInputMode(const EngineApp& app)
{
    return app.inputMode;
}

void EngineSetShowMouseCursor(EngineApp& app, bool show)
{
    app.showMouseCursor = show;
    ApplyInputMode(app);
}

void EngineSetPaused(EngineApp& app, bool paused)
{
    if (app.worldInitialized)
        app.world.SetPaused(paused);
}

bool EngineIsPaused(const EngineApp& app)
{
    return app.worldInitialized && app.world.IsPaused();
}

void EngineSetWindowTitle(EngineApp& app, const char* title)
{
    SetWindowTitle(app.window, title);
}

void EngineToggleFullscreen(EngineApp& app)
{
    if (!app.settings)
        return;

    GameSettings& settings = *app.settings;
    const bool toFullscreen = settings.GetFullscreenMode() == WindowMode::Windowed;
    if (!toFullscreen && app.window.mode == WindowMode::Windowed)
        settings.SetScreenResolution(app.window.windowedSize); // keep the size the player dragged to

    settings.SetFullscreenMode(toFullscreen ? settings.GetPreferredFullscreenMode() : WindowMode::Windowed);
    settings.ApplyResolutionSettings(false);
    settings.ConfirmVideoMode();
    settings.SaveSettings();
    ResizeRendererToWindow(app);
}

GameSettings& EngineGetGameSettings(EngineApp& app)
{
    return *app.settings;
}

UiSystem& EngineGetUi(EngineApp& app)
{
    return app.ui;
}

void EngineShutdown(EngineApp& app)
{
    KES_ZONE(CORE, "Engine shutdown");
    EngineLog("Engine shutdown begin.");
    app.running = false;
    InputStopRumble(app.input);
    InputShutdown(app.input);

    // Before the world (documents may call into game code) and before the
    // renderer (RmlUi releases its textures through it).
    OnScreenDebugShutdown(app.ui);
    ConsoleShutdown(app.ui);
    ConsoleUnregisterAll();
    app.ui.Shutdown();
    LocalizationShutdown();

    if (app.settings)
    {
        // Remember a window the player resized by dragging its border, but not
        // a size that came from the command line.
        int overrideSize = 0;
        const bool sizeOverridden = CommandLineGetInt("ResX", overrideSize) || CommandLineGetInt("ResY", overrideSize);
        if (app.renderer && app.window.handle && !sizeOverridden &&
            app.settings->GetFullscreenMode() == WindowMode::Windowed && app.window.mode == WindowMode::Windowed)
        {
            app.settings->SetScreenResolution(app.window.windowedSize);
            app.settings->ConfirmVideoMode();
            app.settings->SaveSettings();
        }
        app.settings->AttachEngine(nullptr, nullptr, nullptr);
        app.settings->AttachAudio(nullptr);
        app.settings->SetActiveInstance(false);
        app.settings.reset();
    }

    if (app.worldInitialized)
    {
        EngineLog("Shutting down world.");
        app.world.Shutdown();
        app.worldInitialized = false;
    }
    ClearMountedPakFiles();
    if (app.renderer)
    {
        app.renderer->Shutdown();
        app.renderer.reset();
        EngineLog("Renderer shut down.");
    }
    DestroyAppWindow(app.window);
    EngineLog("Window destroyed.");
    if (app.sdlInitialized)
    {
        SDL_Quit();
        app.sdlInitialized = false;
        EngineLog("SDL shut down.");
    }
    if (app.platform)
    {
        if (app.platformInitialized)
        {
            app.platform->shutdown();
            app.platformInitialized = false;
        }
        delete app.platform;
        app.platform = nullptr;
    }
    EngineLog("Engine shutdown complete.");
    CrashReporterShutdown();
    LoggerShutdown();
}
