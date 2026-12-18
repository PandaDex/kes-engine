#include <utility>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_timer.h>
#include <RmlUi/Core.h>
#include <string>
#include "command_line.h"
#include "engine.h"
#include "engine_configuration.h"
#include "file_paths.h"
#include "on_screen_debug.h"

// Game entry point. Hook up things like the Steam API or Discord RPC here, not in the engine.
int main(int argc, char* argv[])
{
    CollectPositionalCommandLineArguments(argc, argv);
    EngineSetCommandLine(argc, argv);

    EngineApp app = {};

    if (std::string map; CommandLineGetValue("map", map) && !map.empty())
        app.startupMap = map;

    // Preferred renderer for this game (Auto = platform default)
    // app.config.renderer = RendererBackend::D3D11;

    // Override the default player class:
    // EngineSetPlayerClass(app, "CLASS_NAME");
    if (!EngineStart(app))
        return 1;

    while (EngineTick(app))
    {
    }

    EngineShutdown(app);
    return app.exitCode;
}
