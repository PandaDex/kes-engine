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

// Vulkan backend; game code uses IRenderer. Frame: shadows -> HDR scene -> eye adaptation, bloom -> tonemap -> post AA -> UI.

class Scene;
class AssetSystem;
struct SceneObject;

namespace kes::vk
{

    struct GPUMesh
    {
        VkBuffer vertexBuffer = VK_NULL_HANDLE;
        VmaAllocation vertexMemory = VK_NULL_HANDLE;
        VkBuffer indexBuffer = VK_NULL_HANDLE;
        VmaAllocation indexMemory = VK_NULL_HANDLE;
        uint32_t indexCount = 0;
        std::vector<MeshSection> sections;
        std::vector<MeshLod> lods;
        Vector3 boundsCenter = {};
        float boundsRadius = 0.0f;
        uint32_t revision = 0;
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
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
        uint32_t samplerFlags = 0;
    };

    struct GPUMaterialSet
    {
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint32_t textureFlags = 0;
        uint64_t usedStamp = 0;
        std::vector<std::string> textureKeys;
    };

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
        VkDeviceSize alignment = 1;
        VkDeviceSize cursor = 0;
    };

    // kMaxFramesInFlight copies: the CPU records frame N+1 while the GPU executes frame N.
    static constexpr uint32_t kMaxFramesInFlight = 2;

    struct GPUStreamBuffer
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize size = 0;
    };

    struct RetiredUiTexture
    {
        GPUTexture texture;
        uint64_t lastUsableFrame = 0;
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

        VkDescriptorSet uboDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet skyDescriptorSet = VK_NULL_HANDLE;

        GPUStreamBuffer uiVertices;
        GPUStreamBuffer uiIndices;
        GPUStreamBuffer debugVertices;

        GPUStreamBuffer clusterLights;
        GPUStreamBuffer clusterGrid;
        GPUStreamBuffer decals;
        GPUStreamBuffer particleVertices;
        GPUStreamBuffer particleIndices;
    };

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

    struct Renderer
    {
        // Core objects
        VkInstance instance = VK_NULL_HANDLE;
        VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkDevice device = VK_NULL_HANDLE;
        VmaAllocator allocator = VK_NULL_HANDLE;
        VkPhysicalDeviceProperties physicalDeviceProperties = {};
        bool anisotropySupported = false;
        bool bcSupported = false;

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
        VkRenderPass sceneRenderPass = VK_NULL_HANDLE;
        VkRenderPass sceneOpaqueRenderPass = VK_NULL_HANDLE;
        VkRenderPass sceneResumeRenderPass = VK_NULL_HANDLE;
        VkRenderPass shadowRenderPass = VK_NULL_HANDLE;
        VkRenderPass shadowAtlasRenderPass = VK_NULL_HANDLE;
        VkRenderPass backbufferRenderPass = VK_NULL_HANDLE;
        VkSampleCountFlagBits msaaSamples = VK_SAMPLE_COUNT_1_BIT;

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
        VkImage sceneColorImage = VK_NULL_HANDLE;
        VmaAllocation sceneColorMemory = VK_NULL_HANDLE;
        VkImageView sceneColorView = VK_NULL_HANDLE;
        VkFramebuffer sceneFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet sceneColorDescriptorSet = VK_NULL_HANDLE;
        // The no-bloom set has the scene color in the bloom slot.
        VkDescriptorSet tonemapDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet tonemapNoBloomDescriptorSet = VK_NULL_HANDLE;

        // Shadows and image-based ambient
        GPUShadowArray cascadeShadows;
        GPUShadowArray localShadows;
        std::vector<render::ShadowCaster> shadowCasters;
        GPUShadowArray dummyShadows;
        GPUTexture environmentMap = {};
        GPUTexture skyCube = {};
        uint64_t skyCubeKey = 0;
        GPUTexture decalAtlas[render::DecalAtlas_Count] = {};
        render::EnvironmentMaps environment;
        render::FrameSetup frame;
        VkDescriptorSet globalDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet globalNoSslDescriptorSet = VK_NULL_HANDLE;
        bool globalSetDirty = true;
        render::TonemapCBData tonemap = {};
        bool bloomThisFrame = false;
        GraphicsOptions options = {};
        bool depthBiasClampSupported = false;
        GraphicsOptions deferredOptions = {}; // set during a frame, applied after Present
        bool hasDeferredOptions = false;

        // Descriptor / pipeline layouts
        VkDescriptorSetLayout uboSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout materialSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout globalSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout texSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout tonemapSetLayout = VK_NULL_HANDLE;
        VkDescriptorSetLayout skySetLayout = VK_NULL_HANDLE;
        VkPipelineLayout meshPipelineLayout = VK_NULL_HANDLE;
        VkPipelineLayout skyPipelineLayout = VK_NULL_HANDLE;
        VkPipelineLayout tonemapPipelineLayout = VK_NULL_HANDLE;
        VkPipelineLayout blitPipelineLayout = VK_NULL_HANDLE;
        VkDescriptorPool descriptorPool = VK_NULL_HANDLE;

        GPUShaderProgram meshDefaultProgram;
        GPUShaderProgram shadowProgram;
        GPUShaderProgram particleProgram;

        VkShaderModule skyVS = VK_NULL_HANDLE;
        VkShaderModule skyPS = VK_NULL_HANDLE;
        VkPipeline skyPipeline = VK_NULL_HANDLE;

        VkShaderModule tonemapVS = VK_NULL_HANDLE;
        VkShaderModule tonemapPS = VK_NULL_HANDLE;
        VkPipeline tonemapPipeline = VK_NULL_HANDLE;

        // Post AA (FXAA / CMAA2)
        bool postAAAvailable = false;
        PostAntiAliasing postAA = PostAntiAliasing::Off;
        VkRenderPass ldrRenderPass = VK_NULL_HANDLE;
        VkPipeline tonemapLdrPipeline = VK_NULL_HANDLE;
        VkShaderModule presentVS = VK_NULL_HANDLE;
        VkShaderModule presentPS = VK_NULL_HANDLE;
        VkPipeline presentPipeline = VK_NULL_HANDLE;
        GPUTexture ldrColor = {};
        VkFramebuffer ldrFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet presentDescriptorSet = VK_NULL_HANDLE;

        // CMAA2
        static constexpr int kCmaa2PassCount = 4;
        static constexpr int kCmaa2BufferCount = 5;
        VkDescriptorSetLayout cmaa2SetLayout = VK_NULL_HANDLE;
        VkPipelineLayout cmaa2PipelineLayout = VK_NULL_HANDLE;
        VkShaderModule cmaa2Shaders[kCmaa2PassCount] = {};
        VkPipeline cmaa2Pipelines[kCmaa2PassCount] = {};
        GPUTexture cmaa2Edges = {};
        GPUTexture cmaa2Heads = {};
        VkBuffer cmaa2Buffers[kCmaa2BufferCount] = {};
        VmaAllocation cmaa2BufferMemory[kCmaa2BufferCount] = {};
        VkDescriptorSet cmaa2DescriptorSet = VK_NULL_HANDLE;
        uint32_t cmaa2GroupsX = 0;
        uint32_t cmaa2GroupsY = 0;
        bool cmaa2NeedsInit = false;

        // Bloom: downsample passes overwrite a level, upsample passes add onto it.
        bool bloomAvailable = false;
        VkRenderPass bloomRenderPass = VK_NULL_HANDLE;
        VkRenderPass bloomAddRenderPass = VK_NULL_HANDLE;
        VkShaderModule bloomDownVS = VK_NULL_HANDLE;
        VkShaderModule bloomDownPS = VK_NULL_HANDLE;
        VkShaderModule bloomUpVS = VK_NULL_HANDLE;
        VkShaderModule bloomUpPS = VK_NULL_HANDLE;
        VkPipeline bloomDownPipeline = VK_NULL_HANDLE;
        VkPipeline bloomUpPipeline = VK_NULL_HANDLE;
        int bloomLevelCount = 0;
        int bloomSizes[render::kBloomMaxLevels][2] = {};
        GPUTexture bloomLevels[render::kBloomMaxLevels] = {};
        VkFramebuffer bloomFramebuffers[render::kBloomMaxLevels] = {};
        VkDescriptorSet bloomDescriptorSets[render::kBloomMaxLevels] = {};

        // Depth + normal prepass and screen-space lighting
        bool screenSpaceAvailable = false;
        bool prepassThisFrame = false;
        VkRenderPass prepassRenderPass = VK_NULL_HANDLE;
        VkRenderPass sslRenderPass = VK_NULL_HANDLE;
        VkDescriptorSetLayout sslSetLayout = VK_NULL_HANDLE;
        VkPipelineLayout sslPipelineLayout = VK_NULL_HANDLE;
        GPUShaderProgram prepassProgram;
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
        VkDescriptorSet sslDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet sslBlurDescriptorSet = VK_NULL_HANDLE;
        // Screen-space reflections, shaded from last frame's scene color
        VkRenderPass ssrRenderPass = VK_NULL_HANDLE;
        VkShaderModule ssrVS = VK_NULL_HANDLE;
        VkShaderModule ssrPS = VK_NULL_HANDLE;
        VkPipeline ssrPipeline = VK_NULL_HANDLE;
        GPUTexture ssrColor = {};
        GPUTexture historyColor = {};
        VkFramebuffer ssrFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet ssrDescriptorSet = VK_NULL_HANDLE;
        // Scene color passes (TAA / DoF / motion blur)
        VkShaderModule dofVS = VK_NULL_HANDLE;
        VkShaderModule dofPS = VK_NULL_HANDLE;
        VkPipeline dofPipeline = VK_NULL_HANDLE;
        VkShaderModule taaVS = VK_NULL_HANDLE;
        VkShaderModule taaPS = VK_NULL_HANDLE;
        VkPipeline taaPipeline = VK_NULL_HANDLE;
        VkShaderModule motionBlurVS = VK_NULL_HANDLE;
        VkShaderModule motionBlurPS = VK_NULL_HANDLE;
        VkPipeline motionBlurPipeline = VK_NULL_HANDLE;
        VkFramebuffer dofFramebuffer = VK_NULL_HANDLE;
        VkDescriptorSet dofDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet taaDescriptorSet = VK_NULL_HANDLE;
        GPUTexture taaHistory = {};
        bool taaHistoryInitialized = false;
        bool taaHistoryValid = false;
        uint32_t taaFrameIndex = 0;
        bool historyInitialized = false;
        GPUTexture refractionColor;
        bool refractionInitialized = false;
        bool historyValid = false;
        float prevViewProj[16] = {};
        bool havePrevViewProj = false;

        // Eye adaptation
        bool exposureAvailable = false;
        VkDescriptorSetLayout exposureSetLayout = VK_NULL_HANDLE;
        VkPipelineLayout exposurePipelineLayout = VK_NULL_HANDLE;
        VkShaderModule exposureHistogramCS = VK_NULL_HANDLE;
        VkShaderModule exposureAdaptCS = VK_NULL_HANDLE;
        VkPipeline exposureHistogramPipeline = VK_NULL_HANDLE;
        VkPipeline exposureAdaptPipeline = VK_NULL_HANDLE;
        VkBuffer histogramBuffer = VK_NULL_HANDLE;
        VmaAllocation histogramMemory = VK_NULL_HANDLE;
        VkBuffer exposureStateBuffer = VK_NULL_HANDLE;
        VmaAllocation exposureStateMemory = VK_NULL_HANDLE;
        VkDescriptorSet exposureDescriptorSet = VK_NULL_HANDLE;
        bool exposureNeedsInit = true;
        uint32_t exposureResetSerial = ~0u;
        bool autoExposureWasOn = false;

        // UI pass
        VkSampler linearSampler = VK_NULL_HANDLE;
        VkDescriptorSetLayout uiTexSetLayout = VK_NULL_HANDLE;
        VkPipelineLayout uiPipelineLayout = VK_NULL_HANDLE;
        VkShaderModule uiVS = VK_NULL_HANDLE;
        VkShaderModule uiPS = VK_NULL_HANDLE;
        VkPipeline uiPipeline = VK_NULL_HANDLE;
        VkDescriptorSet uiWhiteDescriptorSet = VK_NULL_HANDLE;
        std::unordered_map<UiTextureHandle, GPUTexture> uiTextures;
        std::vector<RetiredUiTexture> retiredUiTextures;
        std::vector<RetiredMesh> retiredMeshes;
        UiTextureHandle nextUiTextureHandle = 1;
        bool backbufferPassOpen = false;

        // Debug geometry
        VkDescriptorSetLayout debugSetLayout = VK_NULL_HANDLE;
        VkPipelineLayout debugPipelineLayout = VK_NULL_HANDLE;
        VkShaderModule debugVS = VK_NULL_HANDLE;
        VkShaderModule debugPS = VK_NULL_HANDLE;
        VkPipeline debugLinePipeline = VK_NULL_HANDLE;
        VkPipeline debugTrianglePipeline = VK_NULL_HANDLE;
        VkDescriptorSet debugDepthDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet debugNoDepthDescriptorSet = VK_NULL_HANDLE;
        float debugViewProj[16] = {};
        float debugNearPlane = kCameraNearPlane;
        float debugFarPlane = kCameraFarPlane;

        // Frame capture (RequestCapture / TakeCapture)
        bool captureRequested = false;
        bool captureReady = false;
        bool swapchainCanCopy = false;
        VkBuffer captureBuffer = VK_NULL_HANDLE;
        VmaAllocation captureMemory = VK_NULL_HANDLE;
        void* captureMapped = nullptr;
        VkDeviceSize captureSize = 0;
        std::vector<uint8_t> capturePixels;
        int captureWidth = 0;
        int captureHeight = 0;

        // Samplers / default texture
        VkSampler materialSampler = VK_NULL_HANDLE;
        std::unordered_map<uint32_t, VkSampler> textureSamplers;
        VkSampler shadowSampler = VK_NULL_HANDLE;
        GPUTexture whiteTexture = {};

        // Command submission (kMaxFramesInFlight frames in flight)
        VkCommandPool commandPool = VK_NULL_HANDLE;
        VkCommandPool transferCommandPool = VK_NULL_HANDLE;
        FrameResources frames[kMaxFramesInFlight];
        uint32_t frameIndex = 0;
        uint64_t frameNumber = 0;

        // Aliases of frames[frameIndex]'s handles, refreshed when a frame begins.
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkDescriptorSet uboDescriptorSet = VK_NULL_HANDLE;
        VkDescriptorSet skyDescriptorSet = VK_NULL_HANDLE;

        std::vector<VkSemaphore> renderFinishedSemaphores;

        bool frameActive = false;
        std::string fatalError;

#if KES_PROFILE_GPU
        tracy::VkCtx* gpuProfiler = nullptr;
#endif
        bool haveSwapchainImage = false;
        bool swapchainNeedsRecreate = false;
        uint32_t currentSwapchainImageIndex = 0;

        render::OcclusionCuller occlusion;

        // Asset caches
        std::unordered_map<MeshHandle, GPUMesh> gpuMeshes;
        std::unordered_map<GPUModelMeshKey, GPUMesh, GPUModelMeshKeyHasher> gpuModelMeshes;
        std::unordered_map<ShaderHandle, GPUShaderProgram> gpuShaders;
        std::unordered_map<std::string, GPUTexture> gpuTextures;
        std::unordered_map<std::string, GPUMaterialSet> gpuMaterialSets;
        uint64_t assetGeneration = 0;
        uint64_t cacheStamp = 1; // bumped by every preload; material sets not stamped since are evicted

        // Upload batch: one command buffer and one queue wait; staging lives until submit.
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
