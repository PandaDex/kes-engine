#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <SDL3/SDL.h>
#include "shared.h"
#include "input.h"

struct Camera;
class Scene;
class AssetSystem;

// Debug/scene toggles shared by every renderer backend.
struct SceneState
{
    // Ambient environment when no sky is active (a uniform environment:
    // diffuse and reflections). With a sky, ambient light comes from the sky.
    float ambient[3] = { 0.25f, 0.25f, 0.25f };
    float exposure = 1.0f; // HDR exposure multiplier before tonemapping (on top of Scene post processing)
    float deltaTime = 0.0f; // seconds since the last frame (eye adaptation)

    bool wireframe = false;
    bool animDebug = false;
    bool occlusionDisabled = false; // F5 (debug builds)
};

enum class ShadowQuality
{
    Off = 0,
    Low = 1, // 2 sun cascades at 1024, 2048 local shadow atlas, tiles up to 512
    Medium = 2, // 3 cascades at 2048, 4096 atlas, tiles up to 512
    High = 3, // 4 cascades at 2048, 4096 atlas, tiles up to 1024
};

// Post-process anti-aliasing on the tonemapped image, independent of MSAA
// (the two can be combined).
enum class PostAntiAliasing
{
    Off = 0,
    FXAA = 1, // FXAA 3.11 quality, single fullscreen pass
    CMAA2 = 2, // Intel CMAA2 (compute), sharper and more conservative than FXAA
    TAA = 3, // temporal, on the HDR scene with a jittered projection (needs the depth prepass)
};

// Player-facing quality options (GameSettings), applied with
// IRenderer::SetGraphicsOptions. Unsupported values are clamped by the backend.
struct GraphicsOptions
{
    int msaaSamples = 4; // 1, 2, 4 or 8
    PostAntiAliasing postAntiAliasing = PostAntiAliasing::Off;
    ShadowQuality shadowQuality = ShadowQuality::High;
    int anisotropy = 8; // 1-16
    float shadowDistance = 60.0f; // meters covered by the sun cascades
    bool bloom = true; // off skips the bloom passes whatever the scene asks for
    bool ambientOcclusion = true; // screen-space AO (depth + normal prepass)
    bool contactShadows = true; // screen-space contact shadows of the sun (same prepass)
    bool screenSpaceReflections = true; // same prepass, plus a copy of the scene color each frame
    bool depthOfField = true; // off skips it whatever the scene asks for
    bool motionBlur = true; // camera motion blur; off skips it whatever the scene asks for
    float lodBias = 1.0f; // scales the screen size models pick their LOD by; above 1 keeps detail further away
    int forcedLod = -1; // >= 0 draws every model at that LOD (clamped to what it has)
    bool occlusionCulling = true;
    // Run the depth prepass every frame even when no screen-space effect needs
    // it, so RenderDebug can hide or fade geometry behind the scene (editors).
    bool depthPrepass = false;
    // The LOD and culling fields only change draw selection, so operator== leaves them out (no target rebuild).

    bool operator==(const GraphicsOptions& other) const
    {
        return msaaSamples == other.msaaSamples && postAntiAliasing == other.postAntiAliasing && bloom == other.bloom &&
            ambientOcclusion == other.ambientOcclusion && contactShadows == other.contactShadows &&
            screenSpaceReflections == other.screenSpaceReflections && depthOfField == other.depthOfField &&
            motionBlur == other.motionBlur && depthPrepass == other.depthPrepass &&
            shadowQuality == other.shadowQuality &&
            anisotropy == other.anisotropy && shadowDistance == other.shadowDistance;
    }
    bool operator!=(const GraphicsOptions& other) const { return !(*this == other); }
};

// 2D UI geometry for one frame, built by the UI system (ui_system.h) and
// drawn by the renderer on top of the backbuffer. Positions are backbuffer
// pixels with the origin top-left; colors and textures use premultiplied alpha.
struct UiVertex
{
    float x = 0.0f;
    float y = 0.0f;
    uint8_t color[4] = { 255, 255, 255, 255 }; // RGBA8, premultiplied
    float u = 0.0f;
    float v = 0.0f;
};
static_assert(sizeof(UiVertex) == 20, "UiVertex must match the ui.slang vertex input");

// 0 = no texture (draws with a white texture)
using UiTextureHandle = uint64_t;

struct UiScissorRect
{
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct UiDrawCommand
{
    UiTextureHandle texture = 0;
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    bool scissorEnabled = false;
    UiScissorRect scissor = {}; // backbuffer pixels, used when scissorEnabled
};

struct UiDrawList
{
    std::vector<UiVertex> vertices;
    std::vector<uint32_t> indices; // absolute indices into vertices
    std::vector<UiDrawCommand> commands;

    void Clear()
    {
        vertices.clear();
        indices.clear();
        commands.clear();
    }
    bool Empty() const { return commands.empty(); }
};

// A window owned by the host application (e.g. an editor viewport widget) that
// a renderer presents into without SDL. The host keeps it alive until Shutdown.
struct NativeRenderSurface
{
    void* window = nullptr; // HWND on Windows, X11 Window (an integer, cast) on Linux
    void* display = nullptr; // X11 Display* on Linux; unused on Windows
};

// World-space debug / editor geometry for IRenderer::RenderDebug. Lines are
// one pixel wide; build thicker ones from triangles.
struct DebugVertex
{
    float x = 0.0f; // meters, world space
    float y = 0.0f;
    float z = 0.0f;
    uint8_t color[4] = { 255, 255, 255, 255 }; // RGBA8, straight alpha, sRGB like the backbuffer
};
static_assert(sizeof(DebugVertex) == 16, "DebugVertex must match the debug_draw.slang vertex input");

enum class DebugTopology : uint8_t
{
    Lines, // vertex pairs
    Triangles, // vertex triples, both sides drawn
};

struct DebugDrawBatch
{
    DebugTopology topology = DebugTopology::Lines;
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
    // Alpha multiplier where the scene is in front: 0 hides those parts, 1
    // draws on top of everything. Needs the depth prepass
    // (GraphicsOptions::depthPrepass); without it everything is drawn on top.
    float occludedAlpha = 0.0f;
};

struct DebugDrawList
{
    std::vector<DebugVertex> vertices;
    std::vector<DebugDrawBatch> batches; // drawn in order

    void Clear()
    {
        vertices.clear();
        batches.clear();
    }
    bool Empty() const { return batches.empty(); }
};

class IRenderer
{
public:
    virtual ~IRenderer() = default;

    virtual RendererBackend GetBackend() const = 0;

    virtual bool Init(SDL_Window* window, const AppConfig& config) = 0;
    // Like Init, for a host-owned native window. config's window size is the
    // window's pixel size; the host calls Resize whenever it changes.
    virtual bool InitEmbedded(const NativeRenderSurface& surface, const AppConfig& config)
    {
        (void)surface;
        (void)config;
        return false;
    }
    virtual void Shutdown() = 0;

    // Backbuffer size in pixels (window drawable size).
    virtual bool Resize(int width, int height) = 0;

    // Internal render resolution (the low-res offscreen target that is scaled
    // up to the window). Recreates the offscreen targets when it changes.
    virtual bool SetRenderResolution(int width, int height) = 0;

    // Vsync on: present waits for vertical blank. Off: present immediately
    // (tearing allowed where the platform supports it).
    virtual void SetVSync(bool enabled) = 0;
    virtual bool IsVSyncEnabled() const = 0;

    // MSAA, post AA, bloom, shadow quality, texture filtering. May recreate render targets.
    virtual void SetGraphicsOptions(const GraphicsOptions& options) = 0;
    virtual GraphicsOptions GetGraphicsOptions() const = 0;

    virtual void RenderScene(const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets) = 0;
    // Uploads every mesh, texture and pipeline the asset system holds, so the
    // first frames of a level don't stall on uploads. After a level change it
    // also frees textures the new assets don't use (the rest are kept). Call
    // between frames, e.g. right after a map load.
    virtual void PreloadAssets(const AssetSystem& assets) { (void)assets; }
    virtual void BeginBackbufferOverlay() = 0;

    // Draws world-space debug geometry over the scene image with the camera of
    // the last RenderScene. Call after BeginBackbufferOverlay, before RenderUi.
    virtual void RenderDebug(const DebugDrawList& drawList) { (void)drawList; }

    // Frame capture (thumbnails, tests): RequestCapture before Present makes
    // that Present copy the finished backbuffer (UI included) to CPU memory;
    // TakeCapture then returns it as tightly packed RGBA8, top row first, at
    // the window's pixel size. False when nothing was captured (no frame
    // presented, or the backend can't read its backbuffer). Stalls the GPU.
    virtual void RequestCapture() {}
    virtual bool TakeCapture(std::vector<uint8_t>& outRgba, int& outWidth, int& outHeight)
    {
        (void)outRgba;
        (void)outWidth;
        (void)outHeight;
        return false;
    }

    // UI textures (fonts, images). Pixels are tightly packed RGBA8 with
    // premultiplied alpha. Safe to call at any time; destruction is deferred
    // until the GPU no longer uses the texture.
    virtual UiTextureHandle CreateUiTexture(int width, int height, const uint8_t* rgbaPixels) = 0;
    virtual void DestroyUiTexture(UiTextureHandle texture) = 0;

    // Draws the UI over the full backbuffer (not the letterboxed scene
    // viewport). Call between BeginBackbufferOverlay and Present.
    virtual void RenderUi(const UiDrawList& drawList) = 0;

    virtual void Present() = 0;

    // Non-empty once the GPU failed for good (device lost, submit failed).
    // Further rendering calls are ignored; the engine reports it and exits.
    virtual const std::string& GetFatalError() const = 0;
};

const char* RendererBackendName(RendererBackend backend);

// Parses "vulkan", "vk", "d3d11", "dx11", "auto"
bool ParseRendererBackend(const char* text, RendererBackend& outBackend);

// Backends compiled into this build for the current platform, in priority order.
const std::vector<RendererBackend>& GetAvailableRendererBackends();
bool IsRendererBackendAvailable(RendererBackend backend);

// False when the platform build forces a single backend (only one compiled in,
// or KES_ALLOW_RENDERER_SELECTION=OFF). Requests are then ignored.
bool IsRendererSelectionAllowed();

// SDL window flags a backend needs on its window (e.g. SDL_WINDOW_VULKAN).
SDL_WindowFlags GetRendererWindowFlags(RendererBackend backend);

std::vector<RendererBackend> BuildRendererCandidateList(RendererBackend configured);

std::unique_ptr<IRenderer> CreateRenderer(RendererBackend backend);
void RendererUpdateScene(SceneState& scene, const InputState& input);
