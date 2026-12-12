#pragma once
#include <vulkan/vulkan.h>
#include <vk_mem_alloc.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>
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
    class VkCtx;
}
#endif

// Vulkan renderer backend. Internal to the engine: game code talks to the
// renderer through IRenderer (render_backend.h).
//
// Frame: shadow depth passes (sun cascades + local lights) -> HDR scene pass
// (RGBA16F, MSAA with resolve) -> eye adaptation (compute) and bloom (fragment
// passes) -> tonemap into the swapchain image -> UI.
// With post AA: tonemap into an RGBA8 target -> CMAA2 (compute) -> present
// (copy or FXAA) into the swapchain image -> UI.
//
// Descriptor sets of mesh pipelines:
//   set 0  SceneCB, ModelCB (dynamic), MaterialCB (dynamic)
//   set 1  material textures (5 combined image samplers), one set per material
//   set 2  environment cube, cascade shadows, local shadows + samplers (one set)

class Scene;
class AssetSystem;
struct SceneObject;

namespace kes::vk
{

    // GPU-side mesh: one device-local vertex buffer + optional index buffer.
    struct GPUMesh
    {
        VkBuffer vertexBuffer = VK_NULL_HANDLE;
        VmaAllocation vertexMemory = VK_NULL_HANDLE;
        VkBuffer indexBuffer = VK_NULL_HANDLE;
        VmaAllocation indexMemory = VK_NULL_HANDLE;
        uint32_t indexCount = 0;
        std::vector<MeshSection> sections; // never empty once uploaded
        std::vector<MeshLod> lods; // sections per LOD, after the base indices in the same buffers
        Vector3 boundsCenter = {}; // local-space bounding sphere
        float boundsRadius = 0.0f;
        uint32_t revision = 0; // AssetSystem::GetMeshRevision when uploaded
    };

    struct RetiredMesh
    {
        GPUMesh mesh;
        uint64_t lastUsableFrame = 0;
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

    static constexpr uint32_t kMeshPipelineVariantCount = 16;

    struct GPUShaderProgram
    {
        VkShaderModule vertexShader = VK_NULL_HANDLE;
        VkShaderModule pixelShader = VK_NULL_HANDLE;
        VkPipeline pipelines[kMeshPipelineVariantCount] = {};
        uint32_t failedVariants = 0; // bit per variant, so a failed pipeline isn't retried on every draw
    };

    struct GPUTexture
    {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE; // UI textures only (set 0 of the UI pipeline)
        uint32_t samplerFlags = 0;
    };

    // Per-material texture set (set 1) and the Has*Texture flags it implies.
    struct GPUMaterialSet
    {
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint32_t textureFlags = 0;
        uint64_t usedStamp = 0; // Renderer::cacheStamp of the last preload or draw that used it
        std::vector<std::string> textureKeys; // gpuTextures entries it samples
    };

    // Depth image array: one framebuffer per layer for rendering, one array view for sampling.
    struct GPUShadowArray
    {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation memory = VK_NULL_HANDLE;
        VkImageView arrayView = VK_NULL_HANDLE;
        std::vector<VkImageView> layerViews;
        std::vector<VkFramebuffer> framebuffers;
        int resolution = 0;
        int layers = 0;
    };

    struct GPUDynamicRingBuffer
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = VK_NULL_HANDLE;
        uint8_t* mapped = nullptr;
        VkDeviceSize size = 0;
        VkDeviceSize rangeSize = 0; // descriptor range: the whole struct, even when a draw writes less of it
        VkDeviceSize alignment = 1; // minUniformBufferOffsetAlignment
        VkDeviceSize cursor = 0; // next free byte this frame
    };

    // Everything the CPU writes or records for one frame. kMaxFramesInFlight
    // copies let the CPU record frame N+1 while the GPU still executes frame N
    // (D3D11 drivers queue frames the same way behind the immediate context).
    static constexpr uint32_t kMaxFramesInFlight = 2;

    // Host-visible buffer rewritten every frame (UI vertices / indices). Grown
    // when a frame needs more room; safe because the frame's fence was waited.
    struct GPUStreamBuffer
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
    };

    // UI texture waiting for the frames that may still sample it to finish.
    struct RetiredUiTexture
    {
        GPUTexture texture;
        uint64_t lastUsableFrame = 0; // frameNumber when it was released
    };

    struct FrameResources
    {
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkSemaphore imageAvailableSemaphore = VK_NULL_HANDLE;
        VkFence inFlightFence = VK_NULL_HANDLE;

        VkBuffer sceneCB = VK_NULL_HANDLE;
        VmaAllocation sceneCBMemory = VK_NULL_HANDLE;
        void* sceneCBMapped = nullptr;

        VkBuffer skyCB = VK_NULL_HANDLE;
        VmaAllocation skyCBMemory = VK_NULL_HANDLE;
        void* skyCBMapped = nullptr;

        GPUDynamicRingBuffer modelCBRing;
        GPUDynamicRingBuffer materialCBRing;

        VkDescriptorSet uboDescriptorSet = VK_NULL_HANDLE; // points at this frame's sceneCB + rings
        VkDescriptorSet skyDescriptorSet = VK_NULL_HANDLE; // points at this frame's skyCB

        GPUStreamBuffer uiVertices;
        GPUStreamBuffer uiIndices;
        GPUStreamBuffer debugVertices;

        // Clustered point lights (set 0 bindings 3, 4), fixed size, host visible.
        GPUStreamBuffer clusterLights;
        GPUStreamBuffer clusterGrid;
        GPUStreamBuffer decals;
        GPUStreamBuffer particleVertices;
        GPUStreamBuffer particleIndices;
    };

    // Everything per object that doesn't depend on the view, computed once a frame.
    struct DrawItem
    {
        const SceneObject* object = nullptr;
        const MaterialData* material = nullptr;
        float distanceSq = 0.0f;
        render::Matrix4 world;
        bool skinned = false;
        GPUMesh* mesh = nullptr;
        uint32_t firstIndex = 0; // one mesh section
        uint32_t indexCount = 0;
        uint32_t lod = 0;
        Vector3 boundsCenter = {}; // world space; skinned: 0 radius = unknown
        float boundsRadius = 0.0f;
        bool occluded = false; // shadow passes still draw it
    };

    struct Renderer
    {
        // Core objects
        VkInstance instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VmaAllocator allocator = VK_NULL_HANDLE; // all buffer and image memory (vulkan_memory.cpp)
        VkPhysicalDeviceProperties physicalDeviceProperties = {};
        bool anisotropySupported = false;
        bool bcSupported = false; // textureCompressionBC

        uint32_t graphicsQueueFamily = 0;
        uint32_t presentQueueFamily = 0;
        VkQueue graphicsQueue = VK_NULL_HANDLE;
        VkQueue presentQueue = VK_NULL_HANDLE;

        // Swap chain / presentation
        VkSwapchainKHR swapchain = VK_NULL_HANDLE;
        VkFormat swapchainFormat = VK_FORMAT_UNDEFINED;
        VkExtent2D swapchainExtent = {};
        std::vector<VkImage> swapchainImages;
        std::vector<VkImageView> swapchainImageViews;
        std::vector<VkFramebuffer> backbufferFramebuffers;

        // Render passes
        VkRenderPass sceneRenderPass = VK_NULL_HANDLE; // HDR color (+ resolve) + depth, msaaSamples
        VkRenderPass sceneOpaqueRenderPass = VK_NULL_HANDLE;
        VkRenderPass sceneResumeRenderPass = VK_NULL_HANDLE;
        VkRenderPass shadowRenderPass = VK_NULL_HANDLE; // depth only
        VkRenderPass shadowAtlasRenderPass = VK_NULL_HANDLE; // same, loads (cached local shadow tiles)
        VkRenderPass backbufferRenderPass = VK_NULL_HANDLE;
        VkSampleCountFlagBits msaaSamples = VK_SAMPLE_COUNT_1_BIT; // of sceneRenderPass

        // HDR scene targets (internal render resolution)
        VkFormat depthFormat = VK_FORMAT_UNDEFINED;
        VkFormat shadowFormat = VK_FORMAT_UNDEFINED;
        bool shadowLinearFilter = true;
        VkImage depthImage = VK_NULL_HANDLE;
        VmaAllocation depthMemory = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        VkImage sceneColorMSImage = VK_NULL_HANDLE;
        VmaAllocation sceneColorMSMemory = VK_NULL_HANDLE;
        VkImageView sceneColorMSView = VK_NULL_HANDLE;
        VkImage sceneColorImage = VK_NULL_HANDLE; // resolved, sampled by the tonemap
        VmaAllocation sceneColorMemory = VK_NULL_HANDLE;
        VkImageView sceneColorView = VK_NULL_HANDLE;
        VkFramebuffer sceneFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet sceneColorDescriptorSet = VK_NULL_HANDLE; // texSetLayout: scene color (bloom input)
        // tonemapSetLayout: scene, bloom level 0, exposure state. The no-bloom set
        // has the scene color in the bloom slot, for frames that skip bloom.
        VkDescriptorSet tonemapDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet tonemapNoBloomDescriptorSet = VK_NULL_HANDLE;

        // Shadows and image-based ambient
        GPUShadowArray cascadeShadows;
        GPUShadowArray localShadows; // one layer: the local shadow atlas
        std::vector<render::ShadowCaster> shadowCasters; // per-frame scratch
        GPUShadowArray dummyShadows; // 1x1, bound when shadows are off
        GPUTexture environmentMap = {};
        GPUTexture skyCube = {}; // background of a .env sky
        uint64_t skyCubeKey = 0;
        GPUTexture decalAtlas[render::DecalAtlas_Count] = {}; // created with the first decal texture
        render::EnvironmentMaps environment;
        render::FrameSetup frame;
        VkDescriptorSet globalDescriptorSet = VK_NULL_HANDLE; // set 2, screen-space lighting at binding 5
        VkDescriptorSet globalNoSslDescriptorSet = VK_NULL_HANDLE; // set 2 with the white texture at binding 5
        bool globalSetDirty = true;
        render::TonemapCBData tonemap = {}; // this frame's tonemap constants
        bool bloomThisFrame = false;
        GraphicsOptions options = {};
        bool depthBiasClampSupported = false;
        GraphicsOptions deferredOptions = {}; // set during a frame, applied after Present
        bool hasDeferredOptions = false;

        // Descriptor / pipeline layouts
        VkDescriptorSetLayout uboSetLayout = VK_NULL_HANDLE; // set 0: SceneCB, ModelCB(dyn), MaterialCB(dyn)
        VkDescriptorSetLayout materialSetLayout = VK_NULL_HANDLE; // set 1: 5 combined image samplers
        VkDescriptorSetLayout globalSetLayout = VK_NULL_HANDLE; // set 2: env, shadows, samplers
        VkDescriptorSetLayout texSetLayout = VK_NULL_HANDLE; // present / bloom set 0: combined image sampler (linear)
        VkDescriptorSetLayout tonemapSetLayout = VK_NULL_HANDLE; // scene + bloom (linear samplers), exposure state buffer
        VkDescriptorSetLayout skySetLayout = VK_NULL_HANDLE; // sky set 0: SkyCB
        VkPipelineLayout meshPipelineLayout = VK_NULL_HANDLE;
        VkPipelineLayout skyPipelineLayout = VK_NULL_HANDLE;
        VkPipelineLayout tonemapPipelineLayout = VK_NULL_HANDLE; // tonemapSetLayout + push constant: TonemapCBData
        VkPipelineLayout blitPipelineLayout = VK_NULL_HANDLE; // texSetLayout + push constant: BlitCBData (present, bloom)
        VkDescriptorPool descriptorPool = VK_NULL_HANDLE;

        GPUShaderProgram meshDefaultProgram;
        GPUShaderProgram shadowProgram; // pipelines[0] = the shadow pipeline
        GPUShaderProgram particleProgram; // pipelines[ParticleBlend]

        VkShaderModule skyVS = VK_NULL_HANDLE;
        VkShaderModule skyPS = VK_NULL_HANDLE;
        VkPipeline skyPipeline = VK_NULL_HANDLE;

        VkShaderModule tonemapVS = VK_NULL_HANDLE;
        VkShaderModule tonemapPS = VK_NULL_HANDLE;
        VkPipeline tonemapPipeline = VK_NULL_HANDLE;

        // Post anti-aliasing (FXAA / CMAA2): tonemap into ldrColor (RGBA8, render
        // resolution, sRGB encoded), CMAA2 in place, present.slang to the backbuffer.
        bool postAAAvailable = false; // pipelines created; otherwise post AA stays off
        PostAntiAliasing postAA = PostAntiAliasing::Off; // what the scene targets were created for
        VkRenderPass ldrRenderPass = VK_NULL_HANDLE;
        VkPipeline tonemapLdrPipeline = VK_NULL_HANDLE;
        VkShaderModule presentVS = VK_NULL_HANDLE;
        VkShaderModule presentPS = VK_NULL_HANDLE;
        VkPipeline presentPipeline = VK_NULL_HANDLE; // blitPipelineLayout
        GPUTexture ldrColor = {};
        VkFramebuffer ldrFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet presentDescriptorSet = VK_NULL_HANDLE;

        // CMAA2 (cmaa2*.slang): edges, ProcessCandidates and DeferredApply with indirect dispatch.
        static constexpr int kCmaa2PassCount = 4; // edges, dispatch args, process candidates, deferred apply
        static constexpr int kCmaa2BufferCount = 5; // shape candidates, blend locations, blend items, control, indirect args
        VkDescriptorSetLayout cmaa2SetLayout = VK_NULL_HANDLE;
        VkPipelineLayout cmaa2PipelineLayout = VK_NULL_HANDLE;
        VkShaderModule cmaa2Shaders[kCmaa2PassCount] = {};
        VkPipeline cmaa2Pipelines[kCmaa2PassCount] = {};
        GPUTexture cmaa2Edges = {}; // R32_UINT, two pixels per texel
        GPUTexture cmaa2Heads = {}; // R32_UINT, one per 2x2 quad
        VkBuffer cmaa2Buffers[kCmaa2BufferCount] = {};
        VmaAllocation cmaa2BufferMemory[kCmaa2BufferCount] = {};
        VkDescriptorSet cmaa2DescriptorSet = VK_NULL_HANDLE;
        uint32_t cmaa2GroupsX = 0;
        uint32_t cmaa2GroupsY = 0;
        bool cmaa2NeedsInit = false; // clear the counters, move the images to GENERAL

        // Bloom (bloom_downsample / bloom_upsample.slang): RGBA16F chain from half
        // the render resolution down, summed back up into level 0. Downsample
        // passes overwrite a level, upsample passes add onto it.
        bool bloomAvailable = false; // pipelines created
        VkRenderPass bloomRenderPass = VK_NULL_HANDLE; // don't care -> shader read
        VkRenderPass bloomAddRenderPass = VK_NULL_HANDLE; // load -> shader read (compatible with bloomRenderPass)
        VkShaderModule bloomDownVS = VK_NULL_HANDLE;
        VkShaderModule bloomDownPS = VK_NULL_HANDLE;
        VkShaderModule bloomUpVS = VK_NULL_HANDLE;
        VkShaderModule bloomUpPS = VK_NULL_HANDLE;
        VkPipeline bloomDownPipeline = VK_NULL_HANDLE;
        VkPipeline bloomUpPipeline = VK_NULL_HANDLE; // additive
        int bloomLevelCount = 0; // 0 = no targets (bloom off)
        int bloomSizes[render::kBloomMaxLevels][2] = {};
        GPUTexture bloomLevels[render::kBloomMaxLevels] = {};
        VkFramebuffer bloomFramebuffers[render::kBloomMaxLevels] = {};
        VkDescriptorSet bloomDescriptorSets[render::kBloomMaxLevels] = {}; // texSetLayout, level as the source

        // Depth + normal prepass (depth_normal.slang) and screen-space lighting
        // (screen_space_lighting[_blur].slang: AO + contact shadows) at the
        // render resolution, before the scene pass, which samples `ssl`.
        bool screenSpaceAvailable = false; // pipelines created
        bool prepassThisFrame = false;
        VkRenderPass prepassRenderPass = VK_NULL_HANDLE; // RGBA16F normal + D32 depth, both end shader-readable
        VkRenderPass sslRenderPass = VK_NULL_HANDLE; // RG8, don't care -> shader read
        VkDescriptorSetLayout sslSetLayout = VK_NULL_HANDLE; // set 1: two sampled images (Load)
        VkPipelineLayout sslPipelineLayout = VK_NULL_HANDLE; // uboSetLayout + sslSetLayout
        GPUShaderProgram prepassProgram; // pipelines[0] single sided, [1] double sided
        VkShaderModule sslVS = VK_NULL_HANDLE;
        VkShaderModule sslPS = VK_NULL_HANDLE;
        VkShaderModule sslBlurVS = VK_NULL_HANDLE;
        VkShaderModule sslBlurPS = VK_NULL_HANDLE;
        VkPipeline sslPipeline = VK_NULL_HANDLE;
        VkPipeline sslBlurPipeline = VK_NULL_HANDLE;
        GPUTexture prepassNormal = {};
        GPUTexture prepassDepth = {};
        GPUTexture sslRaw = {};
        GPUTexture ssl = {};
        VkFramebuffer prepassFramebuffer = VK_NULL_HANDLE;
        VkFramebuffer sslRawFramebuffer = VK_NULL_HANDLE;
        VkFramebuffer sslFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet sslDescriptorSet = VK_NULL_HANDLE; // depth + normal
        VkDescriptorSet sslBlurDescriptorSet = VK_NULL_HANDLE; // depth + raw lighting
        // Screen-space reflections (ssr.slang): RGBA16F, traced against the
        // prepass and shaded from last frame's scene color (historyColor,
        // copied from the scene color after each scene pass).
        VkRenderPass ssrRenderPass = VK_NULL_HANDLE; // RGBA16F, don't care -> shader read
        VkShaderModule ssrVS = VK_NULL_HANDLE;
        VkShaderModule ssrPS = VK_NULL_HANDLE;
        VkPipeline ssrPipeline = VK_NULL_HANDLE;
        GPUTexture ssrColor = {};
        GPUTexture historyColor = {};
        VkFramebuffer ssrFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet ssrDescriptorSet = VK_NULL_HANDLE; // depth + normal + history
        // Scene color passes (taa / dof / motion_blur.slang): each reads a copy of
        // the scene color (historyColor) and writes the scene color through
        // dofFramebuffer. TAA also reads and then refreshes taaHistory.
        VkShaderModule dofVS = VK_NULL_HANDLE;
        VkShaderModule dofPS = VK_NULL_HANDLE;
        VkPipeline dofPipeline = VK_NULL_HANDLE;
        VkShaderModule taaVS = VK_NULL_HANDLE;
        VkShaderModule taaPS = VK_NULL_HANDLE;
        VkPipeline taaPipeline = VK_NULL_HANDLE;
        VkShaderModule motionBlurVS = VK_NULL_HANDLE;
        VkShaderModule motionBlurPS = VK_NULL_HANDLE;
        VkPipeline motionBlurPipeline = VK_NULL_HANDLE;
        VkFramebuffer dofFramebuffer = VK_NULL_HANDLE; // the scene color in ssrRenderPass
        VkDescriptorSet dofDescriptorSet = VK_NULL_HANDLE; // depth + normal + history (depth of field, motion blur)
        VkDescriptorSet taaDescriptorSet = VK_NULL_HANDLE; // depth + TAA history + history
        GPUTexture taaHistory = {};
        bool taaHistoryInitialized = false;
        bool taaHistoryValid = false;
        uint32_t taaFrameIndex = 0;
        bool historyInitialized = false; // left UNDEFINED until the first transition
        GPUTexture refractionColor;
        bool refractionInitialized = false;
        bool historyValid = false; // holds a scene color
        float prevViewProj[16] = {};
        bool havePrevViewProj = false;

        // Eye adaptation (exposure_histogram / exposure_adapt.slang). The state
        // buffer carries the adapted exposure from frame to frame.
        bool exposureAvailable = false; // pipelines created
        VkDescriptorSetLayout exposureSetLayout = VK_NULL_HANDLE; // scene color, histogram, state
        VkPipelineLayout exposurePipelineLayout = VK_NULL_HANDLE; // + push constant: ExposureCBData
        VkShaderModule exposureHistogramCS = VK_NULL_HANDLE;
        VkShaderModule exposureAdaptCS = VK_NULL_HANDLE;
        VkPipeline exposureHistogramPipeline = VK_NULL_HANDLE;
        VkPipeline exposureAdaptPipeline = VK_NULL_HANDLE;
        VkBuffer histogramBuffer = VK_NULL_HANDLE;
        VmaAllocation histogramMemory = VK_NULL_HANDLE;
        VkBuffer exposureStateBuffer = VK_NULL_HANDLE;
        VmaAllocation exposureStateMemory = VK_NULL_HANDLE;
        VkDescriptorSet exposureDescriptorSet = VK_NULL_HANDLE;
        bool exposureNeedsInit = true; // zero both buffers before the first use
        uint32_t exposureResetSerial = ~0u; // Scene::GetExposureResetSerial last seen
        bool autoExposureWasOn = false;

        // UI pass (ui.slang): premultiplied alpha, scissor per draw, drawn inside
        // the backbuffer pass after the tonemap.
        VkSampler linearSampler = VK_NULL_HANDLE;
        VkDescriptorSetLayout uiTexSetLayout = VK_NULL_HANDLE; // set 0: combined image sampler (linear)
        VkPipelineLayout uiPipelineLayout = VK_NULL_HANDLE; // + push constant: float4 scaleOffset
        VkShaderModule uiVS = VK_NULL_HANDLE;
        VkShaderModule uiPS = VK_NULL_HANDLE;
        VkPipeline uiPipeline = VK_NULL_HANDLE;
        VkDescriptorSet uiWhiteDescriptorSet = VK_NULL_HANDLE; // whiteTexture through the UI layout
        std::unordered_map<UiTextureHandle, GPUTexture> uiTextures;
        std::vector<RetiredUiTexture> retiredUiTextures;
        std::vector<RetiredMesh> retiredMeshes;
        UiTextureHandle nextUiTextureHandle = 1;
        bool backbufferPassOpen = false; // BeginBackbufferOverlay leaves it open for the UI

        // Debug geometry (debug_draw.slang) on the backbuffer, depth-tested in the shader.
        VkDescriptorSetLayout debugSetLayout = VK_NULL_HANDLE; // one sampled image: the depth prepass
        VkPipelineLayout debugPipelineLayout = VK_NULL_HANDLE; // + push constants (DebugConstants)
        VkShaderModule debugVS = VK_NULL_HANDLE;
        VkShaderModule debugPS = VK_NULL_HANDLE;
        VkPipeline debugLinePipeline = VK_NULL_HANDLE;
        VkPipeline debugTrianglePipeline = VK_NULL_HANDLE;
        VkDescriptorSet debugDepthDescriptorSet = VK_NULL_HANDLE; // prepassDepth
        VkDescriptorSet debugNoDepthDescriptorSet = VK_NULL_HANDLE; // white texture
        float debugViewProj[16] = {}; // last RenderScene's, without TAA jitter
        float debugNearPlane = kCameraNearPlane;
        float debugFarPlane = kCameraFarPlane;

        // Frame capture (RequestCapture / TakeCapture)
        bool captureRequested = false;
        bool captureReady = false;
        bool swapchainCanCopy = false; // swapchain images have TRANSFER_SRC usage
        VkBuffer captureBuffer = VK_NULL_HANDLE;
        VmaAllocation captureMemory = VK_NULL_HANDLE;
        void* captureMapped = nullptr;
        VkDeviceSize captureSize = 0;
        std::vector<uint8_t> capturePixels;
        int captureWidth = 0;
        int captureHeight = 0;

        // Samplers / default texture
        VkSampler materialSampler = VK_NULL_HANDLE; // anisotropic, repeat
        std::unordered_map<uint32_t, VkSampler> textureSamplers;
        VkSampler shadowSampler = VK_NULL_HANDLE; // depth comparison
        GPUTexture whiteTexture = {};

        // Command submission (kMaxFramesInFlight frames in flight)
        VkCommandPool commandPool = VK_NULL_HANDLE;
        VkCommandPool transferCommandPool = VK_NULL_HANDLE;
        FrameResources frames[kMaxFramesInFlight];
        uint32_t frameIndex = 0; // frames[frameIndex] is the frame being recorded
        uint64_t frameNumber = 0; // frames submitted so far (deferred UI texture deletion)

        // Aliases of frames[frameIndex]'s handles, refreshed when a frame begins,
        // so recording code doesn't have to look up the current frame everywhere.
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkDescriptorSet uboDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet skyDescriptorSet = VK_NULL_HANDLE;

        std::vector<VkSemaphore> renderFinishedSemaphores; // one per swapchain image

        bool frameActive = false; // between "start of frame" and RendererPresent
        std::string fatalError; // IRenderer::GetFatalError

#if KES_PROFILE_GPU
        tracy::VkCtx* gpuProfiler = nullptr; // Tracy GPU timestamp context
#endif
        bool haveSwapchainImage = false;
        bool swapchainNeedsRecreate = false;
        uint32_t currentSwapchainImageIndex = 0;

        render::OcclusionCuller occlusion;

        // Asset caches
        std::unordered_map<MeshHandle, GPUMesh> gpuMeshes;
        std::unordered_map<GPUModelMeshKey, GPUMesh, GPUModelMeshKeyHasher> gpuModelMeshes;
        std::unordered_map<ShaderHandle, GPUShaderProgram> gpuShaders;
        std::unordered_map<std::string, GPUTexture> gpuTextures; // key: usage + resolved path
        std::unordered_map<std::string, GPUMaterialSet> gpuMaterialSets; // key: the five texture paths
        uint64_t assetGeneration = 0;
        uint64_t cacheStamp = 1; // bumped by every preload; material sets not stamped since are evicted

        // Upload batch (RendererPreloadAssets): uploads share one command buffer
        // and one queue wait; staging buffers live until the batch is submitted.
        VkCommandBuffer uploadBatch = VK_NULL_HANDLE;
        std::vector<std::pair<VkBuffer, VmaAllocation>> uploadStaging;
        VkDeviceSize uploadStagingBytes = 0;

        int windowWidth = 0;
        int windowHeight = 0;
        int renderWidth = 0;
        int renderHeight = 0;
        bool preservePresentationAspect = true;
        bool preferIntegerPresentationScale = true;
        bool vsync = true;

        // Per-frame scratch, kept to reuse its storage.
        std::vector<DrawItem> opaqueDrawItems;
        std::vector<DrawItem> transparentDrawItems;
        render::ParticleGeometry particleGeometry;
    };

    bool RendererInit(Renderer& renderer, SDL_Window* window, const NativeRenderSurface* native, const AppConfig& config);
    void RendererRenderDebug(Renderer& renderer, const DebugDrawList& drawList);
    void RendererRequestCapture(Renderer& renderer);
    bool RendererTakeCapture(Renderer& renderer, std::vector<uint8_t>& outRgba, int& outWidth, int& outHeight);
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
    void RendererPresent(Renderer& renderer);
    void RendererRender(Renderer& renderer, const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets);

} // namespace kes::vk
