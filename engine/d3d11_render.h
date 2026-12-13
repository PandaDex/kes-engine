#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <SDL3/SDL.h>
#include <string>
#include <vector>
#include <unordered_map>
#include "shared.h"
#include "input.h"
#include "camera.h"
#include "mesh.h"
#include "kmodel.h"
#include "material.h"
#include "render_backend.h"
#include "render_common.h"
#include "occlusion_culler.h"
#include "profiler.h"

#if KES_PROFILE_GPU
namespace tracy
{
    class D3D11Ctx;
}
#endif

class Scene;
class AssetSystem;
struct SceneObject;

namespace kes::d3d11
{

    struct GPUMesh;

    struct DrawItem
    {
        const SceneObject* object = nullptr;
        const MaterialData* material = nullptr;
        float distanceSq = 0.0f;
        render::Matrix4 world;
        bool skinned = false;
        GPUMesh* mesh = nullptr;
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
        uint32_t lod = 0;
        Vector3 boundsCenter = {}; // world space; skinned: 0 radius = unknown
        float boundsRadius = 0.0f;
        bool occluded = false; // shadow passes still draw it
    };

    struct GPUMesh
    {
        ID3D11Buffer* vertexBuffer = nullptr;
        ID3D11Buffer* indexBuffer = nullptr;
        UINT indexCount = 0;
        std::vector<MeshSection> sections;
        std::vector<MeshLod> lods;
        Vector3 boundsCenter = {};
        float boundsRadius = 0.0f;
        uint32_t revision = 0;
    };

    struct GPUModelMeshKey
    {
        ModelHandle model = 0;
        uint32_t meshIndex = 0;

        bool operator==(const GPUModelMeshKey& other) const
        {
            return model == other.model && meshIndex == other.meshIndex;
        }
    };

    struct GPUModelMeshKeyHasher
    {
        size_t operator()(const GPUModelMeshKey& key) const
        {
            return (static_cast<size_t>(key.model) << 32) ^ static_cast<size_t>(key.meshIndex);
        }
    };

    struct GPUShaderProgram
    {
        ID3D11VertexShader* vertexShader = nullptr;
        ID3D11PixelShader* pixelShader = nullptr;
        ID3D11InputLayout* inputLayout = nullptr;
    };

    struct GPUTexture
    {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        uint32_t samplerFlags = 0;
    };

    struct GPUShadowArray
    {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        std::vector<ID3D11DepthStencilView*> sliceViews;
        int resolution = 0;
    };

    struct Renderer
    {
        std::string fatalError;

        ID3D11Device* device = nullptr;
        ID3D11DeviceContext* context = nullptr;
        IDXGISwapChain* swapChain = nullptr;

        ID3D11Texture2D* backBuffer = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;

        // HDR scene targets; with MSAA, resolved into sceneColor.
        ID3D11Texture2D* sceneColorMS = nullptr;
        ID3D11RenderTargetView* sceneColorMSRTV = nullptr;
        ID3D11Texture2D* sceneColor = nullptr;
        ID3D11RenderTargetView* sceneColorRTV = nullptr;
        ID3D11ShaderResourceView* sceneColorSRV = nullptr;
        ID3D11Texture2D* depthTexture = nullptr;
        ID3D11DepthStencilView* dsv = nullptr;
        int msaaSamples = 1;

        ID3D11VertexShader* meshVS = nullptr;
        ID3D11PixelShader* meshPS = nullptr;
        ID3D11InputLayout* meshLayout = nullptr;

        ID3D11VertexShader* shadowVS = nullptr;
        ID3D11PixelShader* shadowPS = nullptr;

        ID3D11VertexShader* skyVS = nullptr;
        ID3D11PixelShader* skyPS = nullptr;

        ID3D11VertexShader* tonemapVS = nullptr;
        ID3D11PixelShader* tonemapPS = nullptr;
        ID3D11Buffer* tonemapCB = nullptr; // also the present and bloom constants (BlitCBData)

        // Bloom
        bool bloomAvailable = false;
        ID3D11VertexShader* bloomDownVS = nullptr;
        ID3D11PixelShader* bloomDownPS = nullptr;
        ID3D11VertexShader* bloomUpVS = nullptr;
        ID3D11PixelShader* bloomUpPS = nullptr;
        ID3D11BlendState* additiveBlendState = nullptr;
        int bloomLevelCount = 0;
        int bloomSizes[render::kBloomMaxLevels][2] = {};
        ID3D11Texture2D* bloomTextures[render::kBloomMaxLevels] = {};
        ID3D11RenderTargetView* bloomRTVs[render::kBloomMaxLevels] = {};
        ID3D11ShaderResourceView* bloomSRVs[render::kBloomMaxLevels] = {};

        // Depth + normal prepass and screen-space lighting
        bool screenSpaceAvailable = false;
        ID3D11VertexShader* prepassVS = nullptr;
        ID3D11PixelShader* prepassPS = nullptr;
        ID3D11VertexShader* sslVS = nullptr;
        ID3D11PixelShader* sslPS = nullptr;
        ID3D11VertexShader* sslBlurVS = nullptr;
        ID3D11PixelShader* sslBlurPS = nullptr;
        ID3D11Texture2D* prepassNormal = nullptr;
        ID3D11RenderTargetView* prepassNormalRTV = nullptr;
        ID3D11ShaderResourceView* prepassNormalSRV = nullptr;
        ID3D11Texture2D* prepassDepth = nullptr;
        ID3D11DepthStencilView* prepassDSV = nullptr;
        ID3D11ShaderResourceView* prepassDepthSRV = nullptr;
        ID3D11Texture2D* sslRaw = nullptr;
        ID3D11RenderTargetView* sslRawRTV = nullptr;
        ID3D11ShaderResourceView* sslRawSRV = nullptr;
        ID3D11Texture2D* ssl = nullptr;
        ID3D11RenderTargetView* sslRTV = nullptr;
        ID3D11ShaderResourceView* sslSRV = nullptr;
        // Screen-space reflections (ssr.slang) from last frame's scene color.
        ID3D11VertexShader* ssrVS = nullptr;
        ID3D11PixelShader* ssrPS = nullptr;
        ID3D11Texture2D* ssrColor = nullptr;
        ID3D11RenderTargetView* ssrRTV = nullptr;
        ID3D11ShaderResourceView* ssrSRV = nullptr;
        ID3D11Texture2D* historyColor = nullptr;
        ID3D11ShaderResourceView* historySRV = nullptr;
        ID3D11Texture2D* refractionColor = nullptr;
        ID3D11ShaderResourceView* refractionSRV = nullptr;
        // Scene color passes (TAA / DoF / motion blur)
        ID3D11VertexShader* dofVS = nullptr;
        ID3D11PixelShader* dofPS = nullptr;
        ID3D11VertexShader* taaVS = nullptr;
        ID3D11PixelShader* taaPS = nullptr;
        ID3D11VertexShader* motionBlurVS = nullptr;
        ID3D11PixelShader* motionBlurPS = nullptr;
        ID3D11Texture2D* taaHistory = nullptr;
        ID3D11ShaderResourceView* taaHistorySRV = nullptr;
        bool taaHistoryValid = false;
        uint32_t taaFrameIndex = 0;
        bool historyValid = false;
        float prevViewProj[16] = {};
        bool havePrevViewProj = false;

        // Eye adaptation
        bool exposureAvailable = false;
        ID3D11ComputeShader* exposureHistogramCS = nullptr;
        ID3D11ComputeShader* exposureAdaptCS = nullptr;
        ID3D11Buffer* exposureCB = nullptr;
        ID3D11Buffer* histogramBuffer = nullptr;
        ID3D11UnorderedAccessView* histogramUAV = nullptr;
        ID3D11Buffer* exposureStateBuffer = nullptr;
        ID3D11UnorderedAccessView* exposureStateUAV = nullptr;
        ID3D11ShaderResourceView* exposureStateSRV = nullptr;
        uint32_t exposureResetSerial = ~0u;
        bool autoExposureWasOn = false;
        render::TonemapCBData tonemap = {};

        // Post AA (FXAA / CMAA2)
        bool postAAAvailable = false;
        PostAntiAliasing postAA = PostAntiAliasing::Off;
        ID3D11VertexShader* presentVS = nullptr;
        ID3D11PixelShader* presentPS = nullptr;
        ID3D11Texture2D* ldrColor = nullptr;
        ID3D11RenderTargetView* ldrColorRTV = nullptr;
        ID3D11ShaderResourceView* ldrColorSRV = nullptr;
        ID3D11UnorderedAccessView* ldrColorUAV = nullptr;

        // CMAA2
        static constexpr int kCmaa2PassCount = 4;
        static constexpr int kCmaa2BufferCount = 5;
        ID3D11ComputeShader* cmaa2Shaders[kCmaa2PassCount] = {};
        ID3D11Texture2D* cmaa2Edges = nullptr;
        ID3D11UnorderedAccessView* cmaa2EdgesUAV = nullptr;
        ID3D11Texture2D* cmaa2Heads = nullptr;
        ID3D11UnorderedAccessView* cmaa2HeadsUAV = nullptr;
        ID3D11Buffer* cmaa2Buffers[kCmaa2BufferCount] = {};
        ID3D11UnorderedAccessView* cmaa2BufferUAVs[kCmaa2BufferCount] = {};
        UINT cmaa2GroupsX = 0;
        UINT cmaa2GroupsY = 0;

        // UI pass
        ID3D11VertexShader* uiVS = nullptr;
        ID3D11PixelShader* uiPS = nullptr;
        ID3D11InputLayout* uiLayout = nullptr;
        ID3D11Buffer* uiCB = nullptr;
        ID3D11Buffer* uiVertexBuffer = nullptr;
        ID3D11Buffer* uiIndexBuffer = nullptr;
        UINT uiVertexCapacity = 0;
        UINT uiIndexCapacity = 0;
        ID3D11BlendState* uiBlendState = nullptr;
        ID3D11RasterizerState* uiRS = nullptr;
        std::unordered_map<UiTextureHandle, GPUTexture> uiTextures;
        UiTextureHandle nextUiTextureHandle = 1;

        // Debug geometry
        ID3D11VertexShader* debugVS = nullptr;
        ID3D11PixelShader* debugPS = nullptr;
        ID3D11InputLayout* debugLayout = nullptr;
        ID3D11Buffer* debugCB = nullptr;
        ID3D11Buffer* debugVertexBuffer = nullptr;
        UINT debugVertexCapacity = 0;
        float debugViewProj[16] = {};
        float debugNearPlane = kCameraNearPlane;
        float debugFarPlane = kCameraFarPlane;
        bool prepassThisFrame = false;

        // Frame capture (RequestCapture / TakeCapture)
        bool captureRequested = false;
        bool captureReady = false;
        ID3D11Texture2D* captureStaging = nullptr;
        UINT captureStagingWidth = 0;
        UINT captureStagingHeight = 0;
        std::vector<uint8_t> capturePixels;
        int captureWidth = 0;
        int captureHeight = 0;

        ID3D11Buffer* sceneCB = nullptr;
        ID3D11Buffer* skyCB = nullptr;
        ID3D11Buffer* modelCB = nullptr;
        ID3D11Buffer* materialCB = nullptr;

        ID3D11RasterizerState* solidRS = nullptr;
        ID3D11RasterizerState* solidNoCullRS = nullptr;
        ID3D11RasterizerState* wireRS = nullptr;
        ID3D11RasterizerState* wireNoCullRS = nullptr;
        ID3D11RasterizerState* shadowRS = nullptr;
        ID3D11BlendState* opaqueBlendState = nullptr;
        ID3D11BlendState* alphaBlendState = nullptr;
        ID3D11DepthStencilState* depthWriteState = nullptr;
        ID3D11DepthStencilState* depthReadState = nullptr;
        ID3D11DepthStencilState* depthAlwaysState = nullptr;

        ID3D11SamplerState* materialSampler = nullptr;
        std::unordered_map<uint32_t, ID3D11SamplerState*> textureSamplers;
        ID3D11SamplerState* linearClampSampler = nullptr;
        ID3D11SamplerState* shadowSampler = nullptr;
        GPUTexture whiteTexture = {};

        // Shadows and image-based ambient
        GPUShadowArray cascadeShadows;
        GPUShadowArray localShadows;
        std::vector<render::ShadowCaster> shadowCasters;
        GPUTexture environmentMap = {};
        GPUTexture skyCube = {};
        uint64_t skyCubeKey = 0;
        render::EnvironmentMaps environment;
        render::FrameSetup frame;

        GraphicsOptions options = {};

        render::OcclusionCuller occlusion;
        std::unordered_map<MeshHandle, GPUMesh> gpuMeshes;
        std::unordered_map<GPUModelMeshKey, GPUMesh, GPUModelMeshKeyHasher> gpuModelMeshes;
        std::unordered_map<ShaderHandle, GPUShaderProgram> gpuShaders;
        std::unordered_map<std::string, GPUTexture> gpuTextures;
        uint64_t assetGeneration = 0;

        int windowWidth = 0;
        int windowHeight = 0;
        int renderWidth = 0;
        int renderHeight = 0;
        bool preservePresentationAspect = true;
        bool preferIntegerPresentationScale = true;

        bool vsync = true;
        bool tearingSupported = false;

#if KES_PROFILE_GPU
        tracy::D3D11Ctx* gpuProfiler = nullptr;
#endif
        UINT swapChainFlags = 0;

        std::vector<DrawItem> opaqueDrawItems;
        std::vector<DrawItem> transparentDrawItems;

        // Particles and clustered point lights
        ID3D11VertexShader* particleVS = nullptr;
        ID3D11PixelShader* particlePS = nullptr;
        ID3D11InputLayout* particleLayout = nullptr;
        ID3D11BlendState* particleBlendStates[3] = {};
        ID3D11Buffer* particleVertexBuffer = nullptr;
        ID3D11Buffer* particleIndexBuffer = nullptr;
        UINT particleVertexCapacity = 0;
        UINT particleIndexCapacity = 0;
        render::ParticleGeometry particleGeometry;
        ID3D11Buffer* clusterLightBuffer = nullptr;
        ID3D11ShaderResourceView* clusterLightSRV = nullptr;
        ID3D11Buffer* clusterGridBuffer = nullptr;
        ID3D11ShaderResourceView* clusterGridSRV = nullptr;
        ID3D11Buffer* decalBuffer = nullptr;
        ID3D11ShaderResourceView* decalSRV = nullptr;
        GPUTexture decalAtlas[render::DecalAtlas_Count] = {};
    };

    bool RendererInit(Renderer& renderer, SDL_Window* window, const NativeRenderSurface* native, const AppConfig& config);
    void RendererShutdown(Renderer& renderer);

    bool RendererResize(Renderer& renderer, int width, int height);
    bool RendererSetRenderResolution(Renderer& renderer, int width, int height);
    void RendererSetVSync(Renderer& renderer, bool enabled);
    void RendererSetGraphicsOptions(Renderer& renderer, const GraphicsOptions& options);
    void RendererRenderScene(Renderer& renderer, const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets);
    void RendererPreloadAssets(Renderer& renderer, const AssetSystem& assets);
    void RendererBeginBackbufferOverlay(Renderer& renderer);
    UiTextureHandle RendererCreateUiTexture(Renderer& renderer, int width, int height, const uint8_t* rgbaPixels);
    void RendererDestroyUiTexture(Renderer& renderer, UiTextureHandle texture);
    void RendererRenderUi(Renderer& renderer, const UiDrawList& drawList);
    void RendererRenderDebug(Renderer& renderer, const DebugDrawList& drawList);
    void RendererRequestCapture(Renderer& renderer);
    bool RendererTakeCapture(Renderer& renderer, std::vector<uint8_t>& outRgba, int& outWidth, int& outHeight);
    void RendererPresent(Renderer& renderer);
    void RendererRender(Renderer& renderer, const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets);

} // namespace kes::d3d11
