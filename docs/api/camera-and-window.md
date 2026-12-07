---
title: Camera and window
description: The Camera struct, view math, screen rays and display queries.
sidebar:
  order: 16
---

## Camera

```cpp
#include "camera.h"
```

```cpp
struct Camera
{
    float x, y, z;          // position
    float pitch, yaw;       // radians
    float fovY;             // radians, default 70°
    float nearPlane;        // 0.1
    float farPlane;         // 500
};
```

The engine's camera is `app.camera`, or `*game->mainCamera` in an entity. The player and `CameraEntity` write to it every frame; to control it yourself, use a `CameraEntity` with `PlayerControlled` off, or a custom player class.

| Function | |
| --- | --- |
| `Vector3 CameraGetPosition(const Camera&)` | |
| `Vector3 CameraGetForward(const Camera&)`, `CameraGetRight`, `CameraGetUp` | |
| `Ray CameraBuildRay(const Camera&)` | from the camera through the screen center |
| `Ray CameraBuildViewportRay(const Camera&, float aspect, const Vector2& uv)` | through a screen point, uv 0-1 |
| `bool CameraRaycast(const Camera&, const CollisionWorld&, RaycastHit& out, const RaycastQuery& query = {})` | |
| `bool CameraRaycastViewport(const Camera&, float aspect, const Vector2& uv, const CollisionWorld&, RaycastHit& out, const RaycastQuery& query = {})` | |
| `void CameraBuildMatrices(const Camera&, float aspect, CameraViewData& out)` | view, projection and view-projection, row-major |

## Window

```cpp
#include "window.h"
```

`app.window` is an `AppWindow`:

| Field | |
| --- | --- |
| `SDL_Window* handle` | |
| `width`, `height` | logical size |
| `pixelWidth`, `pixelHeight` | drawable size in pixels |
| `mode` | `WindowMode` |
| `displayIndex` | |
| `minimized`, `focused` | |

Change the window through [GameSettings](game-settings.md) so the choice is saved, or with `EngineToggleFullscreen` and `EngineSetWindowTitle`.

Display queries:

| Function | |
| --- | --- |
| `int GetDisplayCount()` | |
| `IntPoint GetDesktopResolution(int display)` | |
| `std::vector<IntPoint> GetSupportedFullscreenResolutions(int display)` | |

### Enums

```cpp
enum class WindowMode { Fullscreen = 0, WindowedFullscreen = 1, Windowed = 2 };
enum class RendererBackend { Auto, Vulkan, D3D11 };
struct IntPoint { int x, y; };
```
