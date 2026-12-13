#pragma once

enum class RendererBackend
{
    Auto = 0, // platform's preferred backend, falling back in priority order
    Vulkan,
    D3D11,
};

// Window modes, same meaning and values as Unreal's EWindowMode.
enum class WindowMode
{
    Fullscreen = 0, // exclusive fullscreen, changes the display mode
    WindowedFullscreen = 1, // borderless window covering the display at desktop resolution
    Windowed = 2,
};

struct IntPoint
{
    int x = 0;
    int y = 0;

    bool operator==(const IntPoint& other) const { return x == other.x && y == other.y; }
    bool operator!=(const IntPoint& other) const { return !(*this == other); }
};

// Player-facing values live in GameSettings and only fall back to these without a settings file.
struct AppConfig
{
    int windowWidth = 1280;
    int windowHeight = 720;
    WindowMode windowMode = WindowMode::Windowed;

    int renderWidth = 1920;
    int renderHeight = 1080;

    bool preservePresentationAspect = false;
    bool preferIntegerPresentationScale = true;

    bool vsync = true;
    float frameRateLimit = 0.0f;

    // Overridden by -renderer=<name> or KES_RENDERER; ignored when the platform forces a backend.
    RendererBackend renderer = RendererBackend::Auto;
};
