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

struct SceneState
{
    // Without a sky: a uniform environment for diffuse and reflections.
    float ambient[3] = { 0.25f, 0.25f, 0.25f };
    float exposure = 1.0f;
    float deltaTime = 0.0f;

    bool wireframe = false;
    bool occlusionDisabled = false;
};

enum class ShadowQuality
{
    Off = 0,
    Low = 1, // 2 sun cascades at 1024, 2048 local shadow atlas, tiles up to 512
    Medium = 2, // 3 cascades at 2048, 4096 atlas, tiles up to 512
    High = 3, // 4 cascades at 2048, 4096 atlas, tiles up to 1024
};

enum class PostAntiAliasing
{
    Off = 0,
    FXAA = 1, // FXAA 3.11 quality, single fullscreen pass
    CMAA2 = 2, // Intel CMAA2 (compute), sharper and more conservative than FXAA
    TAA = 3, // temporal, on the HDR scene with a jittered projection (needs the depth prepass)
};

struct GraphicsOptions
{
    int msaaSamples = 4; // 1, 2, 4 or 8
    PostAntiAliasing postAntiAliasing = PostAntiAliasing::Off;
    ShadowQuality shadowQuality = ShadowQuality::High;
    int anisotropy = 8; // 1-16
    float shadowDistance = 60.0f;
    bool bloom = true;
    bool ambientOcclusion = true;
    bool contactShadows = true;
    bool screenSpaceReflections = true;
    bool depthOfField = true;
    bool motionBlur = true;
    float lodBias = 1.0f;
    int forcedLod = -1;
    bool occlusionCulling = true;
    // Also when no effect needs it, so RenderDebug can hide geometry behind the scene (editors).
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

// Backbuffer pixels, origin top-left, premultiplied alpha.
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
    UiScissorRect scissor = {};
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

// Host-owned window (editor viewport); the host keeps it alive until Shutdown.
struct NativeRenderSurface
{
    void* window = nullptr; // HWND on Windows, X11 Window (an integer, cast) on Linux
    void* display = nullptr; // X11 Display* on Linux; unused on Windows
};

// Lines are one pixel wide; build thicker ones from triangles.
struct DebugVertex
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint8_t color[4] = { 255, 255, 255, 255 }; // RGBA8, straight alpha, sRGB like the backbuffer
};
static_assert(sizeof(DebugVertex) == 16, "DebugVertex must match the debug_draw.slang vertex input");

enum class DebugTopology : uint8_t
{
    Lines,
    Triangles, // vertex triples, both sides drawn
};

struct DebugDrawBatch
{
    DebugTopology topology = DebugTopology::Lines;
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
    // 0 hides parts behind the scene, 1 draws on top. Needs GraphicsOptions::depthPrepass.
    float occludedAlpha = 0.0f;
};

struct DebugDrawList
{
    std::vector<DebugVertex> vertices;
    std::vector<DebugDrawBatch> batches;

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
    // config's window size is the window's pixel size; the host calls Resize when it changes.
    virtual bool InitEmbedded(const NativeRenderSurface& surface, const AppConfig& config)
    {
        (void)surface;
        (void)config;
        return false;
    }
    virtual void Shutdown() = 0;

    virtual bool Resize(int width, int height) = 0;

    virtual bool SetRenderResolution(int width, int height) = 0;

    virtual void SetVSync(bool enabled) = 0;
    virtual bool IsVSyncEnabled() const = 0;

    virtual void SetGraphicsOptions(const GraphicsOptions& options) = 0;
    virtual GraphicsOptions GetGraphicsOptions() const = 0;

    virtual void RenderScene(const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets) = 0;
    // Call between frames: avoids upload stalls in a level's first frames and frees textures the new assets don't use.
    virtual void PreloadAssets(const AssetSystem& assets) { (void)assets; }
    virtual void BeginBackbufferOverlay() = 0;

    virtual void RenderDebug(const DebugDrawList& drawList) { (void)drawList; }

    // RequestCapture before Present; TakeCapture returns RGBA8, top row first, UI included.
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

    virtual void RenderUi(const UiDrawList& drawList) = 0;

    virtual void Present() = 0;

    // Non-empty once the GPU failed for good; further rendering calls are ignored.
    virtual const std::string& GetFatalError() const = 0;
};

const char* RendererBackendName(RendererBackend backend);

// Parses "vulkan", "vk", "d3d11", "dx11", "auto"
bool ParseRendererBackend(const char* text, RendererBackend& outBackend);

const std::vector<RendererBackend>& GetAvailableRendererBackends();
bool IsRendererBackendAvailable(RendererBackend backend);

// False when only one backend is compiled in or KES_ALLOW_RENDERER_SELECTION=OFF.
bool IsRendererSelectionAllowed();

SDL_WindowFlags GetRendererWindowFlags(RendererBackend backend);

std::vector<RendererBackend> BuildRendererCandidateList(RendererBackend configured);

std::unique_ptr<IRenderer> CreateRenderer(RendererBackend backend);
void RendererUpdateScene(SceneState& scene, const InputState& input);
