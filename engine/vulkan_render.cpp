#ifndef NOMINMAX
#define NOMINMAX // file_paths.h includes <windows.h>
#endif
#include "vulkan_render.h"
#include <cstdio>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <unordered_set>
#include "file_paths.h"
#include "animation_pose.h"
#include "scene.h"
#include "asset_system.h"
#include "engine_configuration.h"
#include "texture_cook.h"
#include "texture_file.h"
#include "logger.h"
#include "pak_file_system.h"
#include "shader_binary.h"
#if defined(_WIN32)
#include <vulkan/vulkan_win32.h>
#endif

#if KES_PROFILE_GPU
#include <tracy/TracyVulkan.hpp>
// GPU timestamp zone recorded into this frame's command buffer.
#define KES_VK_GPU_ZONE(r, name) TracyVkZone((r).gpuProfiler, (r).commandBuffer, name)
#else
#define KES_VK_GPU_ZONE(r, name) ((void)0)
#endif

namespace kes::vk
{

    using render::Matrix4;

    static constexpr VkFormat kSceneColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    // Post AA input/output: tonemapped, sRGB encoded by the shader (UNORM for storage image use).
    static constexpr VkFormat kLdrColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
    static constexpr VkFormat kPrepassNormalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    static constexpr VkFormat kPrepassDepthFormat = VK_FORMAT_D32_SFLOAT;
    static constexpr VkFormat kScreenLightingFormat = VK_FORMAT_R8G8_UNORM;

    struct RenderVertex
    {
        float px, py, pz;
        float nx, ny, nz;
        float u, v;
        float r, g, b, a;
        uint16_t boneIndices[4];
        float boneWeights[4];
    };

    static void DestroyRendererAssetCaches(Renderer& r);
    static void DestroyGPUShaderProgram(Renderer& r, GPUShaderProgram& program);
    static void DestroyGPUTexture(Renderer& r, GPUTexture& texture);
    static VkDescriptorSet AllocateSampledImageDescriptorSet(Renderer& r, VkImageView view, VkDescriptorSetLayout layout);

    // Shaders are authored once in Slang (engine/shaders/*.slang) and compiled to
    // SPIR-V at build time (cmake/KesShaders.cmake). Nothing is compiled at runtime.

#define VK_CHECK_RET(expr, msg, retval)                                         \
    do                                                                          \
    {                                                                           \
        VkResult vkCheckResult_ = (expr);                                       \
        if (vkCheckResult_ != VK_SUCCESS)                                       \
        {                                                                       \
            EngineLogf("%s failed: %d", msg, static_cast<int>(vkCheckResult_)); \
            return retval;                                                      \
        }                                                                       \
    } while (0)

    static VkDeviceSize AlignUp(VkDeviceSize value, VkDeviceSize alignment)
    {
        if (alignment == 0)
            return value;
        return (value + alignment - 1) & ~(alignment - 1);
    }

    // Host-visible buffers are persistently mapped: outMapped receives the pointer.
    static bool CreateBuffer(Renderer& r, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags properties, VkBuffer& outBuffer, VmaAllocation& outMemory,
        void** outMapped = nullptr)
    {
        VkBufferCreateInfo bufferInfo = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bufferInfo.size = size;
        bufferInfo.usage = usage;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        const bool hostVisible = (properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
        VmaAllocationCreateInfo allocInfo = {};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
        allocInfo.requiredFlags = properties;
        if (hostVisible)
            allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;

        VmaAllocationInfo info = {};
        const VkResult result = vmaCreateBuffer(r.allocator, &bufferInfo, &allocInfo, &outBuffer, &outMemory, &info);
        if (result != VK_SUCCESS)
        {
            EngineLogf("vmaCreateBuffer failed: %d (%llu bytes)", static_cast<int>(result), static_cast<unsigned long long>(size));
            outBuffer = VK_NULL_HANDLE;
            outMemory = VK_NULL_HANDLE;
            return false;
        }
        if (outMapped)
            *outMapped = info.pMappedData;
        return true;
    }

    static void DestroyBuffer(Renderer& r, VkBuffer& buffer, VmaAllocation& memory)
    {
        if (buffer || memory)
            vmaDestroyBuffer(r.allocator, buffer, memory);
        buffer = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
    }

    static void DestroyImage(Renderer& r, VkImage& image, VmaAllocation& memory)
    {
        if (image || memory)
            vmaDestroyImage(r.allocator, image, memory);
        image = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
    }

    static VkCommandBuffer BeginSingleTimeCommands(Renderer& r)
    {
        if (r.uploadBatch)
            return r.uploadBatch;

        VkCommandBufferAllocateInfo allocInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        allocInfo.commandPool = r.transferCommandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;

        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (vkAllocateCommandBuffers(r.device, &allocInfo, &cmd) != VK_SUCCESS)
            return VK_NULL_HANDLE;

        VkCommandBufferBeginInfo beginInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &beginInfo);
        return cmd;
    }

    static const char* VkResultName(VkResult result)
    {
        switch (result)
        {
        case VK_ERROR_DEVICE_LOST:          return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_SURFACE_LOST_KHR:     return "VK_ERROR_SURFACE_LOST_KHR";
        case VK_ERROR_OUT_OF_HOST_MEMORY:   return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        default:                            return "unknown VkResult";
        }
    }

    // Errors here don't recover: the swapchain's own out-of-date results are
    // handled by the callers before this.
    static bool CheckGpuResult(Renderer& r, VkResult result, const char* call)
    {
        if (result >= VK_SUCCESS)
            return true;
        if (r.fatalError.empty())
            r.fatalError = std::string(call) + " failed: " + VkResultName(result) + " (" + std::to_string(static_cast<int>(result)) + ")";
        return false;
    }

    static void EndSingleTimeCommands(Renderer& r, VkCommandBuffer cmd)
    {
        if (cmd == r.uploadBatch)
            return; // submitted with the whole batch
        vkEndCommandBuffer(cmd);

        VkSubmitInfo submitInfo = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &cmd;

        CheckGpuResult(r, vkQueueSubmit(r.graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE), "vkQueueSubmit (upload)");
        CheckGpuResult(r, vkQueueWaitIdle(r.graphicsQueue), "vkQueueWaitIdle"); // asset loading is not perf critical here; mirrors D3D11's synchronous immediate-context uploads

        vkFreeCommandBuffers(r.device, r.transferCommandPool, 1, &cmd);
    }

    // Upload batches

    static void SubmitUploadBatch(Renderer& r)
    {
        if (!r.uploadBatch)
            return;
        VkCommandBuffer cmd = r.uploadBatch;
        r.uploadBatch = VK_NULL_HANDLE;
        EndSingleTimeCommands(r, cmd);
        for (auto& [buffer, memory] : r.uploadStaging)
            DestroyBuffer(r, buffer, memory);
        r.uploadStaging.clear();
        r.uploadStagingBytes = 0;
    }

    static void BeginUploadBatch(Renderer& r)
    {
        if (!r.uploadBatch)
            r.uploadBatch = BeginSingleTimeCommands(r);
    }

    // Staging memory of a batch is capped: past this the batch is submitted and a new one begun.
    constexpr VkDeviceSize kMaxBatchStagingBytes = 256ull * 1024 * 1024;

    static void ReleaseStaging(Renderer& r, VkBuffer& buffer, VmaAllocation& memory, VkDeviceSize size)
    {
        if (!r.uploadBatch)
        {
            DestroyBuffer(r, buffer, memory);
            return;
        }
        r.uploadStaging.emplace_back(buffer, memory);
        r.uploadStagingBytes += size;
        buffer = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
        if (r.uploadStagingBytes >= kMaxBatchStagingBytes)
        {
            SubmitUploadBatch(r);
            BeginUploadBatch(r);
        }
    }

    static bool CreateDeviceLocalBufferWithData(Renderer& r, const void* data, VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer& outBuffer, VmaAllocation& outMemory)
    {
        VkBuffer stagingBuffer = VK_NULL_HANDLE;
        VmaAllocation stagingMemory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        if (!CreateBuffer(r, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                stagingBuffer, stagingMemory, &mapped))
            return false;

        std::memcpy(mapped, data, static_cast<size_t>(size));

        if (!CreateBuffer(r, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT | usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, outBuffer, outMemory))
        {
            DestroyBuffer(r, stagingBuffer, stagingMemory);
            return false;
        }

        VkCommandBuffer cmd = BeginSingleTimeCommands(r);
        if (!cmd)
        {
            DestroyBuffer(r, stagingBuffer, stagingMemory);
            DestroyBuffer(r, outBuffer, outMemory);
            return false;
        }

        VkBufferCopy copyRegion = {};
        copyRegion.size = size;
        vkCmdCopyBuffer(cmd, stagingBuffer, outBuffer, 1, &copyRegion);
        EndSingleTimeCommands(r, cmd);

        ReleaseStaging(r, stagingBuffer, stagingMemory, size);
        return true;
    }

    // Images

    struct ImageDesc
    {
        uint32_t width = 1;
        uint32_t height = 1;
        uint32_t mipLevels = 1;
        uint32_t layers = 1;
        VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
        VkImageUsageFlags usage = 0;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        VkImageCreateFlags flags = 0;
    };

    static bool CreateImage(Renderer& r, const ImageDesc& desc, VkImage& outImage, VmaAllocation& outMemory)
    {
        VkImageCreateInfo imageInfo = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        imageInfo.flags = desc.flags;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.extent = { desc.width, desc.height, 1 };
        imageInfo.mipLevels = desc.mipLevels;
        imageInfo.arrayLayers = desc.layers;
        imageInfo.format = desc.format;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        imageInfo.usage = desc.usage;
        imageInfo.samples = desc.samples;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VmaAllocationCreateInfo allocInfo = {};
        allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        allocInfo.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        // Render targets are large and recreated on resize: their own blocks, so they don't fragment the pools.
        if (desc.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
            allocInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;

        const VkResult result = vmaCreateImage(r.allocator, &imageInfo, &allocInfo, &outImage, &outMemory, nullptr);
        if (result != VK_SUCCESS)
        {
            outImage = VK_NULL_HANDLE;
            outMemory = VK_NULL_HANDLE;
            EngineLogf("vmaCreateImage failed: %d (%ux%u x%u)", static_cast<int>(result), desc.width, desc.height, desc.layers);
            return false;
        }
        return true;
    }

    static VkImageView CreateImageView(Renderer& r, VkImage image, VkFormat format, VkImageAspectFlags aspect,
        VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D, uint32_t baseLayer = 0, uint32_t layerCount = 1,
        uint32_t levelCount = 1)
    {
        VkImageViewCreateInfo viewInfo = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        viewInfo.image = image;
        viewInfo.viewType = type;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = aspect;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = levelCount;
        viewInfo.subresourceRange.baseArrayLayer = baseLayer;
        viewInfo.subresourceRange.layerCount = layerCount;

        VkImageView view = VK_NULL_HANDLE;
        if (vkCreateImageView(r.device, &viewInfo, nullptr, &view) != VK_SUCCESS)
        {
            EngineLogf("vkCreateImageView failed");
            return VK_NULL_HANDLE;
        }
        return view;
    }

    // Coarse but correct barrier for one-off transitions (uploads, creation).
    static void TransitionImageLayout(VkCommandBuffer cmd, VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
        VkImageAspectFlags aspect, uint32_t levels = 1, uint32_t layers = 1)
    {
        VkImageMemoryBarrier barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange.aspectMask = aspect;
        barrier.subresourceRange.levelCount = levels;
        barrier.subresourceRange.layerCount = layers;
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    struct UploadRegion
    {
        uint32_t level = 0;
        uint32_t layer = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        VkDeviceSize offset = 0;
        int32_t x = 0; // texels into the level
        int32_t y = 0;
    };

    // Copies `bytes` into the image's regions and leaves it in SHADER_READ_ONLY_OPTIMAL.
    // From UNDEFINED the rest of the image is undefined; pass SHADER_READ_ONLY_OPTIMAL to keep it.
    static bool UploadImage(Renderer& r, VkImage image, const void* bytes, VkDeviceSize size, const std::vector<UploadRegion>& regions,
        uint32_t levels, uint32_t layers, VkImageLayout oldLayout = VK_IMAGE_LAYOUT_UNDEFINED)
    {
        VkBuffer stagingBuffer = VK_NULL_HANDLE;
        VmaAllocation stagingMemory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        if (!CreateBuffer(r, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, stagingBuffer, stagingMemory, &mapped))
            return false;

        std::memcpy(mapped, bytes, static_cast<size_t>(size));

        VkCommandBuffer cmd = BeginSingleTimeCommands(r);
        if (!cmd)
        {
            DestroyBuffer(r, stagingBuffer, stagingMemory);
            return false;
        }

        TransitionImageLayout(cmd, image, oldLayout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, levels, layers);
        std::vector<VkBufferImageCopy> copies;
        copies.reserve(regions.size());
        for (const UploadRegion& region : regions)
        {
            VkBufferImageCopy copy = {};
            copy.bufferOffset = region.offset;
            copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            copy.imageSubresource.mipLevel = region.level;
            copy.imageSubresource.baseArrayLayer = region.layer;
            copy.imageSubresource.layerCount = 1;
            copy.imageOffset = { region.x, region.y, 0 };
            copy.imageExtent = { region.width, region.height, 1 };
            copies.push_back(copy);
        }
        vkCmdCopyBufferToImage(cmd, stagingBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<uint32_t>(copies.size()), copies.data());
        TransitionImageLayout(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, levels, layers);

        EndSingleTimeCommands(r, cmd);
        ReleaseStaging(r, stagingBuffer, stagingMemory, size);
        return true;
    }

    static bool CreateTexture2D(Renderer& r, const std::vector<render::MipLevel>& levels, VkFormat format, GPUTexture& out)
    {
        if (levels.empty())
            return false;
        std::vector<uint8_t> bytes;
        std::vector<UploadRegion> regions;
        for (uint32_t level = 0; level < static_cast<uint32_t>(levels.size()); ++level)
        {
            regions.push_back({ level, 0, levels[level].width, levels[level].height, bytes.size() });
            bytes.insert(bytes.end(), levels[level].pixels.begin(), levels[level].pixels.end());
        }

        ImageDesc desc;
        desc.width = levels[0].width;
        desc.height = levels[0].height;
        desc.mipLevels = static_cast<uint32_t>(levels.size());
        desc.format = format;
        desc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (!CreateImage(r, desc, out.image, out.memory) ||
            !UploadImage(r, out.image, bytes.data(), bytes.size(), regions, desc.mipLevels, 1))
        {
            DestroyGPUTexture(r, out);
            return false;
        }
        out.view = CreateImageView(r, out.image, format, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, 1, desc.mipLevels);
        if (!out.view)
        {
            DestroyGPUTexture(r, out);
            return false;
        }
        return true;
    }

    // Creates a shader module from a precompiled SPIR-V binary produced by slangc.
    static VkShaderModule CreateShaderModuleFromBinary(Renderer& r, const std::string& sourcePath, ShaderStage stage)
    {
        std::vector<uint8_t> bytes;
        std::string error;
        if (!LoadCompiledShader(sourcePath, stage, RendererBackend::Vulkan, bytes, &error))
        {
            EngineLogf("%s", error.c_str());
            return VK_NULL_HANDLE;
        }
        if (bytes.size() % sizeof(uint32_t) != 0)
        {
            EngineLogf("Invalid SPIR-V size for %s", BuildCompiledShaderPath(sourcePath, stage, RendererBackend::Vulkan).c_str());
            return VK_NULL_HANDLE;
        }

        // Copy into a uint32_t buffer to guarantee the alignment Vulkan requires.
        std::vector<uint32_t> spirv(bytes.size() / sizeof(uint32_t));
        std::memcpy(spirv.data(), bytes.data(), bytes.size());

        VkShaderModuleCreateInfo moduleInfo = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        moduleInfo.codeSize = bytes.size();
        moduleInfo.pCode = spirv.data();

        VkShaderModule module = VK_NULL_HANDLE;
        if (vkCreateShaderModule(r.device, &moduleInfo, nullptr, &module) != VK_SUCCESS)
        {
            EngineLogf("vkCreateShaderModule failed for %s", BuildCompiledShaderPath(sourcePath, stage, RendererBackend::Vulkan).c_str());
            return VK_NULL_HANDLE;
        }
        return module;
    }

    // Instance / device / swap chain creation

#ifndef NDEBUG
    static VKAPI_ATTR VkBool32 VKAPI_CALL DebugMessengerCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT type,
        const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
        void* userData)
    {
        (void)type;
        (void)userData;
        if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
            EngineLogf("[vulkan] %s", callbackData->pMessage);
        return VK_FALSE;
    }
#endif

#if !defined(_WIN32)
    // VkXlibSurfaceCreateInfoKHR without the X11 headers (their macros clash with engine names).
    struct XlibSurfaceCreateInfo
    {
        VkStructureType sType;
        const void* pNext;
        VkFlags flags;
        void* dpy;
        unsigned long window;
    };
    using PFN_CreateXlibSurface = VkResult(VKAPI_PTR*)(VkInstance, const XlibSurfaceCreateInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);
#endif

    static bool CreateNativeSurface(Renderer& r, const NativeRenderSurface& native)
    {
#if defined(_WIN32)
        VkWin32SurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
        info.hinstance = GetModuleHandleW(nullptr);
        info.hwnd = static_cast<HWND>(native.window);
        VK_CHECK_RET(vkCreateWin32SurfaceKHR(r.instance, &info, nullptr, &r.surface), "vkCreateWin32SurfaceKHR", false);
#else
        auto create = reinterpret_cast<PFN_CreateXlibSurface>(vkGetInstanceProcAddr(r.instance, "vkCreateXlibSurfaceKHR"));
        if (!create || !native.display)
        {
            EngineLog("Embedded Vulkan surface needs X11 (VK_KHR_xlib_surface and a Display).");
            return false;
        }
        XlibSurfaceCreateInfo info = { VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR };
        info.dpy = native.display;
        info.window = static_cast<unsigned long>(reinterpret_cast<uintptr_t>(native.window));
        VK_CHECK_RET(create(r.instance, &info, nullptr, &r.surface), "vkCreateXlibSurfaceKHR", false);
#endif
        return true;
    }

    // Either an SDL window or a host-owned native one (native != nullptr).
    static bool CreateInstance(Renderer& r, SDL_Window* window, const NativeRenderSurface* native)
    {
        std::vector<const char*> extensions;
        if (native)
        {
            extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#if defined(_WIN32)
            extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#else
            extensions.push_back("VK_KHR_xlib_surface");
#endif
        }
        else
        {
            Uint32 sdlExtensionCount = 0;
            char const* const* sdlExtensions = SDL_Vulkan_GetInstanceExtensions(&sdlExtensionCount);
            if (!sdlExtensions && sdlExtensionCount > 0)
            {
                EngineLogf("SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError());
                return false;
            }
            extensions.assign(sdlExtensions, sdlExtensions + sdlExtensionCount);
        }

#ifndef NDEBUG
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
#endif

        VkApplicationInfo appInfo = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
        appInfo.pApplicationName = "Application";
        appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.pEngineName = "KES";
        appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.apiVersion = VK_API_VERSION_1_1;

        VkInstanceCreateInfo instanceInfo = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
        instanceInfo.pApplicationInfo = &appInfo;
        instanceInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
        instanceInfo.ppEnabledExtensionNames = extensions.data();

#ifndef NDEBUG
        const char* validationLayer = "VK_LAYER_KHRONOS_validation";
        uint32_t layerCount = 0;
        vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
        std::vector<VkLayerProperties> layers(layerCount);
        vkEnumerateInstanceLayerProperties(&layerCount, layers.data());
        bool haveValidation = false;
        for (const VkLayerProperties& layer : layers)
        {
            if (std::strcmp(layer.layerName, validationLayer) == 0)
            {
                haveValidation = true;
                break;
            }
        }
        if (haveValidation)
        {
            instanceInfo.enabledLayerCount = 1;
            instanceInfo.ppEnabledLayerNames = &validationLayer;
        }
#endif

        VK_CHECK_RET(vkCreateInstance(&instanceInfo, nullptr, &r.instance), "vkCreateInstance", false);

#ifndef NDEBUG
        if (haveValidation)
        {
            auto createDebugUtils = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(r.instance, "vkCreateDebugUtilsMessengerEXT"));
            if (createDebugUtils)
            {
                VkDebugUtilsMessengerCreateInfoEXT dbgInfo = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
                dbgInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
                dbgInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
                dbgInfo.pfnUserCallback = DebugMessengerCallback;
                createDebugUtils(r.instance, &dbgInfo, nullptr, &r.debugMessenger);
            }
        }
#endif

        if (native)
            return CreateNativeSurface(r, *native);
        if (!SDL_Vulkan_CreateSurface(window, r.instance, nullptr, &r.surface))
        {
            EngineLogf("SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
            return false;
        }

        return true;
    }

    struct PhysicalDeviceCandidate
    {
        VkPhysicalDevice device = VK_NULL_HANDLE;
        uint32_t graphicsFamily = UINT32_MAX;
        uint32_t presentFamily = UINT32_MAX;
        bool discrete = false;
    };

    static bool QueryQueueFamilies(VkPhysicalDevice device, VkSurfaceKHR surface, uint32_t& outGraphics, uint32_t& outPresent)
    {
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());

        outGraphics = UINT32_MAX;
        outPresent = UINT32_MAX;

        for (uint32_t i = 0; i < count; ++i)
        {
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && outGraphics == UINT32_MAX)
                outGraphics = i;

            VkBool32 presentSupport = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presentSupport);
            if (presentSupport && outPresent == UINT32_MAX)
                outPresent = i;

            if (outGraphics != UINT32_MAX && outPresent != UINT32_MAX && outGraphics == outPresent)
                break;
        }

        // Prefer a combined graphics+present queue but fall back to separate ones.
        if (outPresent == UINT32_MAX)
        {
            for (uint32_t i = 0; i < count; ++i)
            {
                VkBool32 presentSupport = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface, &presentSupport);
                if (presentSupport)
                {
                    outPresent = i;
                    break;
                }
            }
        }

        return outGraphics != UINT32_MAX && outPresent != UINT32_MAX;
    }

    static bool DeviceSupportsSwapchain(VkPhysicalDevice device)
    {
        uint32_t extCount = 0;
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> exts(extCount);
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, exts.data());

        for (const VkExtensionProperties& ext : exts)
        {
            if (std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
                return true;
        }
        return false;
    }

    static bool SelectPhysicalDevice(Renderer& r)
    {
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(r.instance, &count, nullptr);
        if (count == 0)
        {
            EngineLogf("No Vulkan-capable physical devices found");
            return false;
        }

        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(r.instance, &count, devices.data());

        PhysicalDeviceCandidate best;

        for (VkPhysicalDevice device : devices)
        {
            if (!DeviceSupportsSwapchain(device))
                continue;

            uint32_t formatCount = 0;
            vkGetPhysicalDeviceSurfaceFormatsKHR(device, r.surface, &formatCount, nullptr);
            uint32_t presentModeCount = 0;
            vkGetPhysicalDeviceSurfacePresentModesKHR(device, r.surface, &presentModeCount, nullptr);
            if (formatCount == 0 || presentModeCount == 0)
                continue;

            uint32_t graphicsFamily = UINT32_MAX, presentFamily = UINT32_MAX;
            if (!QueryQueueFamilies(device, r.surface, graphicsFamily, presentFamily))
                continue;

            VkPhysicalDeviceProperties props = {};
            vkGetPhysicalDeviceProperties(device, &props);

            const bool discrete = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            if (best.device == VK_NULL_HANDLE || (discrete && !best.discrete))
            {
                best.device = device;
                best.graphicsFamily = graphicsFamily;
                best.presentFamily = presentFamily;
                best.discrete = discrete;
            }
        }

        if (best.device == VK_NULL_HANDLE)
        {
            EngineLogf("No suitable Vulkan physical device found");
            return false;
        }

        r.physicalDevice = best.device;
        r.graphicsQueueFamily = best.graphicsFamily;
        r.presentQueueFamily = best.presentFamily;
        vkGetPhysicalDeviceProperties(r.physicalDevice, &r.physicalDeviceProperties);
        return true;
    }

    static bool CreateLogicalDevice(Renderer& r)
    {
        std::vector<VkDeviceQueueCreateInfo> queueInfos;
        const float priority = 1.0f;

        VkDeviceQueueCreateInfo graphicsQueueInfo = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
        graphicsQueueInfo.queueFamilyIndex = r.graphicsQueueFamily;
        graphicsQueueInfo.queueCount = 1;
        graphicsQueueInfo.pQueuePriorities = &priority;
        queueInfos.push_back(graphicsQueueInfo);

        if (r.presentQueueFamily != r.graphicsQueueFamily)
        {
            VkDeviceQueueCreateInfo presentQueueInfo = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
            presentQueueInfo.queueFamilyIndex = r.presentQueueFamily;
            presentQueueInfo.queueCount = 1;
            presentQueueInfo.pQueuePriorities = &priority;
            queueInfos.push_back(presentQueueInfo);
        }

        VkPhysicalDeviceFeatures supported = {};
        vkGetPhysicalDeviceFeatures(r.physicalDevice, &supported);
        VkPhysicalDeviceFeatures features = {};
        features.fillModeNonSolid = supported.fillModeNonSolid; // wireframe rasterizer variants (F1 debug toggle)
        features.samplerAnisotropy = supported.samplerAnisotropy;
        features.depthBiasClamp = supported.depthBiasClamp;
        features.textureCompressionBC = supported.textureCompressionBC;
        r.bcSupported = supported.textureCompressionBC == VK_TRUE;
        if (!r.bcSupported)
            EngineLogf("Vulkan: no BC texture support, compressed textures are decoded to RGBA8 at load.");
        r.depthBiasClampSupported = supported.depthBiasClamp == VK_TRUE;
        r.anisotropySupported = supported.samplerAnisotropy == VK_TRUE;

        const char* deviceExtensions[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

        VkDeviceCreateInfo deviceInfo = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        deviceInfo.queueCreateInfoCount = static_cast<uint32_t>(queueInfos.size());
        deviceInfo.pQueueCreateInfos = queueInfos.data();
        deviceInfo.pEnabledFeatures = &features;
        deviceInfo.enabledExtensionCount = 1;
        deviceInfo.ppEnabledExtensionNames = deviceExtensions;

        VK_CHECK_RET(vkCreateDevice(r.physicalDevice, &deviceInfo, nullptr, &r.device), "vkCreateDevice", false);

        vkGetDeviceQueue(r.device, r.graphicsQueueFamily, 0, &r.graphicsQueue);
        vkGetDeviceQueue(r.device, r.presentQueueFamily, 0, &r.presentQueue);

        VmaAllocatorCreateInfo allocatorInfo = {};
        allocatorInfo.instance = r.instance;
        allocatorInfo.physicalDevice = r.physicalDevice;
        allocatorInfo.device = r.device;
        allocatorInfo.vulkanApiVersion = r.physicalDeviceProperties.apiVersion >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
        VK_CHECK_RET(vmaCreateAllocator(&allocatorInfo, &r.allocator), "vmaCreateAllocator", false);
        return true;
    }

    static VkSurfaceFormatKHR ChooseSurfaceFormat(Renderer& r)
    {
        uint32_t count = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(r.physicalDevice, r.surface, &count, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(count);
        vkGetPhysicalDeviceSurfaceFormatsKHR(r.physicalDevice, r.surface, &count, formats.data());

        // UNORM: the tonemap encodes sRGB itself, and the UI blends in display space.
        for (const VkSurfaceFormatKHR& format : formats)
        {
            if (format.format == VK_FORMAT_B8G8R8A8_UNORM && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                return format;
        }
        for (const VkSurfaceFormatKHR& format : formats)
        {
            if (format.format == VK_FORMAT_R8G8B8A8_UNORM && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                return format;
        }
        return formats[0];
    }

    static VkPresentModeKHR ChoosePresentMode(Renderer& r)
    {
        // FIFO is always available and is vsync. Without vsync prefer IMMEDIATE
        // (lowest latency, may tear), then MAILBOX (uncapped, no tearing).
        if (r.vsync)
            return VK_PRESENT_MODE_FIFO_KHR;

        uint32_t count = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(r.physicalDevice, r.surface, &count, nullptr);
        std::vector<VkPresentModeKHR> modes(count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(r.physicalDevice, r.surface, &count, modes.data());

        for (VkPresentModeKHR preferred : { VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR })
        {
            if (std::find(modes.begin(), modes.end(), preferred) != modes.end())
                return preferred;
        }
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    static VkExtent2D ChooseSwapExtent(const VkSurfaceCapabilitiesKHR& caps, int windowWidth, int windowHeight)
    {
        if (caps.currentExtent.width != UINT32_MAX)
            return caps.currentExtent;

        VkExtent2D extent = { static_cast<uint32_t>(windowWidth), static_cast<uint32_t>(windowHeight) };
        extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        return extent;
    }

    static void DestroySwapchainObjects(Renderer& r)
    {
        for (VkSemaphore semaphore : r.renderFinishedSemaphores)
            vkDestroySemaphore(r.device, semaphore, nullptr);
        r.renderFinishedSemaphores.clear();

        for (VkFramebuffer fb : r.backbufferFramebuffers)
            vkDestroyFramebuffer(r.device, fb, nullptr);
        r.backbufferFramebuffers.clear();

        for (VkImageView view : r.swapchainImageViews)
            vkDestroyImageView(r.device, view, nullptr);
        r.swapchainImageViews.clear();
        r.swapchainImages.clear();

        if (r.swapchain)
        {
            vkDestroySwapchainKHR(r.device, r.swapchain, nullptr);
            r.swapchain = VK_NULL_HANDLE;
        }
    }

    static bool CreateSwapchain(Renderer& r)
    {
        VkSurfaceCapabilitiesKHR caps = {};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(r.physicalDevice, r.surface, &caps);

        const VkSurfaceFormatKHR surfaceFormat = ChooseSurfaceFormat(r);
        const VkPresentModeKHR presentMode = ChoosePresentMode(r);
        const VkExtent2D extent = ChooseSwapExtent(caps, r.windowWidth, r.windowHeight);

        if (extent.width == 0 || extent.height == 0)
            return false; // window minimized; caller should retry later

        uint32_t imageCount = caps.minImageCount + 1;
        if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount)
            imageCount = caps.maxImageCount;

        VkSwapchainCreateInfoKHR swapInfo = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
        swapInfo.surface = r.surface;
        swapInfo.minImageCount = imageCount;
        swapInfo.imageFormat = surfaceFormat.format;
        swapInfo.imageColorSpace = surfaceFormat.colorSpace;
        swapInfo.imageExtent = extent;
        swapInfo.imageArrayLayers = 1;
        swapInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        r.swapchainCanCopy = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        if (r.swapchainCanCopy)
            swapInfo.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // frame capture

        const uint32_t queueFamilyIndices[] = { r.graphicsQueueFamily, r.presentQueueFamily };
        if (r.graphicsQueueFamily != r.presentQueueFamily)
        {
            swapInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
            swapInfo.queueFamilyIndexCount = 2;
            swapInfo.pQueueFamilyIndices = queueFamilyIndices;
        }
        else
        {
            swapInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        }

        swapInfo.preTransform = caps.currentTransform;
        swapInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        swapInfo.presentMode = presentMode;
        swapInfo.clipped = VK_TRUE;
        swapInfo.oldSwapchain = VK_NULL_HANDLE;

        VK_CHECK_RET(vkCreateSwapchainKHR(r.device, &swapInfo, nullptr, &r.swapchain), "vkCreateSwapchainKHR", false);

        r.swapchainFormat = surfaceFormat.format;
        r.swapchainExtent = extent;

        uint32_t actualImageCount = 0;
        vkGetSwapchainImagesKHR(r.device, r.swapchain, &actualImageCount, nullptr);
        r.swapchainImages.resize(actualImageCount);
        vkGetSwapchainImagesKHR(r.device, r.swapchain, &actualImageCount, r.swapchainImages.data());

        r.swapchainImageViews.resize(actualImageCount);
        for (uint32_t i = 0; i < actualImageCount; ++i)
        {
            r.swapchainImageViews[i] = CreateImageView(r, r.swapchainImages[i], r.swapchainFormat, VK_IMAGE_ASPECT_COLOR_BIT);
            if (!r.swapchainImageViews[i])
                return false;
        }

        // One "render finished" semaphore per swapchain image: the presentation
        // engine may still hold the semaphore of an image until that image is
        // acquired again, so a single shared semaphore is not safe to reuse.
        r.renderFinishedSemaphores.resize(actualImageCount, VK_NULL_HANDLE);
        VkSemaphoreCreateInfo semaphoreInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        for (uint32_t i = 0; i < actualImageCount; ++i)
            VK_CHECK_RET(vkCreateSemaphore(r.device, &semaphoreInfo, nullptr, &r.renderFinishedSemaphores[i]), "vkCreateSemaphore (renderFinished)", false);

        return true;
    }

    // Formats and render passes

    static bool ChooseDepthFormats(Renderer& r)
    {
        const VkFormat candidates[] = { VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D32_SFLOAT };
        for (VkFormat format : candidates)
        {
            VkFormatProperties props = {};
            vkGetPhysicalDeviceFormatProperties(r.physicalDevice, format, &props);
            if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
            {
                r.depthFormat = format;
                break;
            }
        }
        if (!r.depthFormat)
        {
            EngineLogf("No suitable depth/stencil format found");
            return false;
        }

        // Shadow maps: depth attachment + sampled, preferably with linear (PCF) filtering.
        const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        for (bool requireLinear : { true, false })
        {
            for (VkFormat format : { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM })
            {
                VkFormatProperties props = {};
                vkGetPhysicalDeviceFormatProperties(r.physicalDevice, format, &props);
                const bool linear = (props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
                if ((props.optimalTilingFeatures & needed) == needed && (linear || !requireLinear))
                {
                    r.shadowFormat = format;
                    r.shadowLinearFilter = linear;
                    return true;
                }
            }
        }
        EngineLogf("No sampleable depth format for shadow maps found");
        return false;
    }

    static VkSampleCountFlagBits ChooseMsaaSamples(Renderer& r, int requested)
    {
        const VkSampleCountFlags supported = r.physicalDeviceProperties.limits.framebufferColorSampleCounts &
            r.physicalDeviceProperties.limits.framebufferDepthSampleCounts;
        for (int samples = std::clamp(requested, 1, 8); samples > 1; samples /= 2)
        {
            if (supported & static_cast<VkSampleCountFlags>(samples))
                return static_cast<VkSampleCountFlagBits>(samples);
        }
        return VK_SAMPLE_COUNT_1_BIT;
    }

    // HDR color (+ depth); with MSAA the color resolves into a single-sample
    // attachment that the tonemap samples.
    enum class ScenePassKind { Whole, Opaque, Resume };

    static bool CreateSceneRenderPass(Renderer& r, ScenePassKind kind, VkRenderPass& out)
    {
        const bool msaa = r.msaaSamples != VK_SAMPLE_COUNT_1_BIT;
        const bool storeAll = kind == ScenePassKind::Opaque;
        const bool resume = kind == ScenePassKind::Resume;
        VkAttachmentDescription attachments[3] = {};

        attachments[0].format = kSceneColorFormat;
        attachments[0].samples = r.msaaSamples;
        attachments[0].loadOp = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = msaa && !storeAll ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = !resume ? VK_IMAGE_LAYOUT_UNDEFINED
            : msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        attachments[0].finalLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        attachments[1].format = r.depthFormat;
        attachments[1].samples = r.msaaSamples;
        attachments[1].loadOp = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[1].storeOp = storeAll ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].stencilLoadOp = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[1].stencilStoreOp = storeAll ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].initialLayout = resume ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        attachments[2].format = kSceneColorFormat;
        attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[2].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference colorRef = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkAttachmentReference depthRef = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
        VkAttachmentReference resolveRef = { 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };

        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pResolveAttachments = msaa ? &resolveRef : nullptr;
        subpass.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency dependencies[2] = {};
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        // Previous frame's tonemap / bloom / histogram reads of the color target
        // (WAR) and its depth writes (WAW): with several frames in flight, frames
        // overlap on the GPU.
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo passInfo = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        passInfo.attachmentCount = msaa ? 3u : 2u;
        passInfo.pAttachments = attachments;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = 2;
        passInfo.pDependencies = dependencies;

        // Must match in all three scene passes or Vulkan treats them as incompatible.
        dependencies[0].srcStageMask |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        dependencies[0].srcAccessMask |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[0].dstAccessMask |= VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

        VK_CHECK_RET(vkCreateRenderPass(r.device, &passInfo, nullptr, &out), "vkCreateRenderPass (scene)", false);
        return true;
    }

    static bool CreateSceneRenderPasses(Renderer& r)
    {
        return CreateSceneRenderPass(r, ScenePassKind::Whole, r.sceneRenderPass) &&
            CreateSceneRenderPass(r, ScenePassKind::Opaque, r.sceneOpaqueRenderPass) &&
            CreateSceneRenderPass(r, ScenePassKind::Resume, r.sceneResumeRenderPass);
    }

    static void DestroySceneRenderPasses(Renderer& r)
    {
        for (VkRenderPass* pass : { &r.sceneRenderPass, &r.sceneOpaqueRenderPass, &r.sceneResumeRenderPass })
        {
            if (*pass)
                vkDestroyRenderPass(r.device, *pass, nullptr);
            *pass = VK_NULL_HANDLE;
        }
    }

    // Depth only. Shadow images live in DEPTH_STENCIL_READ_ONLY_OPTIMAL between
    // passes, so layers not rendered this frame stay valid for sampling.
    static bool CreateShadowRenderPass(Renderer& r)
    {
        VkAttachmentDescription depth = {};
        depth.format = r.shadowFormat;
        depth.samples = VK_SAMPLE_COUNT_1_BIT;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

        VkAttachmentReference depthRef = { 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency dependencies[2] = {};
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo passInfo = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        passInfo.attachmentCount = 1;
        passInfo.pAttachments = &depth;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = 2;
        passInfo.pDependencies = dependencies;
        VK_CHECK_RET(vkCreateRenderPass(r.device, &passInfo, nullptr, &r.shadowRenderPass), "vkCreateRenderPass (shadow)", false);

        // Local shadow atlas: tiles keep their contents across frames and are
        // cleared one by one, so the pass loads.
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        VK_CHECK_RET(vkCreateRenderPass(r.device, &passInfo, nullptr, &r.shadowAtlasRenderPass), "vkCreateRenderPass (shadow atlas)", false);
        return true;
    }

    static bool CreateBackbufferRenderPass(Renderer& r)
    {
        VkAttachmentDescription colorAttachment = {};
        colorAttachment.format = r.swapchainFormat;
        colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
        colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentReference colorRef = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };

        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;

        VkSubpassDependency dependency = {};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.srcAccessMask = 0;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo passInfo = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        passInfo.attachmentCount = 1;
        passInfo.pAttachments = &colorAttachment;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = 1;
        passInfo.pDependencies = &dependency;

        VK_CHECK_RET(vkCreateRenderPass(r.device, &passInfo, nullptr, &r.backbufferRenderPass), "vkCreateRenderPass (backbuffer)", false);
        return true;
    }

    // Samplers

    static void DestroyTextureSamplers(Renderer& r)
    {
        for (auto& [flags, sampler] : r.textureSamplers)
            vkDestroySampler(r.device, sampler, nullptr);
        r.textureSamplers.clear();
    }

    static bool CreateMaterialSampler(Renderer& r)
    {
        if (r.materialSampler)
        {
            vkDestroySampler(r.device, r.materialSampler, nullptr);
            r.materialSampler = VK_NULL_HANDLE;
        }
        DestroyTextureSamplers(r);
        const float anisotropy = std::min(static_cast<float>(std::clamp(r.options.anisotropy, 1, 16)),
            r.physicalDeviceProperties.limits.maxSamplerAnisotropy);
        VkSamplerCreateInfo info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.anisotropyEnable = (r.anisotropySupported && anisotropy > 1.0f) ? VK_TRUE : VK_FALSE;
        info.maxAnisotropy = info.anisotropyEnable ? anisotropy : 1.0f;
        info.maxLod = VK_LOD_CLAMP_NONE;
        VK_CHECK_RET(vkCreateSampler(r.device, &info, nullptr, &r.materialSampler), "vkCreateSampler (material)", false);
        return true;
    }

    static VkSampler GetTextureSampler(Renderer& r, uint32_t flags)
    {
        flags = TextureSamplerFlags(flags);
        if (flags == 0)
            return r.materialSampler;
        auto it = r.textureSamplers.find(flags);
        if (it != r.textureSamplers.end())
            return it->second;

        auto address = [](bool clamp, bool mirror)
        {
            return clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : mirror ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        };
        const bool point = (flags & TextureFileFlag_PointFiltered) != 0;
        const float anisotropy = std::min(static_cast<float>(std::clamp(r.options.anisotropy, 1, 16)),
            r.physicalDeviceProperties.limits.maxSamplerAnisotropy);
        VkSamplerCreateInfo info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        info.magFilter = point ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.minFilter = point ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        info.mipmapMode = point || (flags & TextureFileFlag_NoMipFilter) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU = address(flags & TextureFileFlag_ClampU, flags & TextureFileFlag_MirrorU);
        info.addressModeV = address(flags & TextureFileFlag_ClampV, flags & TextureFileFlag_MirrorV);
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.anisotropyEnable = !(flags & TextureFileFlag_NoAnisotropy) && r.anisotropySupported && anisotropy > 1.0f ? VK_TRUE : VK_FALSE;
        info.maxAnisotropy = info.anisotropyEnable ? anisotropy : 1.0f;
        info.maxLod = VK_LOD_CLAMP_NONE;
        VkSampler sampler = VK_NULL_HANDLE;
        if (vkCreateSampler(r.device, &info, nullptr, &sampler) != VK_SUCCESS)
        {
            EngineLogf("vkCreateSampler (texture flags 0x%X) failed", flags);
            return r.materialSampler;
        }
        return r.textureSamplers.emplace(flags, sampler).first->second;
    }

    static bool CreateSamplers(Renderer& r)
    {
        if (!CreateMaterialSampler(r))
            return false;

        // Environment, tonemap and UI: bilinear, clamped.
        VkSamplerCreateInfo info = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxLod = VK_LOD_CLAMP_NONE;
        VK_CHECK_RET(vkCreateSampler(r.device, &info, nullptr, &r.linearSampler), "vkCreateSampler (linear)", false);

        // PCF: depth comparison, outside the map counts as lit.
        VkSamplerCreateInfo shadow = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        shadow.magFilter = r.shadowLinearFilter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        shadow.minFilter = shadow.magFilter;
        shadow.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        shadow.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        shadow.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        shadow.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        shadow.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        shadow.compareEnable = VK_TRUE;
        shadow.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        shadow.maxLod = 0.0f;
        VK_CHECK_RET(vkCreateSampler(r.device, &shadow, nullptr, &r.shadowSampler), "vkCreateSampler (shadow)", false);
        return true;
    }

    // Descriptor / pipeline layouts

    static bool CreateDescriptorSetLayouts(Renderer& r)
    {
        // set 0 for mesh pipelines: SceneCB (fixed), ModelCB (dynamic), MaterialCB (dynamic),
        // cluster lights, cluster grid, decals
        VkDescriptorSetLayoutBinding bindings[6] = {};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT; // particle.slang reads uSkinInfo
        bindings[2].binding = 2;
        bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        bindings[2].descriptorCount = 1;
        bindings[2].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo uboLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        for (uint32_t i = 3; i < 6; ++i)
        {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        uboLayoutInfo.bindingCount = 6;
        uboLayoutInfo.pBindings = bindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &uboLayoutInfo, nullptr, &r.uboSetLayout), "vkCreateDescriptorSetLayout (ubo)", false);

        // set 1: material textures. The sampler is written per set (not
        // immutable), so changing anisotropy only rewrites the sets.
        VkDescriptorSetLayoutBinding materialBindings[render::kMaterialTextureCount] = {};
        for (uint32_t i = 0; i < render::kMaterialTextureCount; ++i)
        {
            materialBindings[i].binding = i;
            materialBindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            materialBindings[i].descriptorCount = 1;
            materialBindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo materialLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        materialLayoutInfo.bindingCount = render::kMaterialTextureCount;
        materialLayoutInfo.pBindings = materialBindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &materialLayoutInfo, nullptr, &r.materialSetLayout), "vkCreateDescriptorSetLayout (material)", false);

        // set 2: environment cube, cascade + local shadow arrays, linear + compare samplers.
        VkDescriptorSetLayoutBinding globalBindings[12] = {};
        for (uint32_t i = 0; i < 3; ++i)
        {
            globalBindings[i].binding = i;
            globalBindings[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            globalBindings[i].descriptorCount = 1;
            globalBindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        globalBindings[3].binding = 3;
        globalBindings[3].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        globalBindings[3].descriptorCount = 1;
        globalBindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        globalBindings[3].pImmutableSamplers = &r.linearSampler;
        globalBindings[4].binding = 4;
        globalBindings[4].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        globalBindings[4].descriptorCount = 1;
        globalBindings[4].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        globalBindings[4].pImmutableSamplers = &r.shadowSampler;
        globalBindings[5] = globalBindings[0];
        globalBindings[5].binding = 5; // screen-space lighting
        globalBindings[6] = globalBindings[0];
        globalBindings[6].binding = 6; // screen-space reflections
        for (uint32_t i = 7; i < 10; ++i)
        {
            globalBindings[i] = globalBindings[0];
            globalBindings[i].binding = i; // decal atlases
        }
        globalBindings[10] = globalBindings[0];
        globalBindings[10].binding = 10;
        globalBindings[11] = globalBindings[0];
        globalBindings[11].binding = 11;
        VkDescriptorSetLayoutCreateInfo globalLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        globalLayoutInfo.bindingCount = 12;
        globalLayoutInfo.pBindings = globalBindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &globalLayoutInfo, nullptr, &r.globalSetLayout), "vkCreateDescriptorSetLayout (global)", false);

        // Screen-space pass inputs: three images (depth, normal or raw input,
        // history color) and the linear sampler.
        VkDescriptorSetLayoutBinding sslBindings[4] = { globalBindings[0], globalBindings[0], globalBindings[0], globalBindings[3] };
        sslBindings[1].binding = 1;
        sslBindings[2].binding = 2;
        sslBindings[3].binding = 3;
        sslBindings[3].pImmutableSamplers = &r.linearSampler;
        VkDescriptorSetLayoutCreateInfo sslLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        sslLayoutInfo.bindingCount = 4;
        sslLayoutInfo.pBindings = sslBindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &sslLayoutInfo, nullptr, &r.sslSetLayout), "vkCreateDescriptorSetLayout (ssl)", false);

        // Tonemap and UI: one combined image sampler, linear immutable sampler.
        VkDescriptorSetLayoutBinding texBinding = {};
        texBinding.binding = 0;
        texBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        texBinding.descriptorCount = 1;
        texBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        texBinding.pImmutableSamplers = &r.linearSampler;
        VkDescriptorSetLayoutCreateInfo texLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        texLayoutInfo.bindingCount = 1;
        texLayoutInfo.pBindings = &texBinding;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &texLayoutInfo, nullptr, &r.texSetLayout), "vkCreateDescriptorSetLayout (tex)", false);
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &texLayoutInfo, nullptr, &r.uiTexSetLayout), "vkCreateDescriptorSetLayout (ui tex)", false);

        // Debug draw: the depth prepass as a plain sampled image (read with Load).
        VkDescriptorSetLayoutBinding debugBinding = {};
        debugBinding.binding = 0;
        debugBinding.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        debugBinding.descriptorCount = 1;
        debugBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo debugLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        debugLayoutInfo.bindingCount = 1;
        debugLayoutInfo.pBindings = &debugBinding;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &debugLayoutInfo, nullptr, &r.debugSetLayout), "vkCreateDescriptorSetLayout (debug)", false);

        // Tonemap: scene color, bloom (linear immutable samplers), exposure state.
        VkDescriptorSetLayoutBinding tonemapBindings[3] = { texBinding, texBinding, {} };
        tonemapBindings[1].binding = 1;
        tonemapBindings[2].binding = 2;
        tonemapBindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        tonemapBindings[2].descriptorCount = 1;
        tonemapBindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo tonemapLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        tonemapLayoutInfo.bindingCount = 3;
        tonemapLayoutInfo.pBindings = tonemapBindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &tonemapLayoutInfo, nullptr, &r.tonemapSetLayout), "vkCreateDescriptorSetLayout (tonemap)", false);

        // Eye adaptation: scene color, histogram, state (bindings of exposure_*.slang).
        VkDescriptorSetLayoutBinding exposureBindings[3] = {};
        for (uint32_t i = 0; i < 3; ++i)
        {
            exposureBindings[i].binding = i;
            exposureBindings[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            exposureBindings[i].descriptorCount = 1;
            exposureBindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo exposureLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        exposureLayoutInfo.bindingCount = 3;
        exposureLayoutInfo.pBindings = exposureBindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &exposureLayoutInfo, nullptr, &r.exposureSetLayout), "vkCreateDescriptorSetLayout (exposure)", false);

        // set 0 for the sky pipeline: SkyCB, sky cube (the environment cube when there is none).
        VkDescriptorSetLayoutBinding skyBindings[2] = {};
        skyBindings[0].binding = 0;
        skyBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        skyBindings[0].descriptorCount = 1;
        skyBindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        skyBindings[1] = texBinding;
        skyBindings[1].binding = 1;
        VkDescriptorSetLayoutCreateInfo skyLayoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        skyLayoutInfo.bindingCount = 2;
        skyLayoutInfo.pBindings = skyBindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &skyLayoutInfo, nullptr, &r.skySetLayout), "vkCreateDescriptorSetLayout (sky)", false);

        return true;
    }

    static bool CreatePipelineLayouts(Renderer& r)
    {
        VkDescriptorSetLayout meshSets[3] = { r.uboSetLayout, r.materialSetLayout, r.globalSetLayout };
        VkPipelineLayoutCreateInfo meshLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        meshLayoutInfo.setLayoutCount = 3;
        meshLayoutInfo.pSetLayouts = meshSets;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &meshLayoutInfo, nullptr, &r.meshPipelineLayout), "vkCreatePipelineLayout (mesh)", false);

        VkDescriptorSetLayout sslSets[2] = { r.uboSetLayout, r.sslSetLayout };
        VkPipelineLayoutCreateInfo sslLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        sslLayoutInfo.setLayoutCount = 2;
        sslLayoutInfo.pSetLayouts = sslSets;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &sslLayoutInfo, nullptr, &r.sslPipelineLayout), "vkCreatePipelineLayout (ssl)", false);

        VkPipelineLayoutCreateInfo skyLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        skyLayoutInfo.setLayoutCount = 1;
        skyLayoutInfo.pSetLayouts = &r.skySetLayout;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &skyLayoutInfo, nullptr, &r.skyPipelineLayout), "vkCreatePipelineLayout (sky)", false);

        VkPushConstantRange tonemapPush = {};
        tonemapPush.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        tonemapPush.size = sizeof(render::TonemapCBData);
        VkPipelineLayoutCreateInfo tonemapLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        tonemapLayoutInfo.setLayoutCount = 1;
        tonemapLayoutInfo.pSetLayouts = &r.tonemapSetLayout;
        tonemapLayoutInfo.pushConstantRangeCount = 1;
        tonemapLayoutInfo.pPushConstantRanges = &tonemapPush;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &tonemapLayoutInfo, nullptr, &r.tonemapPipelineLayout), "vkCreatePipelineLayout (tonemap)", false);

        VkPushConstantRange blitPush = {};
        blitPush.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        blitPush.size = sizeof(render::BlitCBData);
        VkPipelineLayoutCreateInfo blitLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        blitLayoutInfo.setLayoutCount = 1;
        blitLayoutInfo.pSetLayouts = &r.texSetLayout;
        blitLayoutInfo.pushConstantRangeCount = 1;
        blitLayoutInfo.pPushConstantRanges = &blitPush;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &blitLayoutInfo, nullptr, &r.blitPipelineLayout), "vkCreatePipelineLayout (blit)", false);

        VkPushConstantRange exposurePush = {};
        exposurePush.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        exposurePush.size = sizeof(render::ExposureCBData);
        VkPipelineLayoutCreateInfo exposureLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        exposureLayoutInfo.setLayoutCount = 1;
        exposureLayoutInfo.pSetLayouts = &r.exposureSetLayout;
        exposureLayoutInfo.pushConstantRangeCount = 1;
        exposureLayoutInfo.pPushConstantRanges = &exposurePush;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &exposureLayoutInfo, nullptr, &r.exposurePipelineLayout), "vkCreatePipelineLayout (exposure)", false);

        VkPushConstantRange uiPushRange = {};
        uiPushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        uiPushRange.size = sizeof(float) * 4; // ui.slang UiConstants
        VkPipelineLayoutCreateInfo uiLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        uiLayoutInfo.setLayoutCount = 1;
        uiLayoutInfo.pSetLayouts = &r.uiTexSetLayout;
        uiLayoutInfo.pushConstantRangeCount = 1;
        uiLayoutInfo.pPushConstantRanges = &uiPushRange;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &uiLayoutInfo, nullptr, &r.uiPipelineLayout), "vkCreatePipelineLayout (ui)", false);

        VkPushConstantRange debugPushRange = {};
        debugPushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        debugPushRange.size = sizeof(render::DebugDrawCBData);
        VkPipelineLayoutCreateInfo debugPipelineLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        debugPipelineLayoutInfo.setLayoutCount = 1;
        debugPipelineLayoutInfo.pSetLayouts = &r.debugSetLayout;
        debugPipelineLayoutInfo.pushConstantRangeCount = 1;
        debugPipelineLayoutInfo.pPushConstantRanges = &debugPushRange;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &debugPipelineLayoutInfo, nullptr, &r.debugPipelineLayout), "vkCreatePipelineLayout (debug)", false);

        return true;
    }

    static bool CreateDescriptorPool(Renderer& r)
    {
        // Material sets (5 images each) are allocated per unique texture set, UI
        // sets per UI texture, the rest a few per frame in flight.
        VkDescriptorPoolSize poolSizes[7] = {};
        poolSizes[0] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8 };
        poolSizes[1] = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 8 };
        poolSizes[2] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16384 };
        poolSizes[3] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 96 };
        poolSizes[4] = { VK_DESCRIPTOR_TYPE_SAMPLER, 16 };
        poolSizes[5] = { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8 }; // CMAA2
        poolSizes[6] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32 + 3 * kMaxFramesInFlight }; // CMAA2, eye adaptation, tonemap, clusters, decals

        VkDescriptorPoolCreateInfo poolInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        poolInfo.maxSets = 4096 + 32;
        poolInfo.poolSizeCount = static_cast<uint32_t>(std::size(poolSizes));
        poolInfo.pPoolSizes = poolSizes;

        VK_CHECK_RET(vkCreateDescriptorPool(r.device, &poolInfo, nullptr, &r.descriptorPool), "vkCreateDescriptorPool", false);
        return true;
    }

    static VkDescriptorSet AllocateDescriptorSet(Renderer& r, VkDescriptorSetLayout layout)
    {
        VkDescriptorSetAllocateInfo allocInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        allocInfo.descriptorPool = r.descriptorPool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &layout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(r.device, &allocInfo, &set) != VK_SUCCESS)
        {
            EngineLogf("vkAllocateDescriptorSets failed");
            return VK_NULL_HANDLE;
        }
        return set;
    }

    // One combined image sampler at binding 0 (tonemap / UI layouts, linear immutable sampler).
    static VkDescriptorSet AllocateTextureDescriptorSet(Renderer& r, VkImageView view, VkDescriptorSetLayout layout)
    {
        VkDescriptorSet set = AllocateDescriptorSet(r, layout);
        if (!set)
            return VK_NULL_HANDLE;

        VkDescriptorImageInfo imageInfo = {};
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = view;
        imageInfo.sampler = r.linearSampler; // ignored (immutable sampler), set for clarity

        VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        write.dstSet = set;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(r.device, 1, &write, 0, nullptr);
        return set;
    }

    static bool CreateUboDescriptorSets(Renderer& r)
    {
        for (FrameResources& frame : r.frames)
        {
            frame.uboDescriptorSet = AllocateDescriptorSet(r, r.uboSetLayout);
            frame.skyDescriptorSet = AllocateDescriptorSet(r, r.skySetLayout);
            if (!frame.uboDescriptorSet || !frame.skyDescriptorSet)
                return false;
        }
        r.globalDescriptorSet = AllocateDescriptorSet(r, r.globalSetLayout);
        r.globalNoSslDescriptorSet = AllocateDescriptorSet(r, r.globalSetLayout);
        return r.globalDescriptorSet != VK_NULL_HANDLE && r.globalNoSslDescriptorSet != VK_NULL_HANDLE;
    }

    static void UpdateSceneAndSkyDescriptorBindings(Renderer& r, const FrameResources& frame)
    {
        VkDescriptorBufferInfo sceneInfo = { frame.sceneCB, 0, sizeof(render::SceneCBData) };
        VkDescriptorBufferInfo skyInfo = { frame.skyCB, 0, sizeof(render::SkyCBData) };

        VkWriteDescriptorSet writes[2] = {};
        writes[0] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        writes[0].dstSet = frame.uboDescriptorSet;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[0].pBufferInfo = &sceneInfo;

        writes[1] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        writes[1].dstSet = frame.skyDescriptorSet;
        writes[1].dstBinding = 0;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[1].pBufferInfo = &skyInfo;

        vkUpdateDescriptorSets(r.device, 2, writes, 0, nullptr);
    }

    // Updates just the ModelCB or MaterialCB dynamic-buffer binding on the frame's
    // uboDescriptorSet, at creation and when a ring buffer is replaced.
    static void UpdateDynamicRingDescriptorBinding(Renderer& r, VkDescriptorSet set, uint32_t binding, const GPUDynamicRingBuffer& ring)
    {
        VkDescriptorBufferInfo info = { ring.buffer, 0, ring.rangeSize };

        VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        write.dstSet = set;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        write.pBufferInfo = &info;

        vkUpdateDescriptorSets(r.device, 1, &write, 0, nullptr);
    }

    // Points set 2 at the current environment and shadow images. Only called
    // while no frame using the set can be in flight (after vkDeviceWaitIdle).
    static void UpdateGlobalDescriptorSet(Renderer& r)
    {
        const GPUShadowArray& cascades = r.cascadeShadows.arrayView ? r.cascadeShadows : r.dummyShadows;
        const GPUShadowArray& locals = r.localShadows.arrayView ? r.localShadows : r.dummyShadows;
        VkDescriptorImageInfo images[6] = {};
        images[0] = { VK_NULL_HANDLE, r.environmentMap.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        images[1] = { VK_NULL_HANDLE, cascades.arrayView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
        images[2] = { VK_NULL_HANDLE, locals.arrayView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
        images[3] = { VK_NULL_HANDLE, r.ssl.view ? r.ssl.view : r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        images[4] = { VK_NULL_HANDLE, r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        images[5] = { VK_NULL_HANDLE, r.ssrColor.view ? r.ssrColor.view : r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkDescriptorImageInfo decalImages[render::DecalAtlas_Count] = {};
        for (int i = 0; i < render::DecalAtlas_Count; ++i)
            decalImages[i] = { VK_NULL_HANDLE, r.decalAtlas[i].view ? r.decalAtlas[i].view : r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        // Prepass depth only in the set used on frames that ran the prepass.
        const VkDescriptorImageInfo refractionImages[3] = {
            { VK_NULL_HANDLE, r.refractionColor.view ? r.refractionColor.view : r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, r.prepassDepth.view ? r.prepassDepth.view : r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        };
        VkWriteDescriptorSet writes[20] = {};
        uint32_t count = 0;
        for (VkDescriptorSet set : { r.globalDescriptorSet, r.globalNoSslDescriptorSet })
        {
            const bool withSsl = set == r.globalDescriptorSet;
            for (uint32_t i = 0; i < 2; ++i)
            {
                VkWriteDescriptorSet& write = writes[count++];
                write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                write.dstSet = set;
                write.dstBinding = 10 + i;
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                write.pImageInfo = i == 0 ? &refractionImages[0] : withSsl ? &refractionImages[1] : &refractionImages[2];
            }
            for (uint32_t i = 0; i < 5; ++i)
            {
                VkWriteDescriptorSet& write = writes[count++];
                write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                write.dstSet = set;
                write.dstBinding = i < 3 ? i : i + 2u;
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                if (i < 3)
                    write.pImageInfo = &images[i];
                else if (i == 3)
                    write.pImageInfo = withSsl ? &images[3] : &images[4];
                else
                    write.pImageInfo = withSsl ? &images[5] : &images[4];
            }
            VkWriteDescriptorSet& write = writes[count++];
            write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            write.dstSet = set;
            write.dstBinding = 7;
            write.descriptorCount = render::DecalAtlas_Count;
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = decalImages;
        }
        vkUpdateDescriptorSets(r.device, count, writes, 0, nullptr);
        r.globalSetDirty = false;
    }

    // Dynamic uniform ring buffers (ModelCB / MaterialCB per-draw data). Each draw
    // takes only the aligned bytes it writes; the end of the buffer keeps a whole
    // struct free so the descriptor range stays inside it at any offset.
    static constexpr VkDeviceSize kInitialDynamicRingSize = 1024 * 1024;

    static bool CreateDynamicRingBuffer(Renderer& r, GPUDynamicRingBuffer& ring, VkDeviceSize rangeSize, VkDeviceSize size)
    {
        const VkDeviceSize alignment = r.physicalDeviceProperties.limits.minUniformBufferOffsetAlignment;
        ring.rangeSize = rangeSize;
        ring.alignment = alignment == 0 ? 1 : alignment;
        ring.size = size;
        ring.cursor = 0;

        if (!CreateBuffer(r, size, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                ring.buffer, ring.memory, reinterpret_cast<void**>(&ring.mapped)))
            return false;
        return true;
    }

    static void DestroyDynamicRingBuffer(Renderer& r, GPUDynamicRingBuffer& ring)
    {
        DestroyBuffer(r, ring.buffer, ring.memory);
        ring.mapped = nullptr;
        ring.size = 0;
        ring.cursor = 0;
    }

    // Only valid before the frame binds `set`: replacing the buffer of a bound set
    // would invalidate the command buffer. The frame's fence has been waited, so
    // the GPU no longer uses this frame's ring.
    static bool EnsureDynamicRingCapacity(Renderer& r, GPUDynamicRingBuffer& ring, VkDeviceSize requiredBytes, VkDescriptorSet set, uint32_t binding)
    {
        const VkDeviceSize needed = requiredBytes + ring.rangeSize;
        if (needed <= ring.size)
            return true;

        VkDeviceSize newSize = std::max(ring.size, kInitialDynamicRingSize);
        while (newSize < needed)
            newSize *= 2;

        const VkDeviceSize rangeSize = ring.rangeSize;
        DestroyDynamicRingBuffer(r, ring);
        if (!CreateDynamicRingBuffer(r, ring, rangeSize, newSize))
            return false;
        UpdateDynamicRingDescriptorBinding(r, set, binding, ring);
        return true;
    }

    // Takes `bytes` from the ring, which EnsureDynamicRingCapacity sized for the
    // frame. Returns the offset for the writes and the dynamic descriptor offset.
    static VkDeviceSize AcquireDynamicSlot(GPUDynamicRingBuffer& ring, VkDeviceSize bytes)
    {
        const VkDeviceSize offset = ring.cursor;
        ring.cursor += AlignUp(bytes, ring.alignment);
        return offset;
    }

    // Render targets

    static void DestroyPostAATargets(Renderer& r)
    {
        for (VkDescriptorSet* set : { &r.presentDescriptorSet, &r.cmaa2DescriptorSet })
        {
            if (*set)
            {
                vkFreeDescriptorSets(r.device, r.descriptorPool, 1, set);
                *set = VK_NULL_HANDLE;
            }
        }
        if (r.ldrFramebuffer)
        {
            vkDestroyFramebuffer(r.device, r.ldrFramebuffer, nullptr);
            r.ldrFramebuffer = VK_NULL_HANDLE;
        }
        DestroyGPUTexture(r, r.ldrColor);
        DestroyGPUTexture(r, r.cmaa2Edges);
        DestroyGPUTexture(r, r.cmaa2Heads);
        for (int i = 0; i < Renderer::kCmaa2BufferCount; ++i)
            DestroyBuffer(r, r.cmaa2Buffers[i], r.cmaa2BufferMemory[i]);
        r.postAA = PostAntiAliasing::Off;
    }

    static bool CreateColorImage(Renderer& r, uint32_t width, uint32_t height, VkFormat format, VkImageUsageFlags usage, GPUTexture& out)
    {
        ImageDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = format;
        desc.usage = usage;
        if (!CreateImage(r, desc, out.image, out.memory))
            return false;
        out.view = CreateImageView(r, out.image, format, VK_IMAGE_ASPECT_COLOR_BIT);
        return out.view != VK_NULL_HANDLE;
    }

    static bool CreateCmaa2Targets(Renderer& r, uint32_t width, uint32_t height)
    {
        // An edges group covers 28x28 pixels (14x14 quads inside a one quad border).
        // The edge and list head images cover every group, so the edges pass never
        // writes out of bounds.
        r.cmaa2GroupsX = (width + 27) / 28;
        r.cmaa2GroupsY = (height + 27) / 28;
        const uint32_t quadsX = r.cmaa2GroupsX * 14;
        const uint32_t quadsY = r.cmaa2GroupsY * 14;
        if (!CreateColorImage(r, quadsX, quadsY * 2, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_STORAGE_BIT, r.cmaa2Edges) ||
            !CreateColorImage(r, quadsX, quadsY, VK_FORMAT_R32_UINT, VK_IMAGE_USAGE_STORAGE_BIT, r.cmaa2Heads))
            return false;

        // Sizes from Intel's reference integration; the shaders drop what does not fit.
        const VkDeviceSize pixels = static_cast<VkDeviceSize>(width) * height;
        const VkDeviceSize sizes[Renderer::kCmaa2BufferCount] = {
            std::max<VkDeviceSize>(pixels / 4, 1) * sizeof(uint32_t), // shape candidates
            std::max<VkDeviceSize>((pixels + 3) / 6, 1) * sizeof(uint32_t), // blend locations
            std::max<VkDeviceSize>(pixels / 2, 1) * sizeof(uint32_t) * 2, // blend items (uint2)
            16 * sizeof(uint32_t), // control counters
            4 * sizeof(uint32_t)
        }; // indirect dispatch args
        for (int i = 0; i < Renderer::kCmaa2BufferCount; ++i)
        {
            VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            if (i == 3)
                usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            if (i == 4)
                usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
            if (!CreateBuffer(r, sizes[i], usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, r.cmaa2Buffers[i], r.cmaa2BufferMemory[i]))
                return false;
        }

        r.cmaa2DescriptorSet = AllocateDescriptorSet(r, r.cmaa2SetLayout);
        if (!r.cmaa2DescriptorSet)
            return false;

        // Bindings match the [[vk::binding]]s in cmaa2.slang.
        const VkDescriptorImageInfo images[4] = {
            { VK_NULL_HANDLE, r.ldrColor.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, r.cmaa2Edges.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, r.cmaa2Heads.view, VK_IMAGE_LAYOUT_GENERAL },
            { VK_NULL_HANDLE, r.ldrColor.view, VK_IMAGE_LAYOUT_GENERAL }
        };
        const uint32_t imageBindings[4] = { 0, 1, 5, 8 };
        const VkDescriptorType imageTypes[4] = { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE };
        VkDescriptorBufferInfo buffers[Renderer::kCmaa2BufferCount] = {};
        const uint32_t bufferBindings[Renderer::kCmaa2BufferCount] = { 2, 3, 4, 6, 7 };

        VkWriteDescriptorSet writes[4 + Renderer::kCmaa2BufferCount] = {};
        for (int i = 0; i < 4; ++i)
        {
            writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            writes[i].dstSet = r.cmaa2DescriptorSet;
            writes[i].dstBinding = imageBindings[i];
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = imageTypes[i];
            writes[i].pImageInfo = &images[i];
        }
        for (int i = 0; i < Renderer::kCmaa2BufferCount; ++i)
        {
            buffers[i] = { r.cmaa2Buffers[i], 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet& write = writes[4 + i];
            write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            write.dstSet = r.cmaa2DescriptorSet;
            write.dstBinding = bufferBindings[i];
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.pBufferInfo = &buffers[i];
        }
        vkUpdateDescriptorSets(r.device, static_cast<uint32_t>(std::size(writes)), writes, 0, nullptr);
        r.cmaa2NeedsInit = true;
        return true;
    }

    // Non-fatal: on failure post AA stays off.
    static void CreatePostAATargets(Renderer& r)
    {
        const PostAntiAliasing mode = r.options.postAntiAliasing;
        if (mode == PostAntiAliasing::Off || mode == PostAntiAliasing::TAA || !r.postAAAvailable || r.ldrFramebuffer)
            return;

        const uint32_t width = static_cast<uint32_t>(std::max(r.renderWidth, 1));
        const uint32_t height = static_cast<uint32_t>(std::max(r.renderHeight, 1));
        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (mode == PostAntiAliasing::CMAA2)
            usage |= VK_IMAGE_USAGE_STORAGE_BIT;

        bool ok = CreateColorImage(r, width, height, kLdrColorFormat, usage, r.ldrColor);
        if (ok)
        {
            VkFramebufferCreateInfo fbInfo = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
            fbInfo.renderPass = r.ldrRenderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &r.ldrColor.view;
            fbInfo.width = width;
            fbInfo.height = height;
            fbInfo.layers = 1;
            ok = vkCreateFramebuffer(r.device, &fbInfo, nullptr, &r.ldrFramebuffer) == VK_SUCCESS;
        }
        if (ok)
        {
            r.presentDescriptorSet = AllocateTextureDescriptorSet(r, r.ldrColor.view, r.texSetLayout);
            ok = r.presentDescriptorSet != VK_NULL_HANDLE;
        }
        if (ok && mode == PostAntiAliasing::CMAA2)
            ok = CreateCmaa2Targets(r, width, height);

        if (!ok)
        {
            EngineLog("Creating the post anti-aliasing targets failed; post AA is off.");
            DestroyPostAATargets(r);
            return;
        }
        r.postAA = mode;
    }

    static void FreeDescriptorSet(Renderer& r, VkDescriptorSet& set)
    {
        if (set)
        {
            vkFreeDescriptorSets(r.device, r.descriptorPool, 1, &set);
            set = VK_NULL_HANDLE;
        }
    }

    static void DestroyBloomTargets(Renderer& r)
    {
        for (int i = 0; i < render::kBloomMaxLevels; ++i)
        {
            FreeDescriptorSet(r, r.bloomDescriptorSets[i]);
            if (r.bloomFramebuffers[i])
            {
                vkDestroyFramebuffer(r.device, r.bloomFramebuffers[i], nullptr);
                r.bloomFramebuffers[i] = VK_NULL_HANDLE;
            }
            DestroyGPUTexture(r, r.bloomLevels[i]);
        }
        r.bloomLevelCount = 0;
        r.bloomThisFrame = false;
    }

    // Tonemap binding 1: bloom level 0, or the scene color when there is no bloom.
    static void WriteTonemapBloomBinding(Renderer& r, VkDescriptorSet set, VkImageView view)
    {
        VkDescriptorImageInfo imageInfo = { r.linearSampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        write.dstSet = set;
        write.dstBinding = 1;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(r.device, 1, &write, 0, nullptr);
    }

    // Non-fatal: on failure bloom stays off. Needs the device idle (rewrites the tonemap set).
    static void CreateBloomTargets(Renderer& r)
    {
        if (!r.options.bloom || !r.bloomAvailable || r.bloomLevelCount > 0 || !r.tonemapDescriptorSet)
            return;
        const int count = render::ComputeBloomLevels(r.renderWidth, r.renderHeight, r.bloomSizes);
        bool ok = count > 0;
        for (int i = 0; ok && i < count; ++i)
        {
            const uint32_t width = static_cast<uint32_t>(r.bloomSizes[i][0]);
            const uint32_t height = static_cast<uint32_t>(r.bloomSizes[i][1]);
            ok = CreateColorImage(r, width, height, kSceneColorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                r.bloomLevels[i]);
            if (ok)
            {
                VkFramebufferCreateInfo fbInfo = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
                fbInfo.renderPass = r.bloomRenderPass;
                fbInfo.attachmentCount = 1;
                fbInfo.pAttachments = &r.bloomLevels[i].view;
                fbInfo.width = width;
                fbInfo.height = height;
                fbInfo.layers = 1;
                ok = vkCreateFramebuffer(r.device, &fbInfo, nullptr, &r.bloomFramebuffers[i]) == VK_SUCCESS;
            }
            if (ok)
            {
                r.bloomDescriptorSets[i] = AllocateTextureDescriptorSet(r, r.bloomLevels[i].view, r.texSetLayout);
                ok = r.bloomDescriptorSets[i] != VK_NULL_HANDLE;
            }
        }
        if (!ok)
        {
            if (count > 0)
                EngineLog("Creating the bloom targets failed; bloom is off.");
            DestroyBloomTargets(r);
            return;
        }
        r.bloomLevelCount = count;
        WriteTonemapBloomBinding(r, r.tonemapDescriptorSet, r.bloomLevels[0].view);
    }

    static VkDescriptorSet AllocateTonemapDescriptorSet(Renderer& r)
    {
        VkDescriptorSet set = AllocateDescriptorSet(r, r.tonemapSetLayout);
        if (!set)
            return VK_NULL_HANDLE;
        const VkDescriptorImageInfo images[2] = {
            { r.linearSampler, r.sceneColorView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { r.linearSampler, r.sceneColorView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }
        };
        const VkDescriptorBufferInfo state = { r.exposureStateBuffer, 0, VK_WHOLE_SIZE };
        VkWriteDescriptorSet writes[3] = {};
        for (uint32_t i = 0; i < 3; ++i)
        {
            writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            if (i < 2)
                writes[i].pImageInfo = &images[i];
            else
                writes[i].pBufferInfo = &state;
        }
        vkUpdateDescriptorSets(r.device, 3, writes, 0, nullptr);
        return set;
    }

    static VkDescriptorSet AllocateExposureDescriptorSet(Renderer& r)
    {
        VkDescriptorSet set = AllocateDescriptorSet(r, r.exposureSetLayout);
        if (!set)
            return VK_NULL_HANDLE;
        const VkDescriptorImageInfo scene = { VK_NULL_HANDLE, r.sceneColorView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        const VkDescriptorBufferInfo buffers[2] = { { r.histogramBuffer, 0, VK_WHOLE_SIZE }, { r.exposureStateBuffer, 0, VK_WHOLE_SIZE } };
        VkWriteDescriptorSet writes[3] = {};
        for (uint32_t i = 0; i < 3; ++i)
        {
            writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = i == 0 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            if (i == 0)
                writes[i].pImageInfo = &scene;
            else
                writes[i].pBufferInfo = &buffers[i - 1];
        }
        vkUpdateDescriptorSets(r.device, 3, writes, 0, nullptr);
        return set;
    }

    static void DestroyScreenSpaceTargets(Renderer& r)
    {
        FreeDescriptorSet(r, r.sslDescriptorSet);
        FreeDescriptorSet(r, r.debugDepthDescriptorSet);
        FreeDescriptorSet(r, r.sslBlurDescriptorSet);
        FreeDescriptorSet(r, r.ssrDescriptorSet);
        FreeDescriptorSet(r, r.dofDescriptorSet);
        FreeDescriptorSet(r, r.taaDescriptorSet);
        r.historyInitialized = false;
        r.taaHistoryInitialized = false;
        r.taaHistoryValid = false;
        r.historyValid = false;
        for (VkFramebuffer* fb : { &r.prepassFramebuffer, &r.sslRawFramebuffer, &r.sslFramebuffer, &r.ssrFramebuffer, &r.dofFramebuffer })
        {
            if (*fb)
            {
                vkDestroyFramebuffer(r.device, *fb, nullptr);
                *fb = VK_NULL_HANDLE;
            }
        }
        const bool had = r.ssl.view != VK_NULL_HANDLE;
        for (GPUTexture* texture : { &r.prepassNormal, &r.prepassDepth, &r.sslRaw, &r.ssl, &r.ssrColor, &r.historyColor, &r.taaHistory })
            DestroyGPUTexture(r, *texture);
        if (had)
            r.globalSetDirty = true;
    }

    static VkDescriptorSet AllocateSslDescriptorSet(Renderer& r, VkImageView first, VkImageView second, VkImageView third = VK_NULL_HANDLE)
    {
        VkDescriptorSet set = AllocateDescriptorSet(r, r.sslSetLayout);
        if (!set)
            return VK_NULL_HANDLE;
        const VkDescriptorImageInfo images[3] = {
            { VK_NULL_HANDLE, first, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, second, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
            { VK_NULL_HANDLE, third ? third : r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }
        };
        VkWriteDescriptorSet writes[3] = {};
        for (uint32_t i = 0; i < 3; ++i)
        {
            writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            writes[i].dstSet = set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            writes[i].pImageInfo = &images[i];
        }
        vkUpdateDescriptorSets(r.device, 3, writes, 0, nullptr);
        return set;
    }

    static bool CreateFramebuffer(Renderer& r, VkRenderPass pass, const VkImageView* views, uint32_t count, uint32_t width, uint32_t height,
        VkFramebuffer& out)
    {
        VkFramebufferCreateInfo fbInfo = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fbInfo.renderPass = pass;
        fbInfo.attachmentCount = count;
        fbInfo.pAttachments = views;
        fbInfo.width = width;
        fbInfo.height = height;
        fbInfo.layers = 1;
        return vkCreateFramebuffer(r.device, &fbInfo, nullptr, &out) == VK_SUCCESS;
    }

    // Non-fatal: on failure AO and contact shadows stay off. The global sets
    // pick the new image up before the next frame (globalSetDirty).
    static void CreateScreenSpaceTargets(Renderer& r)
    {
        if (!r.screenSpaceAvailable || r.ssl.view || !r.whiteTexture.view ||
            (!r.options.ambientOcclusion && !r.options.contactShadows && !r.options.screenSpaceReflections && !r.options.depthOfField &&
                !r.options.motionBlur && r.options.postAntiAliasing != PostAntiAliasing::TAA && !r.options.depthPrepass))
            return;
        const uint32_t width = static_cast<uint32_t>(std::max(r.renderWidth, 1));
        const uint32_t height = static_cast<uint32_t>(std::max(r.renderHeight, 1));
        const VkImageUsageFlags colorUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        bool ok = CreateColorImage(r, width, height, kPrepassNormalFormat, colorUsage, r.prepassNormal) &&
            CreateColorImage(r, width, height, kScreenLightingFormat, colorUsage, r.sslRaw) &&
            CreateColorImage(r, width, height, kScreenLightingFormat, colorUsage, r.ssl);
        if (ok)
        {
            ImageDesc depth;
            depth.width = width;
            depth.height = height;
            depth.format = kPrepassDepthFormat;
            depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ok = CreateImage(r, depth, r.prepassDepth.image, r.prepassDepth.memory);
            if (ok)
            {
                r.prepassDepth.view = CreateImageView(r, r.prepassDepth.image, kPrepassDepthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
                ok = r.prepassDepth.view != VK_NULL_HANDLE;
            }
        }
        if (ok)
        {
            const VkImageView prepassViews[2] = { r.prepassNormal.view, r.prepassDepth.view };
            ok = CreateFramebuffer(r, r.prepassRenderPass, prepassViews, 2, width, height, r.prepassFramebuffer) &&
                CreateFramebuffer(r, r.sslRenderPass, &r.sslRaw.view, 1, width, height, r.sslRawFramebuffer) &&
                CreateFramebuffer(r, r.sslRenderPass, &r.ssl.view, 1, width, height, r.sslFramebuffer);
        }
        if (ok)
        {
            r.sslDescriptorSet = AllocateSslDescriptorSet(r, r.prepassDepth.view, r.prepassNormal.view);
            if (r.debugSetLayout)
                r.debugDepthDescriptorSet = AllocateSampledImageDescriptorSet(r, r.prepassDepth.view, r.debugSetLayout);
            r.sslBlurDescriptorSet = AllocateSslDescriptorSet(r, r.prepassDepth.view, r.sslRaw.view);
            ok = r.sslDescriptorSet && r.sslBlurDescriptorSet;
        }
        const bool reflections = r.options.screenSpaceReflections && r.ssrPipeline;
        const bool dof = r.options.depthOfField && r.dofPipeline;
        const bool taa = r.options.postAntiAliasing == PostAntiAliasing::TAA && r.taaPipeline;
        const bool motionBlur = r.options.motionBlur && r.motionBlurPipeline;
        const bool sceneColorPasses = dof || taa || motionBlur;
        if (ok && (reflections || sceneColorPasses))
            ok = CreateColorImage(r, width, height, kSceneColorFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                r.historyColor);
        if (ok && reflections)
        {
            ok = CreateColorImage(r, width, height, kSceneColorFormat, colorUsage, r.ssrColor) &&
                CreateFramebuffer(r, r.ssrRenderPass, &r.ssrColor.view, 1, width, height, r.ssrFramebuffer);
            if (ok)
            {
                r.ssrDescriptorSet = AllocateSslDescriptorSet(r, r.prepassDepth.view, r.prepassNormal.view, r.historyColor.view);
                ok = r.ssrDescriptorSet != VK_NULL_HANDLE;
            }
        }
        if (ok && sceneColorPasses)
        {
            ok = CreateFramebuffer(r, r.ssrRenderPass, &r.sceneColorView, 1, width, height, r.dofFramebuffer);
            if (ok)
            {
                r.dofDescriptorSet = AllocateSslDescriptorSet(r, r.prepassDepth.view, r.prepassNormal.view, r.historyColor.view);
                ok = r.dofDescriptorSet != VK_NULL_HANDLE;
            }
        }
        if (ok && taa)
        {
            ok = CreateColorImage(r, width, height, kSceneColorFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                r.taaHistory);
            if (ok)
            {
                r.taaDescriptorSet = AllocateSslDescriptorSet(r, r.prepassDepth.view, r.taaHistory.view, r.historyColor.view);
                ok = r.taaDescriptorSet != VK_NULL_HANDLE;
            }
        }
        if (!ok)
        {
            EngineLog("Creating the screen-space targets failed; AO, contact shadows, reflections and depth of field are off.");
            DestroyScreenSpaceTargets(r);
            return;
        }
        r.globalSetDirty = true;
    }

    static void DestroySceneTargets(Renderer& r)
    {
        DestroyScreenSpaceTargets(r);
        DestroyPostAATargets(r);
        DestroyBloomTargets(r);
        DestroyGPUTexture(r, r.refractionColor);
        FreeDescriptorSet(r, r.tonemapDescriptorSet);
        FreeDescriptorSet(r, r.tonemapNoBloomDescriptorSet);
        FreeDescriptorSet(r, r.sceneColorDescriptorSet);
        FreeDescriptorSet(r, r.exposureDescriptorSet);
        if (r.sceneFramebuffer)
        {
            vkDestroyFramebuffer(r.device, r.sceneFramebuffer, nullptr);
            r.sceneFramebuffer = VK_NULL_HANDLE;
        }
        const struct
        {
            VkImageView* view;
            VkImage* image;
            VmaAllocation* memory;
        } targets[] = {
            { &r.sceneColorView, &r.sceneColorImage, &r.sceneColorMemory },
            { &r.sceneColorMSView, &r.sceneColorMSImage, &r.sceneColorMSMemory },
            { &r.depthView, &r.depthImage, &r.depthMemory }
        };
        for (const auto& target : targets)
        {
            if (*target.view)
            {
                vkDestroyImageView(r.device, *target.view, nullptr);
                *target.view = VK_NULL_HANDLE;
            }
            DestroyImage(r, *target.image, *target.memory);
        }
    }

    static bool CreateSceneTargets(Renderer& r)
    {
        const bool msaa = r.msaaSamples != VK_SAMPLE_COUNT_1_BIT;
        ImageDesc color;
        color.width = static_cast<uint32_t>(std::max(r.renderWidth, 1));
        color.height = static_cast<uint32_t>(std::max(r.renderHeight, 1));
        color.format = kSceneColorFormat;
        color.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (!CreateImage(r, color, r.sceneColorImage, r.sceneColorMemory))
            return false;
        r.sceneColorView = CreateImageView(r, r.sceneColorImage, kSceneColorFormat, VK_IMAGE_ASPECT_COLOR_BIT);

        if (msaa)
        {
            ImageDesc ms = color;
            ms.samples = r.msaaSamples;
            ms.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            if (!CreateImage(r, ms, r.sceneColorMSImage, r.sceneColorMSMemory))
                return false;
            r.sceneColorMSView = CreateImageView(r, r.sceneColorMSImage, kSceneColorFormat, VK_IMAGE_ASPECT_COLOR_BIT);
        }

        ImageDesc depth = color;
        depth.format = r.depthFormat;
        depth.samples = r.msaaSamples;
        depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if (!CreateImage(r, depth, r.depthImage, r.depthMemory))
            return false;
        VkImageAspectFlags depthAspect = VK_IMAGE_ASPECT_DEPTH_BIT;
        if (r.depthFormat == VK_FORMAT_D24_UNORM_S8_UINT || r.depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT)
            depthAspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
        r.depthView = CreateImageView(r, r.depthImage, r.depthFormat, depthAspect);
        if (!r.sceneColorView || !r.depthView || (msaa && !r.sceneColorMSView))
            return false;

        VkImageView attachments[3] = { msaa ? r.sceneColorMSView : r.sceneColorView, r.depthView, r.sceneColorView };
        VkFramebufferCreateInfo fbInfo = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fbInfo.renderPass = r.sceneRenderPass;
        fbInfo.attachmentCount = msaa ? 3u : 2u;
        fbInfo.pAttachments = attachments;
        fbInfo.width = color.width;
        fbInfo.height = color.height;
        fbInfo.layers = 1;
        VK_CHECK_RET(vkCreateFramebuffer(r.device, &fbInfo, nullptr, &r.sceneFramebuffer), "vkCreateFramebuffer (scene)", false);

        r.sceneColorDescriptorSet = AllocateTextureDescriptorSet(r, r.sceneColorView, r.texSetLayout);
        r.tonemapDescriptorSet = AllocateTonemapDescriptorSet(r);
        r.tonemapNoBloomDescriptorSet = AllocateTonemapDescriptorSet(r);
        r.exposureDescriptorSet = AllocateExposureDescriptorSet(r);
        if (!r.sceneColorDescriptorSet || !r.tonemapDescriptorSet || !r.tonemapNoBloomDescriptorSet || !r.exposureDescriptorSet)
            return false;
        if (!CreateColorImage(r, color.width, color.height, kSceneColorFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                r.refractionColor))
            return false;
        r.refractionInitialized = false;
        r.globalSetDirty = true;
        CreatePostAATargets(r);
        CreateBloomTargets(r);
        CreateScreenSpaceTargets(r);
        return true;
    }

    static void DestroyRenderTargets(Renderer& r)
    {
        DestroySceneTargets(r);
        DestroySwapchainObjects(r);
    }

    // Creates the swapchain and, when they are missing, the scene targets.
    static bool CreateRenderTargets(Renderer& r)
    {
        if (!CreateSwapchain(r))
            return false;
        if (!r.backbufferRenderPass && !CreateBackbufferRenderPass(r))
            return false;
        if (!r.sceneFramebuffer)
        {
            DestroySceneTargets(r);
            if (!CreateSceneTargets(r))
                return false;
        }

        // Backbuffer framebuffers, one per swap chain image.
        r.backbufferFramebuffers.resize(r.swapchainImageViews.size());
        for (size_t i = 0; i < r.swapchainImageViews.size(); ++i)
        {
            VkFramebufferCreateInfo fbInfo = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
            fbInfo.renderPass = r.backbufferRenderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &r.swapchainImageViews[i];
            fbInfo.width = r.swapchainExtent.width;
            fbInfo.height = r.swapchainExtent.height;
            fbInfo.layers = 1;
            VK_CHECK_RET(vkCreateFramebuffer(r.device, &fbInfo, nullptr, &r.backbufferFramebuffers[i]), "vkCreateFramebuffer (backbuffer)", false);
        }
        return true;
    }

    // Shadow maps

    static void DestroyShadowArray(Renderer& r, GPUShadowArray& shadows)
    {
        for (VkFramebuffer framebuffer : shadows.framebuffers)
            vkDestroyFramebuffer(r.device, framebuffer, nullptr);
        shadows.framebuffers.clear();
        for (VkImageView view : shadows.layerViews)
            vkDestroyImageView(r.device, view, nullptr);
        shadows.layerViews.clear();
        if (shadows.arrayView)
        {
            vkDestroyImageView(r.device, shadows.arrayView, nullptr);
            shadows.arrayView = VK_NULL_HANDLE;
        }
        DestroyImage(r, shadows.image, shadows.memory);
        shadows.resolution = 0;
        shadows.layers = 0;
    }

    static bool CreateShadowArray(Renderer& r, GPUShadowArray& shadows, int layers, int resolution, bool renderable)
    {
        DestroyShadowArray(r, shadows);
        if (layers <= 0 || resolution <= 0)
            return true;

        ImageDesc desc;
        desc.width = desc.height = static_cast<uint32_t>(resolution);
        desc.layers = static_cast<uint32_t>(layers);
        desc.format = r.shadowFormat;
        desc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (!CreateImage(r, desc, shadows.image, shadows.memory))
            return false;

        // Every layer starts in the layout the passes and the sampler expect.
        VkCommandBuffer cmd = BeginSingleTimeCommands(r);
        if (!cmd)
            return false;
        TransitionImageLayout(cmd, shadows.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
            VK_IMAGE_ASPECT_DEPTH_BIT, 1, desc.layers);
        EndSingleTimeCommands(r, cmd);

        shadows.arrayView = CreateImageView(r, shadows.image, r.shadowFormat, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, desc.layers);
        if (!shadows.arrayView)
            return false;
        shadows.resolution = resolution;
        shadows.layers = layers;
        if (!renderable)
            return true;

        for (uint32_t layer = 0; layer < desc.layers; ++layer)
        {
            VkImageView view = CreateImageView(r, shadows.image, r.shadowFormat, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D, layer, 1);
            if (!view)
                return false;
            shadows.layerViews.push_back(view);

            VkFramebufferCreateInfo fbInfo = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
            fbInfo.renderPass = r.shadowRenderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &view;
            fbInfo.width = desc.width;
            fbInfo.height = desc.height;
            fbInfo.layers = 1;
            VkFramebuffer framebuffer = VK_NULL_HANDLE;
            VK_CHECK_RET(vkCreateFramebuffer(r.device, &fbInfo, nullptr, &framebuffer), "vkCreateFramebuffer (shadow)", false);
            shadows.framebuffers.push_back(framebuffer);
        }
        return true;
    }

    static bool CreateShadowTargets(Renderer& r)
    {
        const render::ShadowConfig config = render::GetShadowConfig(r.options.shadowQuality);
        render::InvalidateShadowCache(r.frame.shadowCache);
        const bool ok = CreateShadowArray(r, r.cascadeShadows, config.cascadeCount, config.cascadeResolution, true) &&
            CreateShadowArray(r, r.localShadows, config.atlasSize > 0 ? 1 : 0, config.atlasSize, true);
        r.globalSetDirty = true;
        if (!ok)
            EngineLog("Shadow map creation failed; shadows are off.");
        return ok;
    }

    // Mesh pipeline permutations

    enum MeshPipelineVariantBit : uint32_t
    {
        kVariantBit_Wireframe = 1u << 0,
        kVariantBit_DoubleSided = 1u << 1,
        kVariantBit_Transparent = 1u << 2,
        kVariantBit_DepthReadOnly = 1u << 3,
    };

    static void FillMeshVertexInput(VkVertexInputBindingDescription& binding, VkVertexInputAttributeDescription attrs[6])
    {
        // Matches RenderVertex: pos(vec3)+normal(vec3)+uv(vec2)+color(vec4)+boneIndices(uint16x4)+boneWeights(vec4)
        binding = {};
        binding.binding = 0;
        binding.stride = sizeof(RenderVertex);
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        attrs[0] = { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(RenderVertex, px) };
        attrs[1] = { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(RenderVertex, nx) };
        attrs[2] = { 2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(RenderVertex, u) };
        attrs[3] = { 3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(RenderVertex, r) };
        attrs[4] = { 4, 0, VK_FORMAT_R16G16B16A16_UINT, offsetof(RenderVertex, boneIndices) };
        attrs[5] = { 5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(RenderVertex, boneWeights) };
    }

    // Scene pipelines (variant bits) or, with shadowPipeline, the depth-only shadow
    // pipeline; with prepassPipeline, the depth + normal prepass.
    static VkPipeline CreateMeshPipeline(Renderer& r, const GPUShaderProgram& program, uint32_t variant, bool shadowPipeline,
        bool prepassPipeline = false)
    {
        const bool wireframe = (variant & kVariantBit_Wireframe) != 0;
        const bool doubleSided = (variant & kVariantBit_DoubleSided) != 0;
        const bool transparent = (variant & kVariantBit_Transparent) != 0;
        const bool depthReadOnly = (variant & kVariantBit_DepthReadOnly) != 0;

        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = program.vertexShader;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = program.pixelShader;
        stages[1].pName = "main";

        VkVertexInputBindingDescription binding;
        VkVertexInputAttributeDescription attrs[6];
        FillMeshVertexInput(binding, attrs);
        VkPipelineVertexInputStateCreateInfo vertexInput = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 6;
        vertexInput.pVertexAttributeDescriptions = attrs;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewportState = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterizer = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rasterizer.polygonMode = wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = (doubleSided || shadowPipeline) ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
        rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE; // matches D3D11's default (CCW culled as back-facing) under the negative-viewport-height flip
        rasterizer.lineWidth = 1.0f;
        if (shadowPipeline)
        {
            // Same bias as D3D11's shadow rasterizer state (float depth: units of 2^(e-23)).
            rasterizer.depthBiasEnable = VK_TRUE;
            rasterizer.depthBiasConstantFactor = r.shadowFormat == VK_FORMAT_D16_UNORM ? 2.0f : 1000.0f;
            rasterizer.depthBiasSlopeFactor = 2.0f;
            rasterizer.depthBiasClamp = r.depthBiasClampSupported ? 0.01f : 0.0f;
        }

        VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        multisample.rasterizationSamples = shadowPipeline || prepassPipeline ? VK_SAMPLE_COUNT_1_BIT : r.msaaSamples;

        VkPipelineDepthStencilStateCreateInfo depthStencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = depthReadOnly ? VK_FALSE : VK_TRUE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

        VkPipelineColorBlendAttachmentState blendAttachment = {};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (transparent)
        {
            blendAttachment.blendEnable = VK_TRUE;
            blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
            blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
        }

        VkPipelineColorBlendStateCreateInfo colorBlend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        colorBlend.attachmentCount = shadowPipeline ? 0u : 1u;
        colorBlend.pAttachments = &blendAttachment;

        const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates = dynamicStates;

        VkGraphicsPipelineCreateInfo pipelineInfo = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = r.meshPipelineLayout;
        pipelineInfo.renderPass = shadowPipeline ? r.shadowRenderPass : prepassPipeline ? r.prepassRenderPass : r.sceneRenderPass;
        pipelineInfo.subpass = 0;

        VkPipeline pipeline = VK_NULL_HANDLE;
        if (vkCreateGraphicsPipelines(r.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS)
        {
            EngineLogf("vkCreateGraphicsPipelines (mesh variant 0x%X%s) failed", variant, shadowPipeline ? ", shadow" : "");
            return VK_NULL_HANDLE;
        }
        return pipeline;
    }

    // Lazily builds (and caches) the pipeline for the requested state combination.
    static VkPipeline GetOrCreateMeshPipelineVariant(Renderer& r, GPUShaderProgram& program, bool wireframe, bool doubleSided, bool transparent)
    {
        uint32_t variant = 0;
        if (wireframe) variant |= kVariantBit_Wireframe;
        if (doubleSided) variant |= kVariantBit_DoubleSided;
        if (transparent) variant |= kVariantBit_Transparent | kVariantBit_DepthReadOnly;

        if (program.pipelines[variant] == VK_NULL_HANDLE && (program.failedVariants & (1u << variant)) == 0)
        {
            KES_ZONE(RENDER, "Create pipeline variant (cache miss)");
            program.pipelines[variant] = CreateMeshPipeline(r, program, variant, false);
            if (program.pipelines[variant] == VK_NULL_HANDLE)
                program.failedVariants |= 1u << variant;
        }
        return program.pipelines[variant];
    }

    // particle.slang: ParticleVertex input, depth test without writes, no culling, one pipeline per blend mode.
    static VkPipeline GetParticlePipeline(Renderer& r, ParticleBlend blend)
    {
        GPUShaderProgram& program = r.particleProgram;
        const uint32_t variant = static_cast<uint32_t>(blend);
        if (!program.vertexShader || program.pipelines[variant] || (program.failedVariants & (1u << variant)) != 0)
            return program.pipelines[variant];

        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = program.vertexShader;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = program.pixelShader;
        stages[1].pName = "main";

        VkVertexInputBindingDescription binding = { 0, sizeof(ParticleVertex), VK_VERTEX_INPUT_RATE_VERTEX };
        const VkVertexInputAttributeDescription attrs[4] = {
            { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleVertex, position) },
            { 1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ParticleVertex, uv) },
            { 2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ParticleVertex, color) },
            { 3, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleVertex, normal) },
        };
        VkPipelineVertexInputStateCreateInfo vertexInput = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 4;
        vertexInput.pVertexAttributeDescriptions = attrs;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewportState = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rasterizer = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
        rasterizer.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        multisample.rasterizationSamples = r.msaaSamples;
        VkPipelineDepthStencilStateCreateInfo depthStencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        depthStencil.depthTestEnable = VK_TRUE;
        depthStencil.depthWriteEnable = VK_FALSE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

        VkPipelineColorBlendAttachmentState blendAttachment = {};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blendAttachment.blendEnable = VK_TRUE;
        blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.srcColorBlendFactor = blend == ParticleBlend::Alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
        blendAttachment.dstColorBlendFactor = blend == ParticleBlend::Additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.srcAlphaBlendFactor = blend == ParticleBlend::Additive ? VK_BLEND_FACTOR_ZERO : VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = blend == ParticleBlend::Additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        VkPipelineColorBlendStateCreateInfo colorBlend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        colorBlend.attachmentCount = 1;
        colorBlend.pAttachments = &blendAttachment;

        const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates = dynamicStates;

        VkGraphicsPipelineCreateInfo pipelineInfo = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = r.meshPipelineLayout;
        pipelineInfo.renderPass = r.sceneRenderPass;

        if (vkCreateGraphicsPipelines(r.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &program.pipelines[variant]) != VK_SUCCESS)
        {
            EngineLogf("vkCreateGraphicsPipelines (particle blend %u) failed", variant);
            program.pipelines[variant] = VK_NULL_HANDLE;
            program.failedVariants |= 1u << variant;
        }
        return program.pipelines[variant];
    }

    static void DestroyProgramPipelines(Renderer& r, GPUShaderProgram& program)
    {
        for (VkPipeline& pipeline : program.pipelines)
        {
            if (pipeline) vkDestroyPipeline(r.device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
        program.failedVariants = 0;
    }

    static bool CreateShaderProgram(Renderer& r, const std::string& vsSource, const std::string& psSource, GPUShaderProgram& outProgram)
    {
        outProgram.vertexShader = CreateShaderModuleFromBinary(r, vsSource, ShaderStage::Vertex);
        outProgram.pixelShader = outProgram.vertexShader ? CreateShaderModuleFromBinary(r, psSource, ShaderStage::Pixel) : VK_NULL_HANDLE;
        if (!outProgram.pixelShader)
        {
            DestroyGPUShaderProgram(r, outProgram);
            return false;
        }
        return true;
    }

    static bool CreateMeshPrograms(Renderer& r)
    {
        if (!CreateShaderProgram(r, kEngineShaderMeshDefault, kEngineShaderMeshDefault, r.meshDefaultProgram) ||
            !CreateShaderProgram(r, kEngineShaderShadow, kEngineShaderShadow, r.shadowProgram))
            return false;
        // The common opaque variants up front so the first frame doesn't stall.
        for (bool doubleSided : { false, true })
        {
            if (!GetOrCreateMeshPipelineVariant(r, r.meshDefaultProgram, false, doubleSided, false))
                return false;
        }
        r.shadowProgram.pipelines[0] = CreateMeshPipeline(r, r.shadowProgram, 0, true);
        if (!CreateShaderProgram(r, kEngineShaderParticle, kEngineShaderParticle, r.particleProgram))
            EngineLog("Particle shader unavailable; particles are not drawn.");
        return r.shadowProgram.pipelines[0] != VK_NULL_HANDLE;
    }

    static GPUShaderProgram* GetOrCompileShaderProgram(Renderer& r, ShaderHandle handle, const AssetSystem& assets)
    {
        if (handle == 0)
            return nullptr;

        // A failed program is kept empty so it isn't retried on every draw.
        auto it = r.gpuShaders.find(handle);
        if (it != r.gpuShaders.end())
            return it->second.vertexShader ? &it->second : nullptr;

        KES_ZONE(RENDER, "Compile shader program (cache miss)");
        const ShaderData* shader = assets.GetShader(handle);
        if (!shader)
            return nullptr;

        // Stages a .shader asset doesn't provide fall back to the engine's template program.
        const std::string vs = shader->vertexShaderFile.empty() ? std::string(kEngineShaderMeshFallback) : shader->vertexShaderFile;
        const std::string ps = shader->pixelShaderFile.empty() ? std::string(kEngineShaderMeshFallback) : shader->pixelShaderFile;

        GPUShaderProgram program = {};
        if (!CreateShaderProgram(r, vs, ps, program))
        {
            EngineLogf("Failed to create shader program for \"%s\".", shader->name.c_str());
            r.gpuShaders.emplace(handle, GPUShaderProgram{});
            return nullptr;
        }

        auto inserted = r.gpuShaders.emplace(handle, program);
        return &inserted.first->second;
    }

    // Sky / tonemap pipelines (fixed, no vertex input, drawn via gl_VertexIndex)
    static VkPipeline CreateFullscreenTrianglePipeline(Renderer& r, VkShaderModule vs, VkShaderModule ps, VkPipelineLayout layout,
        VkRenderPass renderPass, bool hasDepthAttachment, VkSampleCountFlagBits samples, bool additive = false)
    {
        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = ps;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo vertexInput = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };

        VkPipelineInputAssemblyStateCreateInfo inputAssembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewportState = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterizer = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
        rasterizer.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        multisample.rasterizationSamples = samples;

        // The sky tests against the cleared depth without writing it.
        VkPipelineDepthStencilStateCreateInfo depthStencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        depthStencil.depthTestEnable = hasDepthAttachment ? VK_TRUE : VK_FALSE;
        depthStencil.depthWriteEnable = VK_FALSE;
        depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

        VkPipelineColorBlendAttachmentState blendAttachment = {};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blendAttachment.blendEnable = additive ? VK_TRUE : VK_FALSE;
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

        VkPipelineColorBlendStateCreateInfo colorBlend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        colorBlend.attachmentCount = 1;
        colorBlend.pAttachments = &blendAttachment;

        const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates = dynamicStates;

        VkGraphicsPipelineCreateInfo pipelineInfo = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = layout;
        pipelineInfo.renderPass = renderPass;
        pipelineInfo.subpass = 0;

        VkPipeline pipeline = VK_NULL_HANDLE;
        if (vkCreateGraphicsPipelines(r.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS)
        {
            EngineLogf("vkCreateGraphicsPipelines (fullscreen triangle) failed");
            return VK_NULL_HANDLE;
        }
        return pipeline;
    }

    static bool CreateSkyPipeline(Renderer& r)
    {
        if (!r.skyVS)
            r.skyVS = CreateShaderModuleFromBinary(r, kEngineShaderSky, ShaderStage::Vertex);
        if (!r.skyPS)
            r.skyPS = CreateShaderModuleFromBinary(r, kEngineShaderSky, ShaderStage::Pixel);
        if (!r.skyVS || !r.skyPS)
            return false;
        r.skyPipeline = CreateFullscreenTrianglePipeline(r, r.skyVS, r.skyPS, r.skyPipelineLayout, r.sceneRenderPass, true, r.msaaSamples);
        return r.skyPipeline != VK_NULL_HANDLE;
    }

    static bool CreateTonemapPipeline(Renderer& r)
    {
        r.tonemapVS = CreateShaderModuleFromBinary(r, kEngineShaderBlit, ShaderStage::Vertex);
        r.tonemapPS = CreateShaderModuleFromBinary(r, kEngineShaderBlit, ShaderStage::Pixel);
        if (!r.tonemapVS || !r.tonemapPS)
            return false;
        r.tonemapPipeline = CreateFullscreenTrianglePipeline(r, r.tonemapVS, r.tonemapPS, r.tonemapPipelineLayout, r.backbufferRenderPass,
            false, VK_SAMPLE_COUNT_1_BIT);
        return r.tonemapPipeline != VK_NULL_HANDLE;
    }

    // Tonemap target for post AA. Stored bottom-up like the scene (flipped
    // viewport), so the present pass ends upright like the plain tonemap.
    static bool CreateLdrRenderPass(Renderer& r)
    {
        VkAttachmentDescription color = {};
        color.format = kLdrColorFormat;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference colorRef = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;

        VkSubpassDependency dependencies[2] = {};
        // Previous frame's present read and CMAA2 access of the target (WAR / WAW).
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;

        VkRenderPassCreateInfo passInfo = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        passInfo.attachmentCount = 1;
        passInfo.pAttachments = &color;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = 2;
        passInfo.pDependencies = dependencies;
        VK_CHECK_RET(vkCreateRenderPass(r.device, &passInfo, nullptr, &r.ldrRenderPass), "vkCreateRenderPass (ldr)", false);
        return true;
    }

    static bool CreateCmaa2Pipelines(Renderer& r)
    {
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(r.physicalDevice, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(r.physicalDevice, &familyCount, families.data());
        if (r.graphicsQueueFamily >= familyCount || !(families[r.graphicsQueueFamily].queueFlags & VK_QUEUE_COMPUTE_BIT))
        {
            EngineLog("CMAA2 unavailable: the graphics queue does not support compute.");
            return false;
        }

        VkDescriptorSetLayoutBinding bindings[9] = {};
        for (uint32_t i = 0; i < 9; ++i)
        {
            bindings[i].binding = i;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        }
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; // color output
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; // edges
        bindings[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; // blend list heads
        bindings[8].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; // color input
        VkDescriptorSetLayoutCreateInfo layoutInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        layoutInfo.bindingCount = 9;
        layoutInfo.pBindings = bindings;
        VK_CHECK_RET(vkCreateDescriptorSetLayout(r.device, &layoutInfo, nullptr, &r.cmaa2SetLayout), "vkCreateDescriptorSetLayout (cmaa2)", false);

        VkPipelineLayoutCreateInfo pipelineLayoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &r.cmaa2SetLayout;
        VK_CHECK_RET(vkCreatePipelineLayout(r.device, &pipelineLayoutInfo, nullptr, &r.cmaa2PipelineLayout), "vkCreatePipelineLayout (cmaa2)", false);

        const char* sources[Renderer::kCmaa2PassCount] = { kEngineShaderCmaa2Edges, kEngineShaderCmaa2DispatchArgs,
            kEngineShaderCmaa2ProcessCandidates, kEngineShaderCmaa2DeferredApply };
        for (int i = 0; i < Renderer::kCmaa2PassCount; ++i)
        {
            r.cmaa2Shaders[i] = CreateShaderModuleFromBinary(r, sources[i], ShaderStage::Compute);
            if (!r.cmaa2Shaders[i])
                return false;
            VkComputePipelineCreateInfo info = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
            info.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
            info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
            info.stage.module = r.cmaa2Shaders[i];
            info.stage.pName = "main";
            info.layout = r.cmaa2PipelineLayout;
            VK_CHECK_RET(vkCreateComputePipelines(r.device, VK_NULL_HANDLE, 1, &info, nullptr, &r.cmaa2Pipelines[i]),
                "vkCreateComputePipelines (cmaa2)", false);
        }
        return true;
    }

    static void DestroyPostAAPipelines(Renderer& r)
    {
        for (int i = 0; i < Renderer::kCmaa2PassCount; ++i)
        {
            if (r.cmaa2Pipelines[i])
            {
                vkDestroyPipeline(r.device, r.cmaa2Pipelines[i], nullptr);
                r.cmaa2Pipelines[i] = VK_NULL_HANDLE;
            }
            if (r.cmaa2Shaders[i])
            {
                vkDestroyShaderModule(r.device, r.cmaa2Shaders[i], nullptr);
                r.cmaa2Shaders[i] = VK_NULL_HANDLE;
            }
        }
        if (r.cmaa2PipelineLayout)
        {
            vkDestroyPipelineLayout(r.device, r.cmaa2PipelineLayout, nullptr);
            r.cmaa2PipelineLayout = VK_NULL_HANDLE;
        }
        if (r.cmaa2SetLayout)
        {
            vkDestroyDescriptorSetLayout(r.device, r.cmaa2SetLayout, nullptr);
            r.cmaa2SetLayout = VK_NULL_HANDLE;
        }
        for (VkPipeline* pipeline : { &r.tonemapLdrPipeline, &r.presentPipeline })
        {
            if (*pipeline)
            {
                vkDestroyPipeline(r.device, *pipeline, nullptr);
                *pipeline = VK_NULL_HANDLE;
            }
        }
        for (VkShaderModule* module : { &r.presentVS, &r.presentPS })
        {
            if (*module)
            {
                vkDestroyShaderModule(r.device, *module, nullptr);
                *module = VK_NULL_HANDLE;
            }
        }
        if (r.ldrRenderPass)
        {
            vkDestroyRenderPass(r.device, r.ldrRenderPass, nullptr);
            r.ldrRenderPass = VK_NULL_HANDLE;
        }
        r.postAAAvailable = false;
    }

    // Non-fatal: without these pipelines post AA stays off.
    static void CreatePostAAPipelines(Renderer& r)
    {
        bool ok = CreateLdrRenderPass(r);
        if (ok)
        {
            r.tonemapLdrPipeline = CreateFullscreenTrianglePipeline(r, r.tonemapVS, r.tonemapPS, r.tonemapPipelineLayout, r.ldrRenderPass,
                false, VK_SAMPLE_COUNT_1_BIT);
            r.presentVS = CreateShaderModuleFromBinary(r, kEngineShaderPresent, ShaderStage::Vertex);
            r.presentPS = CreateShaderModuleFromBinary(r, kEngineShaderPresent, ShaderStage::Pixel);
            if (r.presentVS && r.presentPS)
                r.presentPipeline = CreateFullscreenTrianglePipeline(r, r.presentVS, r.presentPS, r.blitPipelineLayout,
                    r.backbufferRenderPass, false, VK_SAMPLE_COUNT_1_BIT);
            ok = r.tonemapLdrPipeline && r.presentPipeline && CreateCmaa2Pipelines(r);
        }
        if (!ok)
        {
            EngineLog("Post anti-aliasing (FXAA / CMAA2) is unavailable on this device.");
            DestroyPostAAPipelines(r);
            return;
        }
        r.postAAAvailable = true;
    }

    static bool GraphicsQueueSupportsCompute(Renderer& r)
    {
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(r.physicalDevice, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(r.physicalDevice, &familyCount, families.data());
        return r.graphicsQueueFamily < familyCount && (families[r.graphicsQueueFamily].queueFlags & VK_QUEUE_COMPUTE_BIT);
    }

    // Bloom level pass: overwrite (downsample) or add onto (upsample) a level.
    static bool CreateBloomRenderPass(Renderer& r, bool load, VkRenderPass& out, VkFormat format = kSceneColorFormat)
    {
        VkAttachmentDescription color = {};
        color.format = format;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = load ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference colorRef = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;

        VkSubpassDependency dependencies[2] = {};
        // Earlier reads of the level (previous upsample or tonemap) and its earlier writes.
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo passInfo = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        passInfo.attachmentCount = 1;
        passInfo.pAttachments = &color;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = 2;
        passInfo.pDependencies = dependencies;
        VK_CHECK_RET(vkCreateRenderPass(r.device, &passInfo, nullptr, &out), "vkCreateRenderPass (bloom)", false);
        return true;
    }

    // Prepass: normal + roughness and depth, both left shader-readable.
    static bool CreatePrepassRenderPass(Renderer& r)
    {
        VkAttachmentDescription attachments[2] = {};
        attachments[0].format = kPrepassNormalFormat;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        attachments[1] = attachments[0];
        attachments[1].format = kPrepassDepthFormat;

        VkAttachmentReference colorRef = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkAttachmentReference depthRef = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass = {};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency dependencies[2] = {};
        // The previous frame's screen-space reads (WAR) and writes (WAW).
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo passInfo = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        passInfo.attachmentCount = 2;
        passInfo.pAttachments = attachments;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = 2;
        passInfo.pDependencies = dependencies;
        VK_CHECK_RET(vkCreateRenderPass(r.device, &passInfo, nullptr, &r.prepassRenderPass), "vkCreateRenderPass (prepass)", false);
        return true;
    }

    static void DestroyScreenSpacePipelines(Renderer& r)
    {
        DestroyGPUShaderProgram(r, r.prepassProgram);
        for (VkPipeline* pipeline : { &r.sslPipeline, &r.sslBlurPipeline, &r.ssrPipeline, &r.dofPipeline, &r.taaPipeline, &r.motionBlurPipeline })
        {
            if (*pipeline)
            {
                vkDestroyPipeline(r.device, *pipeline, nullptr);
                *pipeline = VK_NULL_HANDLE;
            }
        }
        for (VkShaderModule* module : { &r.sslVS, &r.sslPS, &r.sslBlurVS, &r.sslBlurPS, &r.ssrVS, &r.ssrPS, &r.dofVS, &r.dofPS, &r.taaVS, &r.taaPS,
                 &r.motionBlurVS, &r.motionBlurPS })
        {
            if (*module)
            {
                vkDestroyShaderModule(r.device, *module, nullptr);
                *module = VK_NULL_HANDLE;
            }
        }
        for (VkRenderPass* pass : { &r.prepassRenderPass, &r.sslRenderPass, &r.ssrRenderPass })
        {
            if (*pass)
            {
                vkDestroyRenderPass(r.device, *pass, nullptr);
                *pass = VK_NULL_HANDLE;
            }
        }
        r.screenSpaceAvailable = false;
    }

    // Non-fatal: without them AO and contact shadows are off.
    static void CreateScreenSpacePipelines(Renderer& r)
    {
        bool ok = CreatePrepassRenderPass(r) && CreateBloomRenderPass(r, false, r.sslRenderPass, kScreenLightingFormat) &&
            CreateShaderProgram(r, kEngineShaderDepthNormal, kEngineShaderDepthNormal, r.prepassProgram);
        if (ok)
        {
            r.prepassProgram.pipelines[0] = CreateMeshPipeline(r, r.prepassProgram, 0, false, true);
            r.prepassProgram.pipelines[1] = CreateMeshPipeline(r, r.prepassProgram, kVariantBit_DoubleSided, false, true);
            r.sslVS = CreateShaderModuleFromBinary(r, kEngineShaderScreenSpaceLighting, ShaderStage::Vertex);
            r.sslPS = CreateShaderModuleFromBinary(r, kEngineShaderScreenSpaceLighting, ShaderStage::Pixel);
            r.sslBlurVS = CreateShaderModuleFromBinary(r, kEngineShaderScreenSpaceLightingBlur, ShaderStage::Vertex);
            r.sslBlurPS = CreateShaderModuleFromBinary(r, kEngineShaderScreenSpaceLightingBlur, ShaderStage::Pixel);
            ok = r.prepassProgram.pipelines[0] && r.prepassProgram.pipelines[1] && r.sslVS && r.sslPS && r.sslBlurVS && r.sslBlurPS;
        }
        if (ok)
        {
            r.sslPipeline = CreateFullscreenTrianglePipeline(r, r.sslVS, r.sslPS, r.sslPipelineLayout, r.sslRenderPass, false, VK_SAMPLE_COUNT_1_BIT);
            r.sslBlurPipeline = CreateFullscreenTrianglePipeline(r, r.sslBlurVS, r.sslBlurPS, r.sslPipelineLayout, r.sslRenderPass, false,
                VK_SAMPLE_COUNT_1_BIT);
            ok = r.sslPipeline && r.sslBlurPipeline;
        }
        if (!ok)
        {
            EngineLog("Screen-space lighting is unavailable on this device.");
            DestroyScreenSpacePipelines(r);
            return;
        }
        r.screenSpaceAvailable = true;

        // Reflections and depth of field are optional on top; both draw into RGBA16F.
        if (!CreateBloomRenderPass(r, false, r.ssrRenderPass, kSceneColorFormat))
            return;
        r.ssrVS = CreateShaderModuleFromBinary(r, kEngineShaderScreenSpaceReflections, ShaderStage::Vertex);
        r.ssrPS = CreateShaderModuleFromBinary(r, kEngineShaderScreenSpaceReflections, ShaderStage::Pixel);
        if (r.ssrVS && r.ssrPS)
            r.ssrPipeline = CreateFullscreenTrianglePipeline(r, r.ssrVS, r.ssrPS, r.sslPipelineLayout, r.ssrRenderPass, false, VK_SAMPLE_COUNT_1_BIT);
        if (!r.ssrPipeline)
            EngineLog("Screen-space reflections are unavailable on this device.");
        r.dofVS = CreateShaderModuleFromBinary(r, kEngineShaderDepthOfField, ShaderStage::Vertex);
        r.dofPS = CreateShaderModuleFromBinary(r, kEngineShaderDepthOfField, ShaderStage::Pixel);
        if (r.dofVS && r.dofPS)
            r.dofPipeline = CreateFullscreenTrianglePipeline(r, r.dofVS, r.dofPS, r.sslPipelineLayout, r.ssrRenderPass, false, VK_SAMPLE_COUNT_1_BIT);
        if (!r.dofPipeline)
            EngineLog("Depth of field is unavailable on this device.");
        r.taaVS = CreateShaderModuleFromBinary(r, kEngineShaderTemporalAA, ShaderStage::Vertex);
        r.taaPS = CreateShaderModuleFromBinary(r, kEngineShaderTemporalAA, ShaderStage::Pixel);
        if (r.taaVS && r.taaPS)
            r.taaPipeline = CreateFullscreenTrianglePipeline(r, r.taaVS, r.taaPS, r.sslPipelineLayout, r.ssrRenderPass, false, VK_SAMPLE_COUNT_1_BIT);
        if (!r.taaPipeline)
            EngineLog("TAA is unavailable on this device.");
        r.motionBlurVS = CreateShaderModuleFromBinary(r, kEngineShaderMotionBlur, ShaderStage::Vertex);
        r.motionBlurPS = CreateShaderModuleFromBinary(r, kEngineShaderMotionBlur, ShaderStage::Pixel);
        if (r.motionBlurVS && r.motionBlurPS)
            r.motionBlurPipeline = CreateFullscreenTrianglePipeline(r, r.motionBlurVS, r.motionBlurPS, r.sslPipelineLayout, r.ssrRenderPass, false,
                VK_SAMPLE_COUNT_1_BIT);
        if (!r.motionBlurPipeline)
            EngineLog("Motion blur is unavailable on this device.");
    }

    static VkPipeline CreateComputePipeline(Renderer& r, VkShaderModule module, VkPipelineLayout layout)
    {
        VkComputePipelineCreateInfo info = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        info.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = module;
        info.stage.pName = "main";
        info.layout = layout;
        VkPipeline pipeline = VK_NULL_HANDLE;
        if (vkCreateComputePipelines(r.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) != VK_SUCCESS)
        {
            EngineLogf("vkCreateComputePipelines failed");
            return VK_NULL_HANDLE;
        }
        return pipeline;
    }

    static void DestroyPostProcessPipelines(Renderer& r)
    {
        for (VkPipeline* pipeline : { &r.bloomDownPipeline, &r.bloomUpPipeline, &r.exposureHistogramPipeline, &r.exposureAdaptPipeline })
        {
            if (*pipeline)
            {
                vkDestroyPipeline(r.device, *pipeline, nullptr);
                *pipeline = VK_NULL_HANDLE;
            }
        }
        for (VkShaderModule* module : { &r.bloomDownVS, &r.bloomDownPS, &r.bloomUpVS, &r.bloomUpPS, &r.exposureHistogramCS, &r.exposureAdaptCS })
        {
            if (*module)
            {
                vkDestroyShaderModule(r.device, *module, nullptr);
                *module = VK_NULL_HANDLE;
            }
        }
        for (VkRenderPass* pass : { &r.bloomRenderPass, &r.bloomAddRenderPass })
        {
            if (*pass)
            {
                vkDestroyRenderPass(r.device, *pass, nullptr);
                *pass = VK_NULL_HANDLE;
            }
        }
        r.bloomAvailable = false;
        r.exposureAvailable = false;
    }

    // Non-fatal: bloom and eye adaptation are each switched off when their part fails.
    static void CreatePostProcessPipelines(Renderer& r)
    {
        r.bloomDownVS = CreateShaderModuleFromBinary(r, kEngineShaderBloomDownsample, ShaderStage::Vertex);
        r.bloomDownPS = CreateShaderModuleFromBinary(r, kEngineShaderBloomDownsample, ShaderStage::Pixel);
        r.bloomUpVS = CreateShaderModuleFromBinary(r, kEngineShaderBloomUpsample, ShaderStage::Vertex);
        r.bloomUpPS = CreateShaderModuleFromBinary(r, kEngineShaderBloomUpsample, ShaderStage::Pixel);
        if (r.bloomDownVS && r.bloomDownPS && r.bloomUpVS && r.bloomUpPS &&
            CreateBloomRenderPass(r, false, r.bloomRenderPass) && CreateBloomRenderPass(r, true, r.bloomAddRenderPass))
        {
            r.bloomDownPipeline = CreateFullscreenTrianglePipeline(r, r.bloomDownVS, r.bloomDownPS, r.blitPipelineLayout, r.bloomRenderPass,
                false, VK_SAMPLE_COUNT_1_BIT);
            r.bloomUpPipeline = CreateFullscreenTrianglePipeline(r, r.bloomUpVS, r.bloomUpPS, r.blitPipelineLayout, r.bloomAddRenderPass,
                false, VK_SAMPLE_COUNT_1_BIT, true);
        }
        r.bloomAvailable = r.bloomDownPipeline && r.bloomUpPipeline;
        if (!r.bloomAvailable)
            EngineLog("Bloom is unavailable on this device.");

        if (GraphicsQueueSupportsCompute(r))
        {
            r.exposureHistogramCS = CreateShaderModuleFromBinary(r, kEngineShaderExposureHistogram, ShaderStage::Compute);
            r.exposureAdaptCS = CreateShaderModuleFromBinary(r, kEngineShaderExposureAdapt, ShaderStage::Compute);
            if (r.exposureHistogramCS && r.exposureAdaptCS)
            {
                r.exposureHistogramPipeline = CreateComputePipeline(r, r.exposureHistogramCS, r.exposurePipelineLayout);
                r.exposureAdaptPipeline = CreateComputePipeline(r, r.exposureAdaptCS, r.exposurePipelineLayout);
            }
        }
        r.exposureAvailable = r.exposureHistogramPipeline && r.exposureAdaptPipeline;
        if (!r.exposureAvailable)
            EngineLog("Auto exposure is unavailable on this device; the manual exposure is used.");
    }

    // Resolution independent, bound by the tonemap set, so required.
    static bool CreateExposureBuffers(Renderer& r)
    {
        const VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        r.exposureNeedsInit = true;
        return CreateBuffer(r, render::kHistogramBins * sizeof(uint32_t), usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                   r.histogramBuffer, r.histogramMemory) &&
            CreateBuffer(r, render::kExposureStateFloats * sizeof(float), usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                r.exposureStateBuffer, r.exposureStateMemory);
    }

    static void GlobalBarrier(VkCommandBuffer cmd, VkPipelineStageFlags srcStages, VkAccessFlags srcAccess,
        VkPipelineStageFlags dstStages, VkAccessFlags dstAccess)
    {
        VkMemoryBarrier barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        barrier.srcAccessMask = srcAccess;
        barrier.dstAccessMask = dstAccess;
        vkCmdPipelineBarrier(cmd, srcStages, dstStages, 0, 1, &barrier, 0, nullptr, 0, nullptr);
    }

    static VkImageMemoryBarrier ColorImageBarrier(VkImage image, VkImageLayout oldLayout, VkImageLayout newLayout,
        VkAccessFlags srcAccess, VkAccessFlags dstAccess)
    {
        VkImageMemoryBarrier barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        barrier.srcAccessMask = srcAccess;
        barrier.dstAccessMask = dstAccess;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        return barrier;
    }

    // CMAA2 on ldrColor, in place. Leaves it in SHADER_READ_ONLY_OPTIMAL for the present pass.
    static void RecordCmaa2(Renderer& r)
    {
        VkCommandBuffer cmd = r.commandBuffer;
        const VkPipelineStageFlags computeStages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
        const VkAccessFlags computeAccess = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;

        if (r.cmaa2NeedsInit)
        {
            vkCmdFillBuffer(cmd, r.cmaa2Buffers[3], 0, VK_WHOLE_SIZE, 0);
            const VkImageMemoryBarrier images[2] = {
                ColorImageBarrier(r.cmaa2Edges.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT),
                ColorImageBarrier(r.cmaa2Heads.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT)
            };
            VkMemoryBarrier fill = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
            fill.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            fill.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 1, &fill, 0, nullptr, 2, images);
            r.cmaa2NeedsInit = false;
        }

        // Tonemap output -> storage image; the previous frame's CMAA2 work on the
        // shared buffers (counters reset, indirect args read) is ordered too.
        {
            VkMemoryBarrier previous = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
            previous.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            previous.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            const VkImageMemoryBarrier color = ColorImageBarrier(r.ldrColor.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | computeStages, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 1, &previous, 0, nullptr, 1, &color);
        }

        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.cmaa2PipelineLayout, 0, 1, &r.cmaa2DescriptorSet, 0, nullptr);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.cmaa2Pipelines[0]);
        vkCmdDispatch(cmd, r.cmaa2GroupsX, r.cmaa2GroupsY, 1);
        GlobalBarrier(cmd, computeStages, VK_ACCESS_SHADER_WRITE_BIT, computeStages, computeAccess);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.cmaa2Pipelines[1]);
        vkCmdDispatch(cmd, 2, 1, 1);
        GlobalBarrier(cmd, computeStages, VK_ACCESS_SHADER_WRITE_BIT, computeStages, computeAccess);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.cmaa2Pipelines[2]);
        vkCmdDispatchIndirect(cmd, r.cmaa2Buffers[4], 0);
        GlobalBarrier(cmd, computeStages, VK_ACCESS_SHADER_WRITE_BIT, computeStages, computeAccess);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.cmaa2Pipelines[1]);
        vkCmdDispatch(cmd, 1, 2, 1);
        GlobalBarrier(cmd, computeStages, VK_ACCESS_SHADER_WRITE_BIT, computeStages, computeAccess);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.cmaa2Pipelines[3]);
        vkCmdDispatchIndirect(cmd, r.cmaa2Buffers[4], 0);

        const VkImageMemoryBarrier toRead = ColorImageBarrier(r.ldrColor.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &toRead);
    }

    static VkViewport BuildFlippedViewport(float width, float height)
    {
        VkViewport vp = {};
        vp.y = height;
        vp.width = width;
        vp.height = -height;
        vp.maxDepth = 1.0f;
        return vp;
    }

    static void RecordAutoExposure(Renderer& r, const render::ExposureCBData& constants)
    {
        VkCommandBuffer cmd = r.commandBuffer;
        if (r.exposureNeedsInit)
        {
            vkCmdFillBuffer(cmd, r.histogramBuffer, 0, VK_WHOLE_SIZE, 0);
            vkCmdFillBuffer(cmd, r.exposureStateBuffer, 0, VK_WHOLE_SIZE, 0);
            GlobalBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            r.exposureNeedsInit = false;
        }
        // The scene color (render pass end), the previous frame's adapt pass and
        // tonemap read of the state buffer.
        GlobalBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);

        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.exposurePipelineLayout, 0, 1, &r.exposureDescriptorSet, 0, nullptr);
        vkCmdPushConstants(cmd, r.exposurePipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.exposureHistogramPipeline);
        vkCmdDispatch(cmd, (static_cast<uint32_t>(r.renderWidth) + 15) / 16, (static_cast<uint32_t>(r.renderHeight) + 15) / 16, 1);
        GlobalBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, r.exposureAdaptPipeline);
        vkCmdDispatch(cmd, 1, 1, 1);
        GlobalBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }

    static void RecordBloomPass(Renderer& r, bool add, int target, VkDescriptorSet source, float sourceWidth, float sourceHeight, float z)
    {
        VkCommandBuffer cmd = r.commandBuffer;
        VkRenderPassBeginInfo begin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        begin.renderPass = add ? r.bloomAddRenderPass : r.bloomRenderPass;
        begin.framebuffer = r.bloomFramebuffers[target];
        begin.renderArea.extent = { static_cast<uint32_t>(r.bloomSizes[target][0]), static_cast<uint32_t>(r.bloomSizes[target][1]) };
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        // Flipped like the scene, so every pass keeps the image orientation.
        const VkViewport viewport = BuildFlippedViewport(static_cast<float>(r.bloomSizes[target][0]), static_cast<float>(r.bloomSizes[target][1]));
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &begin.renderArea);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, add ? r.bloomUpPipeline : r.bloomDownPipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r.blitPipelineLayout, 0, 1, &source, 0, nullptr);
        const render::BlitCBData constants = { { 1.0f / sourceWidth, 1.0f / sourceHeight, z, 0.0f } };
        vkCmdPushConstants(cmd, r.blitPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
    }

    static void RecordBloom(Renderer& r, float radius)
    {
        for (int i = 0; i < r.bloomLevelCount; ++i)
        {
            if (i == 0)
                RecordBloomPass(r, false, 0, r.sceneColorDescriptorSet, static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight), 1.0f);
            else
                RecordBloomPass(r, false, i, r.bloomDescriptorSets[i - 1], static_cast<float>(r.bloomSizes[i - 1][0]),
                    static_cast<float>(r.bloomSizes[i - 1][1]), 0.0f);
        }
        for (int i = r.bloomLevelCount - 1; i > 0; --i)
            RecordBloomPass(r, true, i - 1, r.bloomDescriptorSets[i], static_cast<float>(r.bloomSizes[i][0]),
                static_cast<float>(r.bloomSizes[i][1]), radius);
    }

    // UI pipeline (ui.slang): UiVertex input, premultiplied alpha, dynamic scissor.
    static bool CreateUiPipeline(Renderer& r)
    {
        r.uiVS = CreateShaderModuleFromBinary(r, kEngineShaderUi, ShaderStage::Vertex);
        if (!r.uiVS)
            return false;
        r.uiPS = CreateShaderModuleFromBinary(r, kEngineShaderUi, ShaderStage::Pixel);
        if (!r.uiPS)
            return false;

        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = r.uiVS;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = r.uiPS;
        stages[1].pName = "main";

        VkVertexInputBindingDescription binding = {};
        binding.binding = 0;
        binding.stride = sizeof(UiVertex);
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

        VkVertexInputAttributeDescription attributes[3] = {};
        attributes[0] = { 0, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(UiVertex, x)) };
        attributes[1] = { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, static_cast<uint32_t>(offsetof(UiVertex, color)) };
        attributes[2] = { 2, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<uint32_t>(offsetof(UiVertex, u)) };

        VkPipelineVertexInputStateCreateInfo vertexInput = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 3;
        vertexInput.pVertexAttributeDescriptions = attributes;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewportState = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rasterizer = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
        rasterizer.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo depthStencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };

        VkPipelineColorBlendAttachmentState blendAttachment = {};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blendAttachment.blendEnable = VK_TRUE;
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

        VkPipelineColorBlendStateCreateInfo colorBlend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        colorBlend.attachmentCount = 1;
        colorBlend.pAttachments = &blendAttachment;

        const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates = dynamicStates;

        VkGraphicsPipelineCreateInfo pipelineInfo = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = r.uiPipelineLayout;
        pipelineInfo.renderPass = r.backbufferRenderPass;
        pipelineInfo.subpass = 0;

        VK_CHECK_RET(vkCreateGraphicsPipelines(r.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &r.uiPipeline), "vkCreateGraphicsPipelines (ui)", false);
        return true;
    }

    static bool EnsureStreamBuffer(Renderer& r, GPUStreamBuffer& stream, VkDeviceSize requiredSize, VkBufferUsageFlags usage);

    static bool CreateConstantBuffers(Renderer& r)
    {
        for (FrameResources& frame : r.frames)
        {
            if (!CreateBuffer(r, sizeof(render::SceneCBData), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, frame.sceneCB, frame.sceneCBMemory, &frame.sceneCBMapped))
                return false;

            if (!CreateBuffer(r, sizeof(render::SkyCBData), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, frame.skyCB, frame.skyCBMemory, &frame.skyCBMapped))
                return false;

            if (!CreateDynamicRingBuffer(r, frame.modelCBRing, sizeof(render::ModelCBData), kInitialDynamicRingSize))
                return false;
            if (!CreateDynamicRingBuffer(r, frame.materialCBRing, sizeof(render::MaterialCBData), kInitialDynamicRingSize))
                return false;

            UpdateSceneAndSkyDescriptorBindings(r, frame);
            UpdateDynamicRingDescriptorBinding(r, frame.uboDescriptorSet, 1, frame.modelCBRing);
            UpdateDynamicRingDescriptorBinding(r, frame.uboDescriptorSet, 2, frame.materialCBRing);

            const VkDeviceSize lightBytes = sizeof(render::GPULight) * render::kMaxClusterLights;
            const VkDeviceSize gridBytes = sizeof(uint32_t) * render::kClusterGridUints;
            const VkDeviceSize decalBytes = sizeof(render::GPUDecal) * render::kMaxClusterDecals;
            if (!EnsureStreamBuffer(r, frame.clusterLights, lightBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
                !EnsureStreamBuffer(r, frame.clusterGrid, gridBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
                !EnsureStreamBuffer(r, frame.decals, decalBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
                return false;
            std::memset(frame.clusterLights.mapped, 0, static_cast<size_t>(frame.clusterLights.size));
            std::memset(frame.clusterGrid.mapped, 0, static_cast<size_t>(frame.clusterGrid.size));
            std::memset(frame.decals.mapped, 0, static_cast<size_t>(frame.decals.size));
            VkDescriptorBufferInfo clusterInfos[3] = { { frame.clusterLights.buffer, 0, lightBytes }, { frame.clusterGrid.buffer, 0, gridBytes },
                { frame.decals.buffer, 0, decalBytes } };
            VkWriteDescriptorSet clusterWrites[3] = {};
            for (uint32_t i = 0; i < 3; ++i)
            {
                clusterWrites[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                clusterWrites[i].dstSet = frame.uboDescriptorSet;
                clusterWrites[i].dstBinding = 3 + i;
                clusterWrites[i].descriptorCount = 1;
                clusterWrites[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                clusterWrites[i].pBufferInfo = &clusterInfos[i];
            }
            vkUpdateDescriptorSets(r.device, 3, clusterWrites, 0, nullptr);
        }
        return true;
    }

    // Textures

    static bool CreateWhiteTexture(Renderer& r)
    {
        std::vector<render::MipLevel> levels(1);
        levels[0].width = levels[0].height = 1;
        levels[0].pixels = { 255, 255, 255, 255 };
        return CreateTexture2D(r, levels, VK_FORMAT_R8G8B8A8_UNORM, r.whiteTexture);
    }

    // BC is decoded to RGBA8 when the device can't sample it.
    static VkFormat CookedTextureLevels(Renderer& r, const TextureFileData& file, std::vector<render::MipLevel>& levels)
    {
        const bool srgb = (file.flags & TextureFileFlag_Srgb) != 0;
        const bool decode = IsBlockCompressed(file.format) && !r.bcSupported;
        levels.resize(file.mipCount);
        for (uint32_t mip = 0; mip < file.mipCount; ++mip)
        {
            render::MipLevel& level = levels[mip];
            level.width = TextureMipWidth(file.width, mip);
            level.height = TextureMipWidth(file.height, mip);
            if (decode)
            {
                DecodeTextureMipRaw(file, mip, level.pixels);
                continue;
            }
            const uint8_t* begin = file.pixels.data() + TextureMipOffset(file, mip);
            level.pixels.assign(begin, begin + TextureMipByteSize(file.format, level.width, level.height));
        }
        if (decode)
            return srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        switch (file.format)
        {
        case TexturePixelFormat::BC1: return srgb ? VK_FORMAT_BC1_RGBA_SRGB_BLOCK : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case TexturePixelFormat::BC4: return VK_FORMAT_BC4_UNORM_BLOCK;
        case TexturePixelFormat::BC5: return VK_FORMAT_BC5_UNORM_BLOCK;
        case TexturePixelFormat::BC7: return srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
        case TexturePixelFormat::RGBA8: break;
        }
        return srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    }

    // Failed loads are cached as empty so they aren't retried every frame.
    static VkImageView GetMaterialTexture(Renderer& r, const std::string& path, render::TextureUsage usage, uint32_t* outSamplerFlags = nullptr)
    {
        if (outSamplerFlags)
            *outSamplerFlags = 0;
        if (path.empty())
            return VK_NULL_HANDLE;
        const std::string key = std::to_string(static_cast<int>(usage)) + "|" + path;
        auto it = r.gpuTextures.find(key);
        if (it != r.gpuTextures.end())
        {
            if (outSamplerFlags)
                *outSamplerFlags = it->second.samplerFlags;
            return it->second.view;
        }

        KES_ZONE(RENDER, "Load material texture (cache miss)");
        KES_ZONE_TEXTF(RENDER, "%s", path.c_str());
        GPUTexture texture = {};
        TextureFileData file = {};
        std::string error;
        if (!LoadTextureFile(path.c_str(), file, &error))
        {
            EngineLogf("LoadTextureFile failed for %s: %s", path.c_str(), error.c_str());
        }
        else if (file.version < 2)
        {
            // Version 1: RGBA8 mip 0 only, mips and color space from the slot.
            std::vector<render::MipLevel> levels;
            render::GenerateMips(file.pixels.data(), file.width, file.height, usage, levels);
            const VkFormat format = usage == render::TextureUsage::Color ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
            CreateTexture2D(r, levels, format, texture);
        }
        else
        {
            std::vector<render::MipLevel> levels;
            const VkFormat format = CookedTextureLevels(r, file, levels);
            CreateTexture2D(r, levels, format, texture);
        }
        texture.samplerFlags = TextureSamplerFlags(file.flags);
        if (outSamplerFlags)
            *outSamplerFlags = texture.samplerFlags;
        return r.gpuTextures.emplace(key, texture).first->second.view;
    }

    // Set 1 for a material: its five textures (white where missing). Materials
    // with the same textures share a set.
    static const GPUMaterialSet& GetMaterialSet(Renderer& r, const MaterialData* material)
    {
        static const MaterialData kNone = {};
        const MaterialData& m = material ? *material : kNone;
        const struct
        {
            const std::string* path;
            render::TextureUsage usage;
            uint32_t flag;
        } slots[render::kMaterialTextureCount] = {
            { &m.baseTexturePath, render::TextureUsage::Color, MaterialFlag_HasBaseTexture },
            { &m.normalTexturePath, render::TextureUsage::Normal, MaterialFlag_HasNormalTexture },
            { &m.metallicRoughnessTexturePath, render::TextureUsage::Linear, MaterialFlag_HasMetallicRoughnessTexture },
            { &m.occlusionTexturePath, render::TextureUsage::Linear, MaterialFlag_HasOcclusionTexture },
            { &m.emissiveTexturePath, render::TextureUsage::Color, MaterialFlag_HasEmissiveTexture },
        };
        std::string key;
        for (const auto& slot : slots)
            key += *slot.path + '\n';

        auto it = r.gpuMaterialSets.find(key);
        if (it != r.gpuMaterialSets.end())
        {
            it->second.usedStamp = r.cacheStamp;
            return it->second;
        }

        GPUMaterialSet entry;
        entry.usedStamp = r.cacheStamp;
        for (const auto& slot : slots)
        {
            if (!slot.path->empty())
                entry.textureKeys.push_back(std::to_string(static_cast<int>(slot.usage)) + "|" + *slot.path);
        }
        VkDescriptorImageInfo images[render::kMaterialTextureCount] = {};
        for (int i = 0; i < render::kMaterialTextureCount; ++i)
        {
            uint32_t samplerFlags = 0;
            VkImageView view = GetMaterialTexture(r, *slots[i].path, slots[i].usage, &samplerFlags);
            if (view)
                entry.textureFlags |= slots[i].flag;
            images[i] = { GetTextureSampler(r, samplerFlags), view ? view : r.whiteTexture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        }
        entry.set = AllocateDescriptorSet(r, r.materialSetLayout);
        if (entry.set)
        {
            VkWriteDescriptorSet writes[render::kMaterialTextureCount] = {};
            for (uint32_t i = 0; i < render::kMaterialTextureCount; ++i)
            {
                writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                writes[i].dstSet = entry.set;
                writes[i].dstBinding = i;
                writes[i].descriptorCount = 1;
                writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[i].pImageInfo = &images[i];
            }
            vkUpdateDescriptorSets(r.device, render::kMaterialTextureCount, writes, 0, nullptr);
        }
        return r.gpuMaterialSets.emplace(key, entry).first->second;
    }

    static void DestroyMaterialSets(Renderer& r)
    {
        for (auto& [key, entry] : r.gpuMaterialSets)
        {
            if (entry.set)
                vkFreeDescriptorSets(r.device, r.descriptorPool, 1, &entry.set);
        }
        r.gpuMaterialSets.clear();
    }

    static VkFormat DecalAtlasVkFormat(int layer, bool blockCompressed)
    {
        if (!blockCompressed)
            return render::DecalAtlasSrgb(layer) ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        switch (layer)
        {
        case render::DecalAtlas_Base: return VK_FORMAT_BC7_SRGB_BLOCK;
        case render::DecalAtlas_Normal: return VK_FORMAT_BC5_UNORM_BLOCK;
        default: return VK_FORMAT_BC7_UNORM_BLOCK;
        }
    }

    // Copies new decal tiles into the atlases (created on first use). Only
    // called while nothing is in flight.
    static void UploadDecalTiles(Renderer& r)
    {
        render::DecalAtlas& atlas = r.frame.decalAtlas;
        if (atlas.uploads.empty())
            return;
        KES_ZONE_FN(RENDER);
        bool created = false;
        for (const render::DecalTileUpload& upload : atlas.uploads)
        {
            const int layer = upload.layer;
            GPUTexture& texture = r.decalAtlas[layer];
            const VkFormat format = DecalAtlasVkFormat(layer, atlas.blockCompressed);
            bool fresh = false;
            if (!texture.view)
            {
                ImageDesc desc;
                desc.width = desc.height = static_cast<uint32_t>(render::kDecalAtlasSize);
                desc.mipLevels = static_cast<uint32_t>(render::kDecalAtlasMips);
                desc.format = format;
                desc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                if (!CreateImage(r, desc, texture.image, texture.memory))
                {
                    EngineLogf("Decal atlas image creation failed");
                    continue;
                }
                texture.view = CreateImageView(r, texture.image, format, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 0, 1, desc.mipLevels);
                if (!texture.view)
                {
                    DestroyGPUTexture(r, texture);
                    continue;
                }
                fresh = created = true;
            }
            std::vector<uint8_t> bytes;
            std::vector<UploadRegion> regions;
            for (size_t mip = 0; mip < upload.mips.size(); ++mip)
            {
                const render::MipLevel& level = upload.mips[mip];
                UploadRegion region;
                region.level = static_cast<uint32_t>(mip);
                region.width = level.width;
                region.height = level.height;
                region.offset = bytes.size();
                region.x = upload.x >> mip;
                region.y = upload.y >> mip;
                regions.push_back(region);
                bytes.insert(bytes.end(), level.pixels.begin(), level.pixels.end());
            }
            UploadImage(r, texture.image, bytes.data(), bytes.size(), regions, static_cast<uint32_t>(render::kDecalAtlasMips), 1,
                fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        atlas.uploads.clear();
        if (created)
            UpdateGlobalDescriptorSet(r);
    }

    // Points every frame's sky set at the sky cube, or the environment cube
    // without one. Only called while no frame is in flight.
    static void UpdateSkyImageBindings(Renderer& r)
    {
        const VkImageView view = r.skyCube.view ? r.skyCube.view : r.environmentMap.view;
        if (!view)
            return;
        VkDescriptorImageInfo image = { r.linearSampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        std::vector<VkWriteDescriptorSet> writes;
        for (const FrameResources& frame : r.frames)
        {
            if (!frame.skyDescriptorSet)
                continue;
            VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            write.dstSet = frame.skyDescriptorSet;
            write.dstBinding = 1;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &image;
            writes.push_back(write);
        }
        vkUpdateDescriptorSets(r.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    }

    static bool UploadSkyCube(Renderer& r, const EnvironmentFileData& env)
    {
        DestroyGPUTexture(r, r.skyCube);
        const bool bc = env.skyFormat == EnvironmentSkyFormat::BC6H && r.bcSupported;

        std::vector<uint8_t> decodedBytes;
        std::vector<UploadRegion> regions;
        const uint8_t* bytes = env.sky.data();
        VkDeviceSize byteCount = env.sky.size();
        if (env.skyFormat == EnvironmentSkyFormat::RGBA16F || bc)
        {
            for (uint32_t face = 0; face < 6; ++face)
                for (uint32_t mip = 0; mip < env.skyMipCount; ++mip)
                {
                    const uint32_t size = std::max(env.skyFaceSize >> mip, 1u);
                    regions.push_back({ mip, face, size, size, EnvironmentSkyOffset(env, face, mip) });
                }
        }
        else
        {
            std::vector<uint16_t> texels;
            for (uint32_t face = 0; face < 6; ++face)
                for (uint32_t mip = 0; mip < env.skyMipCount; ++mip)
                {
                    const uint32_t size = std::max(env.skyFaceSize >> mip, 1u);
                    DecodeEnvironmentSkyMip(env, face, mip, texels);
                    regions.push_back({ mip, face, size, size, decodedBytes.size() });
                    const uint8_t* data = reinterpret_cast<const uint8_t*>(texels.data());
                    decodedBytes.insert(decodedBytes.end(), data, data + texels.size() * sizeof(uint16_t));
                }
            bytes = decodedBytes.data();
            byteCount = decodedBytes.size();
        }

        ImageDesc desc;
        desc.width = desc.height = env.skyFaceSize;
        desc.mipLevels = env.skyMipCount;
        desc.layers = 6;
        desc.format = bc ? VK_FORMAT_BC6H_UFLOAT_BLOCK : VK_FORMAT_R16G16B16A16_SFLOAT;
        desc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        desc.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        if (!CreateImage(r, desc, r.skyCube.image, r.skyCube.memory) ||
            !UploadImage(r, r.skyCube.image, bytes, byteCount, regions, desc.mipLevels, 6))
        {
            EngineLogf("Create sky cube failed");
            DestroyGPUTexture(r, r.skyCube);
            return false;
        }
        r.skyCube.view = CreateImageView(r, r.skyCube.image, desc.format, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_CUBE, 0, 6, desc.mipLevels);
        return r.skyCube.view != VK_NULL_HANDLE;
    }

    static bool UploadEnvironment(Renderer& r)
    {
        DestroyGPUTexture(r, r.environmentMap);
        const render::EnvironmentMaps& env = r.environment;

        std::vector<uint8_t> bytes;
        std::vector<UploadRegion> regions;
        for (int face = 0; face < 6; ++face)
        {
            for (int mip = 0; mip < env.mipCount; ++mip)
            {
                const uint32_t size = static_cast<uint32_t>(std::max(env.faceSize >> mip, 1));
                const std::vector<uint16_t>& texels = env.faces[mip][face];
                regions.push_back({ static_cast<uint32_t>(mip), static_cast<uint32_t>(face), size, size, bytes.size() });
                const uint8_t* data = reinterpret_cast<const uint8_t*>(texels.data());
                bytes.insert(bytes.end(), data, data + texels.size() * sizeof(uint16_t));
            }
        }

        ImageDesc desc;
        desc.width = desc.height = static_cast<uint32_t>(env.faceSize);
        desc.mipLevels = static_cast<uint32_t>(env.mipCount);
        desc.layers = 6;
        desc.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        desc.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        desc.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        if (!CreateImage(r, desc, r.environmentMap.image, r.environmentMap.memory) ||
            !UploadImage(r, r.environmentMap.image, bytes.data(), bytes.size(), regions, desc.mipLevels, 6))
        {
            DestroyGPUTexture(r, r.environmentMap);
            return false;
        }
        r.environmentMap.view = CreateImageView(r, r.environmentMap.image, desc.format, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_CUBE, 0, 6, desc.mipLevels);
        r.globalSetDirty = true;
        return r.environmentMap.view != VK_NULL_HANDLE;
    }

    // Mesh upload

    static bool UploadMeshBuffers(Renderer& r, const std::vector<RenderVertex>& vertices, const std::vector<uint32_t>& indices, GPUMesh& gpu)
    {
        gpu.indexCount = static_cast<uint32_t>(indices.empty() ? vertices.size() : indices.size());
        render::ComputeBoundingSphere(vertices.data(), vertices.size(), sizeof(RenderVertex), gpu.boundsCenter, gpu.boundsRadius);
        if (!CreateDeviceLocalBufferWithData(r, vertices.data(), vertices.size() * sizeof(RenderVertex),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, gpu.vertexBuffer, gpu.vertexMemory))
            return false;
        if (!indices.empty() &&
            !CreateDeviceLocalBufferWithData(r, indices.data(), indices.size() * sizeof(uint32_t),
                VK_BUFFER_USAGE_INDEX_BUFFER_BIT, gpu.indexBuffer, gpu.indexMemory))
        {
            DestroyBuffer(r, gpu.vertexBuffer, gpu.vertexMemory);
            return false;
        }
        return true;
    }

    static GPUMesh* GetOrUploadMesh(Renderer& r, MeshHandle handle, const AssetSystem& assets)
    {
        if (handle == 0) return nullptr;

        const uint32_t revision = assets.GetMeshRevision(handle);
        auto it = r.gpuMeshes.find(handle);
        if (it != r.gpuMeshes.end())
        {
            if (it->second.revision == revision)
                return &it->second;
            // UpdateMesh: earlier frames may still draw the old buffers.
            r.retiredMeshes.push_back({ it->second, r.frameNumber });
            r.gpuMeshes.erase(it);
            render::InvalidateShadowCache(r.frame.shadowCache);
        }

        KES_ZONE(RENDER, "Upload mesh (cache miss)");
        const MeshData* data = assets.GetMesh(handle);
        if (!data || data->vertices.empty())
            return nullptr;

        std::vector<RenderVertex> vertices;
        vertices.reserve(data->vertices.size());
        for (const MeshVertex& source : data->vertices)
        {
            RenderVertex vertex = {};
            vertex.px = source.px;
            vertex.py = source.py;
            vertex.pz = source.pz;
            vertex.nx = source.nx;
            vertex.ny = source.ny;
            vertex.nz = source.nz;
            vertex.u = source.u;
            vertex.v = source.v;
            vertex.r = source.r;
            vertex.g = source.g;
            vertex.b = source.b;
            vertex.a = source.a;
            vertex.boneIndices[0] = 0;
            vertex.boneWeights[0] = 1.0f;
            vertices.push_back(vertex);
        }

        GPUMesh gpu = {};
        const bool hasLods = !data->indices.empty() && !data->lods.empty();
        std::vector<uint32_t> lodIndices;
        if (hasLods)
        {
            lodIndices.reserve(data->indices.size() + data->lodIndices.size());
            lodIndices.insert(lodIndices.end(), data->indices.begin(), data->indices.end());
            lodIndices.insert(lodIndices.end(), data->lodIndices.begin(), data->lodIndices.end());
        }
        if (!UploadMeshBuffers(r, vertices, hasLods ? lodIndices : data->indices, gpu))
            return nullptr;
        if (hasLods)
        {
            gpu.indexCount = static_cast<uint32_t>(data->indices.size());
            gpu.lods = data->lods;
        }
        gpu.sections = data->sections;
        if (gpu.sections.empty())
            gpu.sections.push_back({ 0, gpu.indexCount, -1 });
        gpu.revision = revision;
        return &(r.gpuMeshes[handle] = std::move(gpu));
    }

    static GPUMesh* GetOrUploadModelMesh(Renderer& r, ModelHandle handle, uint32_t meshIndex, const AssetSystem& assets)
    {
        if (handle == 0)
            return nullptr;

        const GPUModelMeshKey key = { handle, meshIndex };
        auto it = r.gpuModelMeshes.find(key);
        if (it != r.gpuModelMeshes.end())
            return &it->second;

        KES_ZONE(RENDER, "Upload model mesh (cache miss)");
        const KModelData* model = assets.GetModel(handle);
        if (!model || meshIndex >= model->meshes.size() || model->meshes[meshIndex].vertices.empty())
            return nullptr;

        const KModelMesh& source = model->meshes[meshIndex];
        std::vector<RenderVertex> vertices;
        vertices.reserve(source.vertices.size());
        for (const KModelVertex& value : source.vertices)
        {
            RenderVertex vertex = {};
            vertex.px = value.px;
            vertex.py = value.py;
            vertex.pz = value.pz;
            vertex.nx = value.nx;
            vertex.ny = value.ny;
            vertex.nz = value.nz;
            vertex.u = value.u;
            vertex.v = value.v;
            vertex.r = value.r;
            vertex.g = value.g;
            vertex.b = value.b;
            vertex.a = value.a;
            for (int index = 0; index < 4; ++index)
            {
                vertex.boneIndices[index] = value.boneIndices[index];
                vertex.boneWeights[index] = value.boneWeights[index];
            }
            vertices.push_back(vertex);
        }

        GPUMesh gpu = {};
        std::vector<uint32_t> indices = source.indices;
        if (!model->lods.empty() && !indices.empty())
        {
            std::vector<uint32_t> lodIndices;
            AppendKModelMeshLods(*model, source, 0, 0, static_cast<uint32_t>(indices.size()), lodIndices, gpu.lods);
            indices.insert(indices.end(), lodIndices.begin(), lodIndices.end());
        }
        if (!UploadMeshBuffers(r, vertices, indices, gpu))
            return nullptr;
        if (!source.indices.empty())
            gpu.indexCount = static_cast<uint32_t>(source.indices.size());
        AppendKModelMeshSections(source, 0, gpu.sections);
        if (gpu.sections.empty())
            gpu.sections.push_back({ 0, gpu.indexCount, -1 });
        return &(r.gpuModelMeshes[key] = std::move(gpu));
    }

    static bool IsTransparentMaterial(const MaterialData* material)
    {
        return material && (material->flags & MaterialFlag_Transparent) != 0;
    }

    static bool IsDoubleSidedMaterial(const MaterialData* material)
    {
        return material && (material->flags & MaterialFlag_DoubleSided) != 0;
    }

    static bool CastsShadows(const MaterialData* material)
    {
        return !material || ((material->flags & MaterialFlag_CastShadows) != 0 && (material->flags & MaterialFlag_Transparent) == 0);
    }

    // Asset cache teardown
    static void DestroyGPUTexture(Renderer& r, GPUTexture& texture)
    {
        if (texture.descriptorSet)
        {
            vkFreeDescriptorSets(r.device, r.descriptorPool, 1, &texture.descriptorSet);
            texture.descriptorSet = VK_NULL_HANDLE;
        }
        if (texture.view)
        {
            vkDestroyImageView(r.device, texture.view, nullptr);
            texture.view = VK_NULL_HANDLE;
        }
        DestroyImage(r, texture.image, texture.memory);
    }

    static void DestroyGPUShaderProgram(Renderer& r, GPUShaderProgram& program)
    {
        DestroyProgramPipelines(r, program);
        if (program.vertexShader)
        {
            vkDestroyShaderModule(r.device, program.vertexShader, nullptr);
            program.vertexShader = VK_NULL_HANDLE;
        }
        if (program.pixelShader)
        {
            vkDestroyShaderModule(r.device, program.pixelShader, nullptr);
            program.pixelShader = VK_NULL_HANDLE;
        }
    }

    static void DestroyGPUMesh(Renderer& r, GPUMesh& mesh)
    {
        DestroyBuffer(r, mesh.vertexBuffer, mesh.vertexMemory);
        DestroyBuffer(r, mesh.indexBuffer, mesh.indexMemory);
    }

    // Caches keyed by asset handles, which mean nothing once the asset system is
    // cleared. Textures and material sets are keyed by file path and survive.
    static void DestroyHandleKeyedCaches(Renderer& r)
    {
        for (auto& pair : r.gpuMeshes)
            DestroyGPUMesh(r, pair.second);
        r.gpuMeshes.clear();
        for (auto& pair : r.gpuModelMeshes)
            DestroyGPUMesh(r, pair.second);
        r.gpuModelMeshes.clear();
        for (auto& pair : r.gpuShaders)
            DestroyGPUShaderProgram(r, pair.second);
        r.gpuShaders.clear();
    }

    // After a preload: material sets the new assets didn't use, and textures no
    // remaining set samples. The GPU must be idle.
    static void EvictUnusedTextures(Renderer& r)
    {
        size_t evictedSets = 0;
        for (auto it = r.gpuMaterialSets.begin(); it != r.gpuMaterialSets.end();)
        {
            if (it->second.usedStamp == r.cacheStamp)
            {
                ++it;
                continue;
            }
            if (it->second.set)
                vkFreeDescriptorSets(r.device, r.descriptorPool, 1, &it->second.set);
            it = r.gpuMaterialSets.erase(it);
            ++evictedSets;
        }
        std::unordered_set<std::string> used;
        for (const auto& [key, entry] : r.gpuMaterialSets)
            used.insert(entry.textureKeys.begin(), entry.textureKeys.end());
        size_t evictedTextures = 0;
        for (auto it = r.gpuTextures.begin(); it != r.gpuTextures.end();)
        {
            if (used.count(it->first))
            {
                ++it;
                continue;
            }
            DestroyGPUTexture(r, it->second);
            it = r.gpuTextures.erase(it);
            ++evictedTextures;
        }
        if (evictedSets || evictedTextures)
            EngineLogf("Renderer: released %zu texture(s) and %zu material set(s) the new level doesn't use.", evictedTextures, evictedSets);
    }

    void RendererPreloadAssets(Renderer& r, const AssetSystem& assets)
    {
        KES_ZONE_FN(RENDER);
        if (!r.fatalError.empty() || r.frameActive || !r.device)
            return;
        const uint64_t startTicks = SDL_GetPerformanceCounter();
        const size_t texturesBefore = r.gpuTextures.size();

        const bool generationChanged = r.assetGeneration != assets.GetGeneration();
        if (generationChanged)
        {
            vkDeviceWaitIdle(r.device);
            DestroyHandleKeyedCaches(r);
            r.assetGeneration = assets.GetGeneration();
        }
        ++r.cacheStamp;

        BeginUploadBatch(r);
        size_t meshCount = 0;
        for (MeshHandle handle = 1; handle < assets.GetMeshCount(); ++handle)
            meshCount += GetOrUploadMesh(r, handle, assets) ? 1 : 0;
        for (ModelHandle handle = 1; handle < assets.GetModelCount(); ++handle)
        {
            const KModelData* model = assets.GetModel(handle);
            for (uint32_t index = 0; model && index < static_cast<uint32_t>(model->meshes.size()); ++index)
                meshCount += GetOrUploadModelMesh(r, handle, index, assets) ? 1 : 0;
        }
        GetMaterialSet(r, nullptr);
        for (bool doubleSided : { false, true })
        {
            for (bool transparent : { false, true })
                GetOrCreateMeshPipelineVariant(r, r.meshDefaultProgram, false, doubleSided, transparent);
        }
        for (MaterialHandle handle = 1; handle < assets.GetMaterialCount(); ++handle)
        {
            const MaterialData* material = assets.GetMaterial(handle);
            if (!material)
                continue;
            GetMaterialSet(r, material);
            GPUShaderProgram* program = &r.meshDefaultProgram;
            if (material->shader != 0)
            {
                if (GPUShaderProgram* custom = GetOrCompileShaderProgram(r, material->shader, assets))
                    program = custom;
            }
            GetOrCreateMeshPipelineVariant(r, *program, false, IsDoubleSidedMaterial(material), IsTransparentMaterial(material));
        }
        SubmitUploadBatch(r);

        if (generationChanged)
            EvictUnusedTextures(r);
        const double ms = static_cast<double>(SDL_GetPerformanceCounter() - startTicks) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency());
        EngineLogf("Renderer preload: %zu mesh(es), %zu new texture(s), %zu kept, %.1f ms.", meshCount,
            r.gpuTextures.size() > texturesBefore ? r.gpuTextures.size() - texturesBefore : size_t(0),
            (std::min)(texturesBefore, r.gpuTextures.size()), ms);
    }

    static void DestroyRendererAssetCaches(Renderer& r)
    {
        KES_ZONE_FN(RENDER);
        render::InvalidateShadowCache(r.frame.shadowCache);
        render::InvalidateDecalAtlas(r.frame.decalAtlas);
        // Nothing here may be in flight: callers only invoke this outside of an
        // active frame (asset-generation change, or full shutdown).
        DestroyMaterialSets(r);
        for (auto& pair : r.gpuTextures)
            DestroyGPUTexture(r, pair.second);
        r.gpuTextures.clear();

        for (auto& pair : r.gpuMeshes)
            DestroyGPUMesh(r, pair.second);
        r.gpuMeshes.clear();

        for (auto& pair : r.gpuModelMeshes)
            DestroyGPUMesh(r, pair.second);
        r.gpuModelMeshes.clear();

        for (auto& pair : r.gpuShaders)
            DestroyGPUShaderProgram(r, pair.second);
        r.gpuShaders.clear();
    }

    // Command pool / synchronization
    static bool CreateCommandObjects(Renderer& r)
    {
        VkCommandPoolCreateInfo poolInfo = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = r.graphicsQueueFamily;
        VK_CHECK_RET(vkCreateCommandPool(r.device, &poolInfo, nullptr, &r.commandPool), "vkCreateCommandPool", false);

        VkCommandPoolCreateInfo transferPoolInfo = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        transferPoolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        transferPoolInfo.queueFamilyIndex = r.graphicsQueueFamily;
        VK_CHECK_RET(vkCreateCommandPool(r.device, &transferPoolInfo, nullptr, &r.transferCommandPool), "vkCreateCommandPool (transfer)", false);

        for (FrameResources& frame : r.frames)
        {
            VkCommandBufferAllocateInfo allocInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
            allocInfo.commandPool = r.commandPool;
            allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount = 1;
            VK_CHECK_RET(vkAllocateCommandBuffers(r.device, &allocInfo, &frame.commandBuffer), "vkAllocateCommandBuffers", false);

            VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
            VK_CHECK_RET(vkCreateSemaphore(r.device, &semInfo, nullptr, &frame.imageAvailableSemaphore), "vkCreateSemaphore (imageAvailable)", false);

            VkFenceCreateInfo fenceInfo = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
            fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT; // start signaled so the first frames do not block
            VK_CHECK_RET(vkCreateFence(r.device, &fenceInfo, nullptr, &frame.inFlightFence), "vkCreateFence", false);
        }

        r.frameIndex = 0;
        r.commandBuffer = r.frames[0].commandBuffer;
        r.uboDescriptorSet = r.frames[0].uboDescriptorSet;
        r.skyDescriptorSet = r.frames[0].skyDescriptorSet;
        return true;
    }

    // Init / shutdown / resize
    // Debug draw pipelines (debug_draw.slang): DebugVertex input, premultiplied alpha, no depth attachment.
    static bool CreateDebugPipelines(Renderer& r)
    {
        r.debugVS = CreateShaderModuleFromBinary(r, kEngineShaderDebugDraw, ShaderStage::Vertex);
        r.debugPS = r.debugVS ? CreateShaderModuleFromBinary(r, kEngineShaderDebugDraw, ShaderStage::Pixel) : VK_NULL_HANDLE;
        if (!r.debugVS || !r.debugPS)
            return false;

        VkPipelineShaderStageCreateInfo stages[2] = {};
        stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = r.debugVS;
        stages[0].pName = "main";
        stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = r.debugPS;
        stages[1].pName = "main";

        VkVertexInputBindingDescription binding = { 0, sizeof(DebugVertex), VK_VERTEX_INPUT_RATE_VERTEX };
        VkVertexInputAttributeDescription attributes[2] = {};
        attributes[0] = { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<uint32_t>(offsetof(DebugVertex, x)) };
        attributes[1] = { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, static_cast<uint32_t>(offsetof(DebugVertex, color)) };
        VkPipelineVertexInputStateCreateInfo vertexInput = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 2;
        vertexInput.pVertexAttributeDescriptions = attributes;

        VkPipelineInputAssemblyStateCreateInfo inputAssembly = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
        VkPipelineViewportStateCreateInfo viewportState = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rasterizer = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.cullMode = VK_CULL_MODE_NONE;
        rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
        rasterizer.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo depthStencil = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };

        VkPipelineColorBlendAttachmentState blendAttachment = {};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blendAttachment.blendEnable = VK_TRUE;
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
        VkPipelineColorBlendStateCreateInfo colorBlend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
        colorBlend.attachmentCount = 1;
        colorBlend.pAttachments = &blendAttachment;

        const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dynamicState = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates = dynamicStates;

        VkGraphicsPipelineCreateInfo pipelineInfo = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = r.debugPipelineLayout;
        pipelineInfo.renderPass = r.backbufferRenderPass;

        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        VK_CHECK_RET(vkCreateGraphicsPipelines(r.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &r.debugLinePipeline), "vkCreateGraphicsPipelines (debug lines)", false);
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VK_CHECK_RET(vkCreateGraphicsPipelines(r.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &r.debugTrianglePipeline), "vkCreateGraphicsPipelines (debug triangles)", false);
        return true;
    }

    static VkDescriptorSet AllocateSampledImageDescriptorSet(Renderer& r, VkImageView view, VkDescriptorSetLayout layout)
    {
        VkDescriptorSet set = AllocateDescriptorSet(r, layout);
        if (!set)
            return VK_NULL_HANDLE;
        VkDescriptorImageInfo imageInfo = {};
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = view;
        VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(r.device, 1, &write, 0, nullptr);
        return set;
    }

    bool RendererInit(Renderer& r, SDL_Window* window, const NativeRenderSurface* native, const AppConfig& config)
    {
        r.windowWidth = config.windowWidth;
        r.windowHeight = config.windowHeight;
        r.renderWidth = config.renderWidth;
        r.renderHeight = config.renderHeight;
        r.preservePresentationAspect = config.preservePresentationAspect;
        r.preferIntegerPresentationScale = config.preferIntegerPresentationScale;
        r.vsync = config.vsync;

        // Order matters: immutable samplers before the set layouts, render passes
        // before targets and pipelines, command pools before any upload.
        bool ok = CreateInstance(r, window, native) && SelectPhysicalDevice(r) && CreateLogicalDevice(r) && ChooseDepthFormats(r);
        if (ok)
            r.msaaSamples = ChooseMsaaSamples(r, r.options.msaaSamples);
        ok = ok && CreateSamplers(r) && CreateDescriptorSetLayouts(r) && CreatePipelineLayouts(r) && CreateDescriptorPool(r) &&
            CreateUboDescriptorSets(r) && CreateCommandObjects(r) && CreateSceneRenderPasses(r) && CreateShadowRenderPass(r) &&
            CreateExposureBuffers(r) && CreateRenderTargets(r) && CreateMeshPrograms(r) && CreateSkyPipeline(r) && CreateTonemapPipeline(r) &&
            CreateUiPipeline(r) && CreateConstantBuffers(r) && CreateWhiteTexture(r) &&
            CreateShadowArray(r, r.dummyShadows, 1, 1, false);
        if (ok)
            CreateShadowTargets(r); // non-fatal: shadows stay off on failure
        if (ok)
        {
            CreatePostAAPipelines(r); // non-fatal: post AA stays off on failure
            CreatePostAATargets(r);
            CreatePostProcessPipelines(r); // non-fatal as well
            CreateBloomTargets(r);
            CreateScreenSpacePipelines(r); // non-fatal
            CreateScreenSpaceTargets(r);
        }
        if (ok)
        {
            r.uiWhiteDescriptorSet = AllocateTextureDescriptorSet(r, r.whiteTexture.view, r.uiTexSetLayout);
            ok = r.uiWhiteDescriptorSet != VK_NULL_HANDLE;
        }
        if (ok)
        {
            // Non-fatal: RenderDebug draws nothing without them.
            if (CreateDebugPipelines(r))
                r.debugNoDepthDescriptorSet = AllocateSampledImageDescriptorSet(r, r.whiteTexture.view, r.debugSetLayout);
            else
                EngineLog("Debug draw pipelines unavailable; RenderDebug is disabled.");
        }
        if (!ok)
        {
            RendererShutdown(r);
            return false;
        }

#if KES_PROFILE_GPU
        // Records and submits a few one-off command buffers on the graphics queue
        // to calibrate GPU timestamps; the frame command buffer is reset before use.
        r.gpuProfiler = TracyVkContext(r.physicalDevice, r.device, r.graphicsQueue, r.commandBuffer);
        TracyVkContextName(r.gpuProfiler, "Vulkan", 6);
#endif

        EngineLogf("Renderer initialized successfully (Vulkan). window=%dx%d render=%dx%d, MSAA %dx, shadow format %s.",
            r.windowWidth, r.windowHeight, r.renderWidth, r.renderHeight, static_cast<int>(r.msaaSamples),
            r.shadowFormat == VK_FORMAT_D32_SFLOAT ? "D32" : "D16");
        return true;
    }

    bool RendererResize(Renderer& r, int width, int height)
    {
        KES_ZONE_FN(RENDER);
        if (!r.device || width <= 0 || height <= 0)
            return false;

        r.windowWidth = width;
        r.windowHeight = height;

        vkDeviceWaitIdle(r.device);
        DestroySwapchainObjects(r);

        if (CreateRenderTargets(r))
            return true;
        r.swapchainNeedsRecreate = true; // e.g. zero-size window; retried at frame start
        return false;
    }

    bool RendererSetRenderResolution(Renderer& r, int width, int height)
    {
        KES_ZONE_FN(RENDER);
        if (!r.device || width <= 0 || height <= 0)
            return false;
        if (width == r.renderWidth && height == r.renderHeight)
            return true;

        r.renderWidth = width;
        r.renderHeight = height;

        vkDeviceWaitIdle(r.device);
        DestroySceneTargets(r);
        if (CreateSceneTargets(r))
            return true;
        r.swapchainNeedsRecreate = true;
        return false;
    }

    void RendererSetVSync(Renderer& r, bool enabled)
    {
        if (r.vsync == enabled)
            return;
        r.vsync = enabled;
        r.swapchainNeedsRecreate = true; // present mode is a swapchain property
    }

    void RendererSetGraphicsOptions(Renderer& r, const GraphicsOptions& options)
    {
        if (r.frameActive)
        {
            r.deferredOptions = options;
            r.hasDeferredOptions = true;
            return;
        }

        const GraphicsOptions previous = r.options;
        r.options = options;
        if (!r.device || previous == options)
            return;

        vkDeviceWaitIdle(r.device);
        const VkSampleCountFlagBits samples = ChooseMsaaSamples(r, options.msaaSamples);
        if (samples != r.msaaSamples)
        {
            // Every scene pipeline is tied to the render pass's sample count.
            DestroySceneTargets(r);
            DestroyProgramPipelines(r, r.meshDefaultProgram);
            DestroyProgramPipelines(r, r.particleProgram);
            for (auto& [handle, program] : r.gpuShaders)
                DestroyProgramPipelines(r, program);
            if (r.skyPipeline)
            {
                vkDestroyPipeline(r.device, r.skyPipeline, nullptr);
                r.skyPipeline = VK_NULL_HANDLE;
            }
            DestroySceneRenderPasses(r);
            r.msaaSamples = samples;
            if (!CreateSceneRenderPasses(r) || !CreateSceneTargets(r) || !CreateSkyPipeline(r))
                EngineLog("Recreating the scene pass for the new MSAA setting failed.");
        }
        else
        {
            if (previous.postAntiAliasing != options.postAntiAliasing)
            {
                DestroyPostAATargets(r);
                CreatePostAATargets(r);
            }
            if (previous.bloom != options.bloom)
            {
                DestroyBloomTargets(r);
                CreateBloomTargets(r);
            }
            if (previous.ambientOcclusion != options.ambientOcclusion || previous.contactShadows != options.contactShadows ||
                previous.screenSpaceReflections != options.screenSpaceReflections || previous.depthOfField != options.depthOfField ||
                previous.motionBlur != options.motionBlur ||
                (previous.postAntiAliasing == PostAntiAliasing::TAA) != (options.postAntiAliasing == PostAntiAliasing::TAA))
            {
                DestroyScreenSpaceTargets(r);
                CreateScreenSpaceTargets(r);
            }
        }
        if (previous.shadowQuality != options.shadowQuality)
            CreateShadowTargets(r);
        if (previous.anisotropy != options.anisotropy)
        {
            DestroyMaterialSets(r);
            CreateMaterialSampler(r);
        }
        static const char* const kPostAANames[] = { "off", "FXAA", "CMAA2", "TAA" };
        EngineLogf("Graphics options: MSAA %dx, post AA %s, bloom %s, shadows %d, anisotropy %dx.", static_cast<int>(r.msaaSamples),
            kPostAANames[static_cast<int>(r.taaPipeline && options.postAntiAliasing == PostAntiAliasing::TAA ? PostAntiAliasing::TAA : r.postAA)], r.bloomLevelCount > 0 ? "on" : "off", static_cast<int>(options.shadowQuality),
            std::clamp(options.anisotropy, 1, 16));
    }

    // Per-draw dynamic constant writes
    // Writes only what the shader reads: the two matrices, the skin info and the
    // skin matrices that are actually used. ModelCBData is ~8 KB because of the
    // 128-matrix skin palette, too much to copy for every static mesh draw.
    static VkDeviceSize ModelConstantsSize(uint32_t skinMatrixCount)
    {
        return offsetof(render::ModelCBData, skinMatrices) + static_cast<VkDeviceSize>(skinMatrixCount) * 16u * sizeof(float);
    }

    static VkDeviceSize WriteModelConstants(Renderer& r, const Matrix4& wvp, const Matrix4& world, const float* skinMatrices, uint32_t skinMatrixCount,
        bool receiveDecals = true)
    {
        GPUDynamicRingBuffer& ring = r.frames[r.frameIndex].modelCBRing;
        const VkDeviceSize offset = AcquireDynamicSlot(ring, ModelConstantsSize(skinMatrixCount));
        uint8_t* dst = ring.mapped + offset;
        std::memcpy(dst + offsetof(render::ModelCBData, worldViewProj), wvp.m, sizeof(wvp.m));
        std::memcpy(dst + offsetof(render::ModelCBData, world), world.m, sizeof(world.m));
        if (skinMatrices && skinMatrixCount > 0)
            std::memcpy(dst + offsetof(render::ModelCBData, skinMatrices), skinMatrices, skinMatrixCount * 16u * sizeof(float));
        const float skinInfo[4] = { skinMatrixCount > 0 ? 1.0f : 0.0f, static_cast<float>(skinMatrixCount), receiveDecals ? 0.0f : 1.0f, 0.0f };
        std::memcpy(dst + offsetof(render::ModelCBData, skinInfo), skinInfo, sizeof(skinInfo));
        return offset;
    }

    static VkDeviceSize WriteMaterialConstants(Renderer& r, const MaterialData* material, uint32_t textureFlags)
    {
        const render::MaterialCBData cb = render::BuildMaterialConstants(material, textureFlags);
        GPUDynamicRingBuffer& ring = r.frames[r.frameIndex].materialCBRing;
        const VkDeviceSize offset = AcquireDynamicSlot(ring, sizeof(cb));
        std::memcpy(ring.mapped + offset, &cb, sizeof(cb));
        return offset;
    }

    // Viewports (negative-height trick: makes Vulkan's screen-space Y and
    // depth-range conventions match D3D11's, so the shared camera/projection
    // math, shadow matrices and every clip-space computation need no changes)

    static VkViewport BuildPresentationViewport(const Renderer& r)
    {
        VkViewport vp = {};
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;

        if (r.windowWidth <= 0 || r.windowHeight <= 0 || r.renderWidth <= 0 || r.renderHeight <= 0)
            return vp;

        float targetWidth = static_cast<float>(r.windowWidth);
        float targetHeight = static_cast<float>(r.windowHeight);

        if (r.preservePresentationAspect)
        {
            const float scaleX = static_cast<float>(r.windowWidth) / static_cast<float>(r.renderWidth);
            const float scaleY = static_cast<float>(r.windowHeight) / static_cast<float>(r.renderHeight);
            float scale = scaleX < scaleY ? scaleX : scaleY;

            if (r.preferIntegerPresentationScale && scale >= 1.0f)
                scale = static_cast<float>(static_cast<int>(scale));

            targetWidth = static_cast<float>(r.renderWidth) * scale;
            targetHeight = static_cast<float>(r.renderHeight) * scale;
            if (targetWidth < 1.0f) targetWidth = 1.0f;
            if (targetHeight < 1.0f) targetHeight = 1.0f;
        }

        const float topLeftX = (static_cast<float>(r.windowWidth) - targetWidth) * 0.5f;
        const float topLeftY = (static_cast<float>(r.windowHeight) - targetHeight) * 0.5f;

        vp.x = topLeftX;
        vp.y = topLeftY + targetHeight; // flipped
        vp.width = targetWidth;
        vp.height = -targetHeight;
        return vp;
    }

    static void BuildClearColor(const Scene& sceneObj, float outColor[4])
    {
        outColor[0] = 0.07f;
        outColor[1] = 0.06f;
        outColor[2] = 0.10f;
        outColor[3] = 1.0f;

        const FogSettings& fog = sceneObj.GetFog();
        if (fog.active)
        {
            outColor[0] = fog.color[0];
            outColor[1] = fog.color[1];
            outColor[2] = fog.color[2];
            return;
        }

        const SkySettings& sky = sceneObj.GetSky();
        if (!sky.active)
            return;

        for (int i = 0; i < 3; ++i)
            outColor[i] = sky.horizonColor[i] * 0.65f + sky.bottomColor[i] * 0.35f;
    }

    static void RenderSkyBackground(Renderer& r, const Camera& camera, const Scene& sceneObj)
    {
        if (sceneObj.GetFog().active || !sceneObj.GetSky().active)
            return;

        const float aspect = static_cast<float>(r.renderWidth) / static_cast<float>(r.renderHeight);
        const render::SkyCBData skyCB = render::BuildSkyConstants(sceneObj.GetSky(), camera, aspect, r.skyCube.view != VK_NULL_HANDLE);
        std::memcpy(r.frames[r.frameIndex].skyCBMapped, &skyCB, sizeof(skyCB));

        vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.skyPipeline);
        vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.skyPipelineLayout, 0, 1, &r.skyDescriptorSet, 0, nullptr);
        vkCmdDraw(r.commandBuffer, 3, 1, 0, 0);
    }

    // Frame lifecycle

    // Starts recording this frame's command buffer the first time any render
    // call is made (D3D11's immediate context has no explicit "begin frame").
    static void BeginFrameIfNeeded(Renderer& r)
    {
        if (r.frameActive || !r.fatalError.empty())
            return;

        KES_ZONE_FN(RENDER);
        FrameResources& frame = r.frames[r.frameIndex];
        {
            // Time blocked here = CPU waiting on the GPU (or on vsync).
            KES_ZONE(RENDER, "Wait for GPU (in-flight fence)");
            if (!CheckGpuResult(r, vkWaitForFences(r.device, 1, &frame.inFlightFence, VK_TRUE, UINT64_MAX), "vkWaitForFences"))
                return;

            // Under vsync, running a frame ahead only makes the CPU wait in bursts
            // (alternating ~0 ms and two refresh intervals), and the uneven frame
            // deltas show up as judder. Wait for the previous frame too, so vsync
            // gets one frame in flight; without vsync frames overlap for throughput.
            if (r.vsync)
            {
                const FrameResources& previous = r.frames[(r.frameIndex + kMaxFramesInFlight - 1) % kMaxFramesInFlight];
                if (!CheckGpuResult(r, vkWaitForFences(r.device, 1, &previous.inFlightFence, VK_TRUE, UINT64_MAX), "vkWaitForFences"))
                    return;
            }
        }
        vkResetFences(r.device, 1, &frame.inFlightFence);

        // The fence wait above means every frame before frameNumber - (kMaxFramesInFlight - 1)
        // has finished on the GPU, so UI textures released by then are unused.
        if (!r.retiredUiTextures.empty())
        {
            auto finished = [&r](const RetiredUiTexture& retired)
            { return retired.lastUsableFrame + kMaxFramesInFlight <= r.frameNumber; };
            for (RetiredUiTexture& retired : r.retiredUiTextures)
            {
                if (finished(retired))
                    DestroyGPUTexture(r, retired.texture);
            }
            r.retiredUiTextures.erase(std::remove_if(r.retiredUiTextures.begin(), r.retiredUiTextures.end(), finished),
                r.retiredUiTextures.end());
        }
        if (!r.retiredMeshes.empty())
        {
            auto finished = [&r](const RetiredMesh& retired)
            { return retired.lastUsableFrame + kMaxFramesInFlight <= r.frameNumber; };
            for (RetiredMesh& retired : r.retiredMeshes)
            {
                if (finished(retired))
                    DestroyGPUMesh(r, retired.mesh);
            }
            r.retiredMeshes.erase(std::remove_if(r.retiredMeshes.begin(), r.retiredMeshes.end(), finished), r.retiredMeshes.end());
        }

        r.commandBuffer = frame.commandBuffer;
        r.uboDescriptorSet = frame.uboDescriptorSet;
        r.skyDescriptorSet = frame.skyDescriptorSet;

        vkResetCommandBuffer(r.commandBuffer, 0);
        VkCommandBufferBeginInfo beginInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        vkBeginCommandBuffer(r.commandBuffer, &beginInfo);

#if KES_PROFILE_GPU
        {
            // Reads back finished queries; must be outside a render pass.
            KES_ZONE(GPU, "Collect GPU timestamps");
            TracyVkCollect(r.gpuProfiler, r.commandBuffer);
        }
#endif

        r.frames[r.frameIndex].modelCBRing.cursor = 0;
        r.frames[r.frameIndex].materialCBRing.cursor = 0;
        r.frameActive = true;
        r.haveSwapchainImage = false;
    }

    // Redundant-state filter for consecutive draws.
    struct DrawState
    {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkBuffer vertexBuffer = VK_NULL_HANDLE;
        VkBuffer indexBuffer = VK_NULL_HANDLE;
        const MaterialData* material = nullptr;
        bool haveMaterial = false;
        VkDeviceSize materialOffset = 0;
        VkDescriptorSet materialSet = VK_NULL_HANDLE;
    };

    static void DrawGPUMesh(Renderer& r, DrawState& state, const GPUMesh& gpuMesh, uint32_t firstIndex, uint32_t indexCount,
        VkDeviceSize modelOffset)
    {
        const uint32_t dynamicOffsets[2] = { static_cast<uint32_t>(modelOffset), static_cast<uint32_t>(state.materialOffset) };
        VkDescriptorSet sets[2] = { r.uboDescriptorSet, state.materialSet };
        vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.meshPipelineLayout, 0, 2, sets, 2, dynamicOffsets);

        if (gpuMesh.vertexBuffer != state.vertexBuffer)
        {
            const VkDeviceSize vertexOffset = 0;
            vkCmdBindVertexBuffers(r.commandBuffer, 0, 1, &gpuMesh.vertexBuffer, &vertexOffset);
            state.vertexBuffer = gpuMesh.vertexBuffer;
        }
        if (gpuMesh.indexBuffer)
        {
            if (gpuMesh.indexBuffer != state.indexBuffer)
            {
                vkCmdBindIndexBuffer(r.commandBuffer, gpuMesh.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                state.indexBuffer = gpuMesh.indexBuffer;
            }
            vkCmdDrawIndexed(r.commandBuffer, indexCount, 1, firstIndex, 0, 0);
        }
        else
        {
            vkCmdDraw(r.commandBuffer, indexCount, 1, firstIndex, 0);
        }
    }

    // Draws one scene object with `viewProj` (camera or shadow view), culled against `frustum`.
    enum class MeshPass
    {
        Scene,
        Shadow,
        Prepass,
    };

    static void DrawSceneObject(Renderer& r, DrawState& state, const DrawItem& item, const Matrix4& viewProj, const render::Frustum& frustum,
        const AssetSystem& assets, MeshPass pass, bool wireframe, bool transparent)
    {
        if (item.occluded && pass != MeshPass::Shadow)
            return;
        if ((!item.skinned || item.boundsRadius > 0.0f) && !render::SphereInFrustum(frustum, item.boundsCenter, item.boundsRadius))
            return;
        const SceneObject& obj = *item.object;

        VkPipeline pipeline = r.shadowProgram.pipelines[0];
        if (pass == MeshPass::Prepass)
            pipeline = r.prepassProgram.pipelines[IsDoubleSidedMaterial(item.material) ? 1 : 0];
        else if (pass == MeshPass::Scene)
        {
            GPUShaderProgram* program = &r.meshDefaultProgram;
            if (item.material && item.material->shader != 0)
            {
                if (GPUShaderProgram* custom = GetOrCompileShaderProgram(r, item.material->shader, assets))
                    program = custom;
            }
            pipeline = GetOrCreateMeshPipelineVariant(r, *program, wireframe, IsDoubleSidedMaterial(item.material), transparent);
        }
        if (!pipeline)
            return;
        if (pipeline != state.pipeline)
        {
            vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            state.pipeline = pipeline;
        }

        // Material constants and textures are identical for every draw of a material.
        if (!state.haveMaterial || item.material != state.material)
        {
            const GPUMaterialSet& materialSet = GetMaterialSet(r, item.material);
            state.materialSet = materialSet.set;
            state.materialOffset = WriteMaterialConstants(r, item.material, materialSet.textureFlags);
            state.material = item.material;
            state.haveMaterial = true;
        }
        if (!state.materialSet)
            return;

        // Skinned: glTF semantics, the skin matrices already place the mesh, so the mesh node's
        // own transform doesn't apply. Not culled (the bind-pose bounds don't cover the animation).
        const Matrix4 worldViewProj = render::MatrixMultiply(item.world, viewProj);
        const uint32_t matrixCount = item.skinned ? std::min<uint32_t>(obj.skinMatrixCount, SceneObject::MaxSkinMatrices) : 0u;
        const VkDeviceSize modelOffset = WriteModelConstants(r, worldViewProj, item.world,
            item.skinned ? obj.skinMatrices.data() : nullptr, matrixCount, obj.receiveDecals);
        DrawGPUMesh(r, state, *item.mesh, item.firstIndex, item.indexCount, modelOffset);
    }

    // Makes room for every draw of this frame before the first one is recorded,
    // counting each object as if no view culled it.
    static bool ReserveDynamicConstants(Renderer& r)
    {
        FrameResources& frame = r.frames[r.frameIndex];
        VkDeviceSize modelBytes = 0;
        VkDeviceSize materialBytes = 0;
        const auto add = [&](const DrawItem& item, VkDeviceSize views)
        {
            const SceneObject& obj = *item.object;
            const uint32_t skinCount = item.skinned ? std::min<uint32_t>(obj.skinMatrixCount, SceneObject::MaxSkinMatrices) : 0u;
            modelBytes += views * AlignUp(ModelConstantsSize(skinCount), frame.modelCBRing.alignment);
            materialBytes += views * AlignUp(sizeof(render::MaterialCBData), frame.materialCBRing.alignment);
        };
        const VkDeviceSize shadowViews = r.frame.shadowViews.size();
        const VkDeviceSize cameraViews = r.prepassThisFrame ? 2 : 1;
        for (const DrawItem& item : r.opaqueDrawItems)
            add(item, cameraViews + (CastsShadows(item.material) ? shadowViews : 0));
        for (const DrawItem& item : r.transparentDrawItems)
            add(item, 1);
        const VkDeviceSize particleDraws = r.particleGeometry.draws.size();
        modelBytes += particleDraws * AlignUp(ModelConstantsSize(0), frame.modelCBRing.alignment);
        materialBytes += particleDraws * AlignUp(sizeof(render::MaterialCBData), frame.materialCBRing.alignment);

        if (EnsureDynamicRingCapacity(r, frame.modelCBRing, modelBytes, frame.uboDescriptorSet, 1) &&
            EnsureDynamicRingCapacity(r, frame.materialCBRing, materialBytes, frame.uboDescriptorSet, 2))
            return true;

        if (r.fatalError.empty())
            r.fatalError = "Out of memory for the per-draw constants";
        return false;
    }

    static bool UploadParticleGeometry(Renderer& r, const render::ParticleGeometry& geometry)
    {
        FrameResources& frame = r.frames[r.frameIndex];
        const VkDeviceSize vertexBytes = geometry.vertices.size() * sizeof(ParticleVertex);
        const VkDeviceSize indexBytes = geometry.indices.size() * sizeof(uint32_t);
        if (!EnsureStreamBuffer(r, frame.particleVertices, vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
            !EnsureStreamBuffer(r, frame.particleIndices, indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
            return false;
        std::memcpy(frame.particleVertices.mapped, geometry.vertices.data(), static_cast<size_t>(vertexBytes));
        std::memcpy(frame.particleIndices.mapped, geometry.indices.data(), static_cast<size_t>(indexBytes));
        return true;
    }

    // Inside the scene pass, after the transparent meshes; set 2 is already bound.
    static void DrawParticles(Renderer& r, const AssetSystem& assets)
    {
        FrameResources& frame = r.frames[r.frameIndex];
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(r.commandBuffer, 0, 1, &frame.particleVertices.buffer, &zero);
        vkCmdBindIndexBuffer(r.commandBuffer, frame.particleIndices.buffer, 0, VK_INDEX_TYPE_UINT32);
        VkPipeline bound = VK_NULL_HANDLE;
        for (const render::ParticleDraw& draw : r.particleGeometry.draws)
        {
            VkPipeline pipeline = GetParticlePipeline(r, draw.blend);
            if (!pipeline)
                continue;
            if (pipeline != bound)
            {
                vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                bound = pipeline;
            }
            const MaterialData* material = assets.GetMaterial(draw.material);
            const GPUMaterialSet& materialSet = GetMaterialSet(r, material);
            if (!materialSet.set)
                continue;
            const VkDeviceSize materialOffset = WriteMaterialConstants(r, material, materialSet.textureFlags);

            GPUDynamicRingBuffer& ring = frame.modelCBRing;
            const VkDeviceSize modelOffset = AcquireDynamicSlot(ring, ModelConstantsSize(0));
            uint8_t* dst = ring.mapped + modelOffset;
            const Matrix4 identity = render::MatrixIdentity();
            std::memcpy(dst + offsetof(render::ModelCBData, worldViewProj), r.frame.viewProj.m, sizeof(identity.m));
            std::memcpy(dst + offsetof(render::ModelCBData, world), identity.m, sizeof(identity.m));
            float skinInfo[4];
            render::ParticleDrawFlags(draw, skinInfo);
            std::memcpy(dst + offsetof(render::ModelCBData, skinInfo), skinInfo, sizeof(skinInfo));

            const uint32_t dynamicOffsets[2] = { static_cast<uint32_t>(modelOffset), static_cast<uint32_t>(materialOffset) };
            VkDescriptorSet sets[2] = { r.uboDescriptorSet, materialSet.set };
            vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.meshPipelineLayout, 0, 2, sets, 2, dynamicOffsets);
            vkCmdDrawIndexed(r.commandBuffer, draw.indexCount, 1, draw.firstIndex, 0, 0);
        }
    }

    static void RecordScreenSpaceLightingPass(Renderer& r, VkPipeline pipeline, VkFramebuffer framebuffer, VkDescriptorSet inputs,
        VkRenderPass renderPass = VK_NULL_HANDLE)
    {
        VkRenderPassBeginInfo passBegin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        passBegin.renderPass = renderPass ? renderPass : r.sslRenderPass;
        passBegin.framebuffer = framebuffer;
        passBegin.renderArea.extent = { static_cast<uint32_t>(r.renderWidth), static_cast<uint32_t>(r.renderHeight) };
        vkCmdBeginRenderPass(r.commandBuffer, &passBegin, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport viewport = BuildFlippedViewport(static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight));
        vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
        const VkRect2D scissor = { { 0, 0 }, passBegin.renderArea.extent };
        vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);
        vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const uint32_t dynamicOffsets[2] = { 0, 0 };
        const VkDescriptorSet sets[2] = { r.uboDescriptorSet, inputs };
        vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.sslPipelineLayout, 0, 2, sets, 2, dynamicOffsets);
        vkCmdDraw(r.commandBuffer, 3, 1, 0, 0);
        vkCmdEndRenderPass(r.commandBuffer);
    }

    // Depth + normal prepass of the opaque draws, then AO / contact shadows into `ssl`.
    static void RenderScreenSpaceLighting(Renderer& r, const AssetSystem& assets)
    {
        KES_ZONE(RENDER, "Screen-space lighting");
        {
            KES_VK_GPU_ZONE(r, "Depth prepass");
            VkClearValue clearValues[2] = {};
            clearValues[1].depthStencil = { 1.0f, 0 };
            VkRenderPassBeginInfo passBegin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
            passBegin.renderPass = r.prepassRenderPass;
            passBegin.framebuffer = r.prepassFramebuffer;
            passBegin.renderArea.extent = { static_cast<uint32_t>(r.renderWidth), static_cast<uint32_t>(r.renderHeight) };
            passBegin.clearValueCount = 2;
            passBegin.pClearValues = clearValues;
            vkCmdBeginRenderPass(r.commandBuffer, &passBegin, VK_SUBPASS_CONTENTS_INLINE);
            const VkViewport viewport = BuildFlippedViewport(static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight));
            vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
            const VkRect2D scissor = { { 0, 0 }, passBegin.renderArea.extent };
            vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);
            // Decals change the prepass normals too: their atlases and the linear sampler are in set 2.
            vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.meshPipelineLayout, 2, 1, &r.globalNoSslDescriptorSet, 0, nullptr);
            DrawState state;
            for (const DrawItem& item : r.opaqueDrawItems)
                DrawSceneObject(r, state, item, r.frame.viewProj, r.frame.frustum, assets, MeshPass::Prepass, false, false);
            vkCmdEndRenderPass(r.commandBuffer);
        }
        {
            KES_VK_GPU_ZONE(r, "AO + contact shadows");
            RecordScreenSpaceLightingPass(r, r.sslPipeline, r.sslRawFramebuffer, r.sslDescriptorSet);
            RecordScreenSpaceLightingPass(r, r.sslBlurPipeline, r.sslFramebuffer, r.sslBlurDescriptorSet);
        }
        if (r.ssrFramebuffer)
        {
            KES_VK_GPU_ZONE(r, "Reflections");
            if (!r.historyInitialized)
            {
                // Never written yet; the frame's constants keep reflections off until it is.
                const VkImageMemoryBarrier barrier = ColorImageBarrier(r.historyColor.image, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT);
                vkCmdPipelineBarrier(r.commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                    0, nullptr, 1, &barrier);
                r.historyInitialized = true;
            }
            RecordScreenSpaceLightingPass(r, r.ssrPipeline, r.ssrFramebuffer, r.ssrDescriptorSet, r.ssrRenderPass);
        }
    }

    // Scene color -> dst (history color, TAA history). Leaves both shader-readable.
    static void CopySceneColor(Renderer& r, GPUTexture& dst, bool& initialized)
    {
        KES_VK_GPU_ZONE(r, "History copy");
        VkImageMemoryBarrier before[2] = {
            ColorImageBarrier(r.sceneColorImage, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
            ColorImageBarrier(dst.image, initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)
        };
        vkCmdPipelineBarrier(r.commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, before);
        VkImageCopy region = {};
        region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.dstSubresource = region.srcSubresource;
        region.extent = { static_cast<uint32_t>(r.renderWidth), static_cast<uint32_t>(r.renderHeight), 1 };
        vkCmdCopyImage(r.commandBuffer, r.sceneColorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        VkImageMemoryBarrier after[2] = {
            ColorImageBarrier(r.sceneColorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT),
            ColorImageBarrier(dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)
        };
        vkCmdPipelineBarrier(r.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, after);
        initialized = true;
    }

    // An image sampled before its first write: UNDEFINED -> shader-readable once.
    static void EnsureShaderReadable(Renderer& r, GPUTexture& texture, bool& initialized)
    {
        if (initialized)
            return;
        const VkImageMemoryBarrier barrier = ColorImageBarrier(texture.image, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT);
        vkCmdPipelineBarrier(r.commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
            0, nullptr, 1, &barrier);
        initialized = true;
    }

    // TAA, depth of field and motion blur, in that order, each on a fresh copy
    // of the scene color. The first copy also feeds next frame's reflections.
    static void RecordSceneColorPasses(Renderer& r, bool copyForReflections)
    {
        const render::SceneCBData& cb = r.frame.scene;
        const bool taa = cb.taaParams[2] > 0.5f;
        const bool dof = cb.dofParams[3] > 0.5f;
        const bool motionBlur = cb.motionBlurParams[2] > 0.5f;
        if (!copyForReflections && !taa && !dof && !motionBlur)
            return;
        CopySceneColor(r, r.historyColor, r.historyInitialized);
        bool historyIsScene = true;
        if (taa)
        {
            KES_VK_GPU_ZONE(r, "TAA");
            EnsureShaderReadable(r, r.taaHistory, r.taaHistoryInitialized);
            RecordScreenSpaceLightingPass(r, r.taaPipeline, r.dofFramebuffer, r.taaDescriptorSet, r.ssrRenderPass);
            CopySceneColor(r, r.taaHistory, r.taaHistoryInitialized);
            r.taaHistoryValid = true;
            historyIsScene = false;
        }
        if (dof)
        {
            KES_VK_GPU_ZONE(r, "Depth of field");
            if (!historyIsScene)
                CopySceneColor(r, r.historyColor, r.historyInitialized);
            RecordScreenSpaceLightingPass(r, r.dofPipeline, r.dofFramebuffer, r.dofDescriptorSet, r.ssrRenderPass);
            historyIsScene = false;
        }
        if (motionBlur)
        {
            KES_VK_GPU_ZONE(r, "Motion blur");
            if (!historyIsScene)
                CopySceneColor(r, r.historyColor, r.historyInitialized);
            RecordScreenSpaceLightingPass(r, r.motionBlurPipeline, r.dofFramebuffer, r.dofDescriptorSet, r.ssrRenderPass);
        }
    }

    static void RenderShadowMaps(Renderer& r, const AssetSystem& assets)
    {
        if (r.frame.shadowViews.empty())
            return;
        KES_ZONE(RENDER, "Shadow maps");
        KES_VK_GPU_ZONE(r, "Shadows");

        const auto drawCasters = [&](const render::ShadowView& view)
        {
            // The light's frustum (far plane = range for local lights) culls casters.
            const render::Frustum frustum = render::ExtractFrustum(view.viewProj);
            DrawState state;
            for (const DrawItem& item : r.opaqueDrawItems)
            {
                if (CastsShadows(item.material))
                    DrawSceneObject(r, state, item, view.viewProj, frustum, assets, MeshPass::Shadow, false, false);
            }
        };

        VkClearValue clear = {};
        clear.depthStencil = { 1.0f, 0 };
        for (const render::ShadowView& view : r.frame.shadowViews)
        {
            if (!view.cascade || view.slice >= static_cast<int>(r.cascadeShadows.framebuffers.size()))
                continue;
            VkRenderPassBeginInfo passBegin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
            passBegin.renderPass = r.shadowRenderPass;
            passBegin.framebuffer = r.cascadeShadows.framebuffers[static_cast<size_t>(view.slice)];
            const uint32_t resolution = static_cast<uint32_t>(r.cascadeShadows.resolution);
            passBegin.renderArea.extent = { resolution, resolution };
            passBegin.clearValueCount = 1;
            passBegin.pClearValues = &clear;
            vkCmdBeginRenderPass(r.commandBuffer, &passBegin, VK_SUBPASS_CONTENTS_INLINE);

            const float size = static_cast<float>(resolution);
            const VkViewport viewport = BuildFlippedViewport(size, size);
            vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
            const VkRect2D scissor = { { 0, 0 }, passBegin.renderArea.extent };
            vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);
            drawCasters(view);
            vkCmdEndRenderPass(r.commandBuffer);
        }

        // Local tiles: one pass over the atlas that keeps the cached tiles;
        // each tile drawn now is cleared on its own first.
        if (r.localShadows.framebuffers.empty())
            return;
        bool passOpen = false;
        for (const render::ShadowView& view : r.frame.shadowViews)
        {
            if (view.cascade)
                continue;
            if (!passOpen)
            {
                VkRenderPassBeginInfo passBegin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
                passBegin.renderPass = r.shadowAtlasRenderPass;
                passBegin.framebuffer = r.localShadows.framebuffers[0];
                const uint32_t atlas = static_cast<uint32_t>(r.localShadows.resolution);
                passBegin.renderArea.extent = { atlas, atlas };
                vkCmdBeginRenderPass(r.commandBuffer, &passBegin, VK_SUBPASS_CONTENTS_INLINE);
                passOpen = true;
            }
            const VkRect2D tile = { { view.x, view.y }, { static_cast<uint32_t>(view.size), static_cast<uint32_t>(view.size) } };
            VkClearAttachment clearAttachment = {};
            clearAttachment.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            clearAttachment.clearValue = clear;
            const VkClearRect clearRect = { tile, 0, 1 };
            vkCmdClearAttachments(r.commandBuffer, 1, &clearAttachment, 1, &clearRect);

            VkViewport viewport = BuildFlippedViewport(static_cast<float>(view.size), static_cast<float>(view.size));
            viewport.x = static_cast<float>(view.x);
            viewport.y += static_cast<float>(view.y);
            vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
            vkCmdSetScissor(r.commandBuffer, 0, 1, &tile);
            drawCasters(view);
        }
        if (passOpen)
            vkCmdEndRenderPass(r.commandBuffer);
    }

    void RendererRenderScene(Renderer& r, const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets)
    {
        if (!r.fatalError.empty())
            return;

        if (r.assetGeneration != assets.GetGeneration())
        {
            // No pending command buffer may still reference the caches, and this
            // must run before BeginFrameIfNeeded records anything that uses them.
            KES_ZONE(RENDER, "Asset generation changed (device wait idle)");
            vkDeviceWaitIdle(r.device);
            DestroyRendererAssetCaches(r);
            r.assetGeneration = assets.GetGeneration();
        }

        // Swapchain/target recreation (resize, present mode change, out-of-date)
        // must happen before this frame's command buffer starts recording:
        // destroying targets the buffer already references invalidates it.
        if (r.swapchainNeedsRecreate && !r.frameActive)
        {
            KES_ZONE(RENDER, "Recreate swapchain");
            vkDeviceWaitIdle(r.device);
            DestroySwapchainObjects(r);
            if (CreateRenderTargets(r))
                r.swapchainNeedsRecreate = false;
        }
        if (!r.sceneFramebuffer || !r.swapchain)
            return; // targets unavailable (window minimized); retry next frame

        // Ambient environment, rebuilt when the sky (or flat ambient) changes.
        const uint64_t environmentKey = render::EnvironmentKey(scene, sceneObj, assets);
        const uint64_t skyCubeKey = render::SkyCubeKey(sceneObj, assets);
        const bool rebuildEnvironment = environmentKey != r.environment.key || !r.environmentMap.view;
        if (!r.frameActive && (rebuildEnvironment || skyCubeKey != r.skyCubeKey))
        {
            KES_ZONE(RENDER, "Build environment");
            vkDeviceWaitIdle(r.device); // the old cubes may still be sampled
            if (rebuildEnvironment)
            {
                render::BuildEnvironment(scene, sceneObj, assets, r.environment);
                UploadEnvironment(r);
            }
            if (skyCubeKey != r.skyCubeKey)
            {
                r.skyCubeKey = skyCubeKey;
                DestroyGPUTexture(r, r.skyCube);
                if (const EnvironmentFileData* file = render::ActiveEnvironmentFile(sceneObj, assets))
                    UploadSkyCube(r, *file);
            }
            UpdateSkyImageBindings(r);
        }
        if (!r.environmentMap.view)
            return;
        if (r.globalSetDirty && !r.frameActive)
        {
            vkDeviceWaitIdle(r.device);
            UpdateGlobalDescriptorSet(r);
        }

        const float aspect = static_cast<float>(r.renderWidth) / static_cast<float>(r.renderHeight);
        render::BuildFrameSetup(r.frame, scene, camera, sceneObj, aspect, r.options);
        r.frame.decalAtlas.blockCompressed = r.bcSupported;
        render::UpdateDecals(r.frame, assets);
        if (!r.frame.decalAtlas.uploads.empty() && !r.frameActive)
        {
            KES_ZONE(RENDER, "Decal atlas upload (device wait idle)");
            vkDeviceWaitIdle(r.device); // other tiles of the atlas may be sampled
            UploadDecalTiles(r);
        }
        render::ApplyEnvironment(r.environment, sceneObj, r.frame.scene);
        float unjitteredViewProj[16];
        std::memcpy(unjitteredViewProj, r.frame.scene.viewProj, sizeof(unjitteredViewProj));
        const bool taaActive = r.options.postAntiAliasing == PostAntiAliasing::TAA && r.taaDescriptorSet && r.dofFramebuffer;
        if (taaActive)
            render::ApplyTemporalJitter(r.frame, r.taaFrameIndex++, r.renderWidth, r.renderHeight);
        render::ScreenSpaceAvailability screenSpace;
        screenSpace.lighting = r.ssl.view != VK_NULL_HANDLE && !r.globalSetDirty;
        screenSpace.reflections = r.ssrFramebuffer != VK_NULL_HANDLE && r.historyValid;
        screenSpace.depthOfField = r.dofFramebuffer && r.dofPipeline;
        screenSpace.temporalAA = taaActive;
        screenSpace.temporalHistory = r.taaHistoryValid;
        screenSpace.motionBlur = r.dofFramebuffer && r.motionBlurPipeline;
        screenSpace.prevViewProj = r.havePrevViewProj ? r.prevViewProj : nullptr;
        render::SetScreenSpaceLighting(r.frame.scene, sceneObj.GetPostProcess(), r.options, r.renderWidth, r.renderHeight, screenSpace);
        std::memcpy(r.prevViewProj, unjitteredViewProj, sizeof(r.prevViewProj));
        r.havePrevViewProj = true;
        // Reflections need a history first, so the prepass and the copy run before they show.
        const PostProcessSettings& framePost = sceneObj.GetPostProcess();
        const bool reflectionsWanted = r.ssrFramebuffer && render::WantsScreenReflections(framePost, r.options);
        if (!reflectionsWanted)
            r.historyValid = false;
        r.prepassThisFrame = render::WantsDepthPrepass(r.frame.scene) || reflectionsWanted ||
            (r.options.depthPrepass && r.prepassFramebuffer);
        std::memcpy(r.debugViewProj, unjitteredViewProj, sizeof(r.debugViewProj));
        r.debugNearPlane = camera.nearPlane;
        r.debugFarPlane = camera.farPlane;
        if (!r.cascadeShadows.arrayView)
        {
            r.frame.scene.shadowParams[3] = 0.0f;
            r.frame.shadowViews.clear();
        }

        BeginFrameIfNeeded(r);
        if (!r.frameActive)
            return;
        std::memcpy(r.frames[r.frameIndex].sceneCBMapped, &r.frame.scene, sizeof(r.frame.scene));
        if (!r.frame.clusterLights.empty())
        {
            FrameResources& frame = r.frames[r.frameIndex];
            std::memcpy(frame.clusterLights.mapped, r.frame.clusterLights.data(), r.frame.clusterLights.size() * sizeof(render::GPULight));
            std::memcpy(frame.clusterGrid.mapped, r.frame.clusterGrid.data(), r.frame.clusterGrid.size() * sizeof(uint32_t));
        }
        else if (!r.frame.decals.empty())
        {
            FrameResources& frame = r.frames[r.frameIndex];
            std::memcpy(frame.clusterGrid.mapped, r.frame.clusterGrid.data(), r.frame.clusterGrid.size() * sizeof(uint32_t));
        }
        if (!r.frame.decals.empty())
            std::memcpy(r.frames[r.frameIndex].decals.mapped, r.frame.decals.data(), r.frame.decals.size() * sizeof(render::GPUDecal));

        // Draw lists (shared by shadow and scene passes).
        std::vector<DrawItem>& opaqueItems = r.opaqueDrawItems;
        std::vector<DrawItem>& transparentItems = r.transparentDrawItems;
        opaqueItems.clear();
        transparentItems.clear();
        const Vector3 cameraPosition = CameraGetPosition(camera);
        {
            render::Matrix4 cullViewProj;
            std::memcpy(cullViewProj.m, unjitteredViewProj, sizeof(cullViewProj.m));
            render::UpdateOcclusionCulling(r.occlusion, scene, r.options, sceneObj, assets, cullViewProj, cameraPosition, camera.fovY, aspect);
        }
        {
            KES_ZONE(RENDER, "Build draw lists");
            const auto addObject = [&](const SceneObject& obj, bool sceneObject)
            {
                if (!obj.active)
                    return;
                DrawItem item = {};
                item.object = &obj;
                item.occluded = sceneObject && r.occlusion.IsOccluded(obj);
                item.distanceSq = Vector3LengthSq(obj.transform.position - cameraPosition);
                Vector3 worldScale;
                item.world = render::SceneObjectMatrix(obj, worldScale);
                const KModelData* model = assets.GetModel(obj.model);
                item.skinned = model && !model->bones.empty() && obj.skinMatrixCount > 0;
                // One draw item per mesh section, each with its slot's material.
                const auto addSections = [&](GPUMesh* mesh, uint32_t lod)
                {
                    item.mesh = mesh;
                    item.lod = lod;
                    for (const MeshSection& section : render::LodSections(mesh->sections, mesh->lods, lod))
                    {
                        item.firstIndex = section.firstIndex;
                        item.indexCount = section.indexCount;
                        item.material = assets.GetMaterial(render::SectionMaterial(obj, section.materialSlot));
                        (IsTransparentMaterial(item.material) ? transparentItems : opaqueItems).push_back(item);
                    }
                };
                if (item.skinned)
                {
                    if (sceneObject)
                        r.occlusion.GetSkinnedBounds(obj, item.boundsCenter, item.boundsRadius);
                    // One LOD for every mesh of the model, by the largest bind-pose bounds on screen.
                    const uint32_t meshCount = static_cast<uint32_t>(model->meshes.size());
                    float screenSize = 0.0f;
                    const std::vector<MeshLod>* lods = nullptr;
                    for (uint32_t meshIndex = 0; meshIndex < meshCount && !model->lods.empty(); ++meshIndex)
                    {
                        GPUMesh* mesh = GetOrUploadModelMesh(r, obj.model, meshIndex, assets);
                        if (!mesh)
                            continue;
                        Vector3 center;
                        float radius = 0.0f;
                        render::TransformSphere(item.world, worldScale, mesh->boundsCenter, mesh->boundsRadius, center, radius);
                        screenSize = std::max(screenSize, render::ProjectedScreenSize(center, radius, cameraPosition, camera.fovY));
                        if (!lods)
                            lods = &mesh->lods;
                    }
                    const uint32_t lod = lods ? render::SelectLod(*lods, screenSize, obj, r.options) : 0;
                    for (uint32_t meshIndex = 0; meshIndex < meshCount; ++meshIndex)
                    {
                        if (GPUMesh* mesh = GetOrUploadModelMesh(r, obj.model, meshIndex, assets))
                            addSections(mesh, lod);
                    }
                    return;
                }
                GPUMesh* mesh = GetOrUploadMesh(r, obj.mesh, assets);
                if (!mesh)
                    return;
                render::TransformSphere(item.world, worldScale, mesh->boundsCenter, mesh->boundsRadius,
                    item.boundsCenter, item.boundsRadius);
                const float screenSize = render::ProjectedScreenSize(item.boundsCenter, item.boundsRadius, cameraPosition, camera.fovY);
                addSections(mesh, render::SelectLod(mesh->lods, screenSize, obj, r.options));
            };
            for (const SceneObject& obj : sceneObj.GetObjects())
                addObject(obj, true);
            for (const SceneObject& obj : sceneObj.GetParticles().meshObjects)
                addObject(obj, false);
            // Opaque: group by material, near-to-far inside a group (early depth reject).
            std::sort(opaqueItems.begin(), opaqueItems.end(), [](const DrawItem& a, const DrawItem& b)
                { return a.material != b.material ? a.material < b.material : a.distanceSq < b.distanceSq; });
            // Transparent: back-to-front for correct blending.
            std::sort(transparentItems.begin(), transparentItems.end(), [](const DrawItem& a, const DrawItem& b)
                { return a.distanceSq > b.distanceSq; });
            KES_PROFILE_PLOT("Opaque draw items", static_cast<int64_t>(opaqueItems.size()));
            KES_PROFILE_PLOT("Transparent draw items", static_cast<int64_t>(transparentItems.size()));
        }

        render::BuildParticleGeometry(sceneObj, camera, r.particleGeometry);
        const bool drawParticles = !r.particleGeometry.draws.empty() && r.particleProgram.vertexShader &&
            UploadParticleGeometry(r, r.particleGeometry);
        if (!drawParticles)
            r.particleGeometry.draws.clear();

        // Before reserving the per-draw constants: it decides how many shadow views there are.
        if (r.cascadeShadows.arrayView && r.localShadows.arrayView)
        {
            render::GatherShadowCasters(opaqueItems, [](const MaterialData* m) { return CastsShadows(m); }, r.shadowCasters);
            render::UpdateLocalShadows(r.frame, r.shadowCasters);
        }
        if (!ReserveDynamicConstants(r))
            return;

        const bool refraction = r.refractionColor.view && render::AnyRefractiveDraw(transparentItems);
        if (refraction && r.prepassFramebuffer && !r.globalSetDirty)
            r.prepassThisFrame = true;
        render::SetRefractionAvailability(r.frame.scene, refraction, refraction && r.prepassThisFrame && r.prepassDepth.view);
        std::memcpy(static_cast<uint8_t*>(r.frames[r.frameIndex].sceneCBMapped) + offsetof(render::SceneCBData, waterParams),
            r.frame.scene.waterParams, sizeof(r.frame.scene.waterParams));

        if (r.refractionColor.view)
            EnsureShaderReadable(r, r.refractionColor, r.refractionInitialized);
        RenderShadowMaps(r, assets);
        if (r.prepassThisFrame)
            RenderScreenSpaceLighting(r, assets);

        KES_VK_GPU_ZONE(r, "Scene");
        float clearColor[4] = {};
        BuildClearColor(sceneObj, clearColor);
        VkClearValue clearValues[3] = {};
        clearValues[0].color = { { clearColor[0], clearColor[1], clearColor[2], clearColor[3] } };
        clearValues[1].depthStencil = { 1.0f, 0 };

        VkRenderPassBeginInfo passBegin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        passBegin.renderPass = refraction ? r.sceneOpaqueRenderPass : r.sceneRenderPass;
        passBegin.framebuffer = r.sceneFramebuffer;
        passBegin.renderArea.extent = { static_cast<uint32_t>(r.renderWidth), static_cast<uint32_t>(r.renderHeight) };
        passBegin.clearValueCount = r.msaaSamples != VK_SAMPLE_COUNT_1_BIT ? 3u : 2u;
        passBegin.pClearValues = clearValues;
        vkCmdBeginRenderPass(r.commandBuffer, &passBegin, VK_SUBPASS_CONTENTS_INLINE);

        const VkViewport viewport = BuildFlippedViewport(static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight));
        vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
        const VkRect2D scissor = { { 0, 0 }, passBegin.renderArea.extent };
        vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);

        RenderSkyBackground(r, camera, sceneObj);

        VkDescriptorSet globalSet = r.prepassThisFrame ? r.globalDescriptorSet : r.globalNoSslDescriptorSet;
        vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.meshPipelineLayout, 2, 1, &globalSet, 0, nullptr);
        DrawState state;
        {
            KES_ZONE(RENDER, "Draw opaque");
            KES_VK_GPU_ZONE(r, "Opaque");
            for (const DrawItem& item : opaqueItems)
                DrawSceneObject(r, state, item, r.frame.viewProj, r.frame.frustum, assets, MeshPass::Scene, scene.wireframe, false);
        }
        if (refraction)
        {
            vkCmdEndRenderPass(r.commandBuffer);
            CopySceneColor(r, r.refractionColor, r.refractionInitialized);
            passBegin.renderPass = r.sceneResumeRenderPass;
            passBegin.clearValueCount = 0;
            passBegin.pClearValues = nullptr;
            vkCmdBeginRenderPass(r.commandBuffer, &passBegin, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
            vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);
            vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.meshPipelineLayout, 2, 1, &globalSet, 0, nullptr);
            state = DrawState();
        }
        {
            KES_ZONE(RENDER, "Draw transparent");
            KES_VK_GPU_ZONE(r, "Transparent");
            for (const DrawItem& item : transparentItems)
                DrawSceneObject(r, state, item, r.frame.viewProj, r.frame.frustum, assets, MeshPass::Scene, scene.wireframe, true);
        }
        if (drawParticles)
        {
            KES_ZONE(RENDER, "Draw particles");
            KES_VK_GPU_ZONE(r, "Particles");
            DrawParticles(r, assets);
        }

        vkCmdEndRenderPass(r.commandBuffer);
        if (r.prepassThisFrame)
            RecordSceneColorPasses(r, reflectionsWanted);
        r.historyValid = r.prepassThisFrame && reflectionsWanted;
        if (r.frame.scene.taaParams[2] < 0.5f)
            r.taaHistoryValid = false;

        // Eye adaptation and bloom on the resolved scene.
        const PostProcessSettings& post = sceneObj.GetPostProcess();
        const bool autoExposure = r.exposureAvailable && post.autoExposure;
        r.bloomThisFrame = r.bloomLevelCount > 0 && post.bloomIntensity > 0.0f;
        r.tonemap = render::BuildTonemapConstants(scene, post, autoExposure, r.bloomThisFrame ? r.bloomLevelCount : 0,
            r.renderWidth, r.renderHeight);
        if (autoExposure)
        {
            KES_VK_GPU_ZONE(r, "Auto exposure");
            const bool reset = r.exposureResetSerial != sceneObj.GetExposureResetSerial() || !r.autoExposureWasOn;
            r.exposureResetSerial = sceneObj.GetExposureResetSerial();
            RecordAutoExposure(r, render::BuildExposureConstants(post, scene.deltaTime, reset, r.renderWidth, r.renderHeight));
        }
        r.autoExposureWasOn = autoExposure;
        if (r.bloomThisFrame)
        {
            KES_VK_GPU_ZONE(r, "Bloom");
            RecordBloom(r, std::clamp(post.bloomRadius, 0.0f, 4.0f));
        }
    }

    void RendererBeginBackbufferOverlay(Renderer& r)
    {
        // Scene pass skipped this frame (targets missing) or recreation pending:
        // recreation happens at the start of the next RendererRenderScene.
        if (!r.frameActive || r.swapchainNeedsRecreate || !r.swapchain)
        {
            r.haveSwapchainImage = false;
            return;
        }

        VkResult acquireResult = VK_SUCCESS;
        {
            // Can block when every swapchain image is still queued for display (vsync).
            KES_ZONE(RENDER, "vkAcquireNextImageKHR");
            acquireResult = vkAcquireNextImageKHR(r.device, r.swapchain, UINT64_MAX, r.frames[r.frameIndex].imageAvailableSemaphore, VK_NULL_HANDLE, &r.currentSwapchainImageIndex);
        }
        if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR)
        {
            r.swapchainNeedsRecreate = true;
            r.haveSwapchainImage = false;
            return;
        }
        if (!CheckGpuResult(r, acquireResult, "vkAcquireNextImageKHR"))
        {
            r.haveSwapchainImage = false;
            return;
        }

        r.haveSwapchainImage = true;

        const render::TonemapCBData& tonemap = r.tonemap;
        VkDescriptorSet tonemapSet = r.bloomThisFrame && r.bloomLevelCount > 0 ? r.tonemapDescriptorSet : r.tonemapNoBloomDescriptorSet;

        // Post AA: tonemap into ldrColor at render resolution, CMAA2 in place,
        // then present.slang (FXAA or copy) replaces the tonemap draw below.
        const bool postAA = r.postAA != PostAntiAliasing::Off && r.ldrFramebuffer;
        if (postAA)
        {
            {
                KES_VK_GPU_ZONE(r, "Tonemap");
                VkRenderPassBeginInfo ldrBegin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
                ldrBegin.renderPass = r.ldrRenderPass;
                ldrBegin.framebuffer = r.ldrFramebuffer;
                ldrBegin.renderArea.extent = { static_cast<uint32_t>(r.renderWidth), static_cast<uint32_t>(r.renderHeight) };
                vkCmdBeginRenderPass(r.commandBuffer, &ldrBegin, VK_SUBPASS_CONTENTS_INLINE);
                const VkViewport ldrViewport = BuildFlippedViewport(static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight));
                vkCmdSetViewport(r.commandBuffer, 0, 1, &ldrViewport);
                vkCmdSetScissor(r.commandBuffer, 0, 1, &ldrBegin.renderArea);
                vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.tonemapLdrPipeline);
                vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.tonemapPipelineLayout, 0, 1, &tonemapSet, 0, nullptr);
                vkCmdPushConstants(r.commandBuffer, r.tonemapPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(tonemap), &tonemap);
                vkCmdDraw(r.commandBuffer, 3, 1, 0, 0);
                vkCmdEndRenderPass(r.commandBuffer);
            }
            if (r.postAA == PostAntiAliasing::CMAA2)
            {
                KES_VK_GPU_ZONE(r, "CMAA2");
                RecordCmaa2(r);
            }
        }

        KES_VK_GPU_ZONE(r, "Present");

        VkClearValue clearValue = {};
        clearValue.color = { { 0.0f, 0.0f, 0.0f, 1.0f } };

        VkRenderPassBeginInfo passBegin = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        passBegin.renderPass = r.backbufferRenderPass;
        passBegin.framebuffer = r.backbufferFramebuffers[r.currentSwapchainImageIndex];
        passBegin.renderArea.extent = r.swapchainExtent;
        passBegin.clearValueCount = 1;
        passBegin.pClearValues = &clearValue;
        vkCmdBeginRenderPass(r.commandBuffer, &passBegin, VK_SUBPASS_CONTENTS_INLINE);

        const VkViewport viewport = BuildPresentationViewport(r);
        vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
        const VkRect2D scissor = { { 0, 0 }, r.swapchainExtent };
        vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);

        if (postAA)
        {
            render::BlitCBData present = {};
            present.params[0] = 1.0f / static_cast<float>(r.renderWidth);
            present.params[1] = 1.0f / static_cast<float>(r.renderHeight);
            present.params[2] = r.postAA == PostAntiAliasing::FXAA ? 1.0f : 0.0f;
            vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.presentPipeline);
            vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.blitPipelineLayout, 0, 1, &r.presentDescriptorSet, 0, nullptr);
            vkCmdPushConstants(r.commandBuffer, r.blitPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(present), &present);
        }
        else
        {
            vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.tonemapPipeline);
            vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.tonemapPipelineLayout, 0, 1, &tonemapSet, 0, nullptr);
            vkCmdPushConstants(r.commandBuffer, r.tonemapPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(tonemap), &tonemap);
        }
        vkCmdDraw(r.commandBuffer, 3, 1, 0, 0);

        // Left open for RendererRenderUi; RendererPresent ends it.
        r.backbufferPassOpen = true;
    }

    static bool EnsureStreamBuffer(Renderer& r, GPUStreamBuffer& stream, VkDeviceSize requiredSize, VkBufferUsageFlags usage)
    {
        if (stream.buffer && stream.size >= requiredSize)
            return true;

        // Only this frame's copy is replaced; the GPU finished with it before
        // BeginFrameIfNeeded's fence wait returned.
        stream.mapped = nullptr;
        DestroyBuffer(r, stream.buffer, stream.memory);

        VkDeviceSize size = std::max<VkDeviceSize>(stream.size * 2, 64 * 1024);
        while (size < requiredSize)
            size *= 2;
        stream.size = 0;

        if (!CreateBuffer(r, size, usage, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, stream.buffer, stream.memory, &stream.mapped))
            return false;
        stream.size = size;
        return true;
    }

    static void DestroyStreamBuffer(Renderer& r, GPUStreamBuffer& stream)
    {
        stream.mapped = nullptr;
        DestroyBuffer(r, stream.buffer, stream.memory);
        stream.size = 0;
    }

    UiTextureHandle RendererCreateUiTexture(Renderer& r, int width, int height, const uint8_t* rgbaPixels)
    {
        KES_ZONE_FN(RENDER);
        if (!r.device || width <= 0 || height <= 0 || !rgbaPixels)
            return 0;

        std::vector<render::MipLevel> levels(1);
        levels[0].width = static_cast<uint32_t>(width);
        levels[0].height = static_cast<uint32_t>(height);
        levels[0].pixels.assign(rgbaPixels, rgbaPixels + static_cast<size_t>(width) * height * 4u);
        GPUTexture texture = {};
        if (CreateTexture2D(r, levels, VK_FORMAT_R8G8B8A8_UNORM, texture))
            texture.descriptorSet = AllocateTextureDescriptorSet(r, texture.view, r.uiTexSetLayout);
        if (!texture.descriptorSet)
        {
            EngineLogf("UI texture creation failed (%dx%d).", width, height);
            DestroyGPUTexture(r, texture);
            return 0;
        }

        const UiTextureHandle handle = r.nextUiTextureHandle++;
        r.uiTextures.emplace(handle, texture);
        return handle;
    }

    void RendererDestroyUiTexture(Renderer& r, UiTextureHandle handle)
    {
        auto it = r.uiTextures.find(handle);
        if (it == r.uiTextures.end())
            return;
        r.retiredUiTextures.push_back({ it->second, r.frameNumber });
        r.uiTextures.erase(it);
    }

    void RendererRenderUi(Renderer& r, const UiDrawList& drawList)
    {
        if (!r.backbufferPassOpen || drawList.Empty() || drawList.vertices.empty() || drawList.indices.empty())
            return;

        KES_ZONE_FN(RENDER);
        KES_VK_GPU_ZONE(r, "UI");

        FrameResources& frame = r.frames[r.frameIndex];
        const VkDeviceSize vertexBytes = drawList.vertices.size() * sizeof(UiVertex);
        const VkDeviceSize indexBytes = drawList.indices.size() * sizeof(uint32_t);
        if (!EnsureStreamBuffer(r, frame.uiVertices, vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
            !EnsureStreamBuffer(r, frame.uiIndices, indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
            return;
        std::memcpy(frame.uiVertices.mapped, drawList.vertices.data(), static_cast<size_t>(vertexBytes));
        std::memcpy(frame.uiIndices.mapped, drawList.indices.data(), static_cast<size_t>(indexBytes));

        const VkExtent2D extent = r.swapchainExtent;
        VkViewport viewport = {};
        viewport.width = static_cast<float>(extent.width);
        viewport.height = static_cast<float>(extent.height);
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);

        vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.uiPipeline);
        const VkDeviceSize vertexOffset = 0;
        vkCmdBindVertexBuffers(r.commandBuffer, 0, 1, &frame.uiVertices.buffer, &vertexOffset);
        vkCmdBindIndexBuffer(r.commandBuffer, frame.uiIndices.buffer, 0, VK_INDEX_TYPE_UINT32);

        // Pixels -> clip space; Vulkan clip Y points down like UI coordinates.
        const float scaleOffset[4] = { 2.0f / viewport.width, 2.0f / viewport.height, -1.0f, -1.0f };
        vkCmdPushConstants(r.commandBuffer, r.uiPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(scaleOffset), scaleOffset);

        VkDescriptorSet boundSet = VK_NULL_HANDLE;
        for (const UiDrawCommand& command : drawList.commands)
        {
            if (command.indexCount == 0)
                continue;

            VkRect2D scissor = { { 0, 0 }, extent };
            if (command.scissorEnabled)
            {
                const int x0 = std::clamp(command.scissor.x, 0, static_cast<int>(extent.width));
                const int y0 = std::clamp(command.scissor.y, 0, static_cast<int>(extent.height));
                const int x1 = std::clamp(command.scissor.x + command.scissor.width, x0, static_cast<int>(extent.width));
                const int y1 = std::clamp(command.scissor.y + command.scissor.height, y0, static_cast<int>(extent.height));
                if (x1 <= x0 || y1 <= y0)
                    continue;
                scissor.offset = { x0, y0 };
                scissor.extent = { static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0) };
            }
            vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);

            VkDescriptorSet set = r.uiWhiteDescriptorSet;
            if (command.texture != 0)
            {
                auto it = r.uiTextures.find(command.texture);
                if (it != r.uiTextures.end())
                    set = it->second.descriptorSet;
            }
            if (set != boundSet)
            {
                vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.uiPipelineLayout, 0, 1, &set, 0, nullptr);
                boundSet = set;
            }

            vkCmdDrawIndexed(r.commandBuffer, command.indexCount, 1, command.firstIndex, 0, 0);
        }
    }

    void RendererRenderDebug(Renderer& r, const DebugDrawList& drawList)
    {
        if (!r.backbufferPassOpen || drawList.Empty() || drawList.vertices.empty() || !r.debugLinePipeline || !r.debugNoDepthDescriptorSet)
            return;

        KES_ZONE_FN(RENDER);
        KES_VK_GPU_ZONE(r, "Debug draw");

        FrameResources& frame = r.frames[r.frameIndex];
        const VkDeviceSize vertexBytes = drawList.vertices.size() * sizeof(DebugVertex);
        if (!EnsureStreamBuffer(r, frame.debugVertices, vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
            return;
        std::memcpy(frame.debugVertices.mapped, drawList.vertices.data(), static_cast<size_t>(vertexBytes));

        const VkViewport viewport = BuildPresentationViewport(r);
        vkCmdSetViewport(r.commandBuffer, 0, 1, &viewport);
        const VkRect2D scissor = { { 0, 0 }, r.swapchainExtent };
        vkCmdSetScissor(r.commandBuffer, 0, 1, &scissor);

        const bool haveDepth = r.prepassThisFrame && r.debugDepthDescriptorSet;
        render::DebugDrawCBData constants = render::BuildDebugDrawConstants(r.debugViewProj, r.debugNearPlane, r.debugFarPlane, viewport.x, viewport.y + viewport.height,
            viewport.width, -viewport.height, r.renderWidth, r.renderHeight, haveDepth);
        const VkDescriptorSet set = haveDepth ? r.debugDepthDescriptorSet : r.debugNoDepthDescriptorSet;
        vkCmdBindDescriptorSets(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, r.debugPipelineLayout, 0, 1, &set, 0, nullptr);
        const VkDeviceSize vertexOffset = 0;
        vkCmdBindVertexBuffers(r.commandBuffer, 0, 1, &frame.debugVertices.buffer, &vertexOffset);

        VkPipeline bound = VK_NULL_HANDLE;
        const uint32_t vertexCount = static_cast<uint32_t>(drawList.vertices.size());
        for (const DebugDrawBatch& batch : drawList.batches)
        {
            if (batch.vertexCount == 0 || batch.firstVertex >= vertexCount)
                continue;
            const uint32_t count = std::min(batch.vertexCount, vertexCount - batch.firstVertex);
            const VkPipeline pipeline = batch.topology == DebugTopology::Lines ? r.debugLinePipeline : r.debugTrianglePipeline;
            if (pipeline != bound)
            {
                vkCmdBindPipeline(r.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                bound = pipeline;
            }
            constants.depthParams[3] = std::clamp(batch.occludedAlpha, 0.0f, 1.0f);
            vkCmdPushConstants(r.commandBuffer, r.debugPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                sizeof(constants), &constants);
            vkCmdDraw(r.commandBuffer, count, 1, batch.firstVertex, 0);
        }
    }

    void RendererRequestCapture(Renderer& r)
    {
        r.captureRequested = true;
    }

    bool RendererTakeCapture(Renderer& r, std::vector<uint8_t>& outRgba, int& outWidth, int& outHeight)
    {
        if (!r.captureReady)
            return false;
        r.captureReady = false;
        outRgba = std::move(r.capturePixels);
        r.capturePixels.clear();
        outWidth = r.captureWidth;
        outHeight = r.captureHeight;
        return true;
    }

    // Records the swapchain image -> host buffer copy after the backbuffer pass (layout PRESENT_SRC).
    static bool RecordCapture(Renderer& r)
    {
        const VkExtent2D extent = r.swapchainExtent;
        const VkDeviceSize size = static_cast<VkDeviceSize>(extent.width) * extent.height * 4u;
        if (size == 0)
            return false;
        if (r.captureSize < size)
        {
            r.captureMapped = nullptr;
            DestroyBuffer(r, r.captureBuffer, r.captureMemory);
            r.captureSize = 0;
            if (!CreateBuffer(r, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    r.captureBuffer, r.captureMemory, &r.captureMapped))
                return false;
            r.captureSize = size;
        }

        const VkImage image = r.swapchainImages[r.currentSwapchainImageIndex];
        VkImageMemoryBarrier barrier = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdPipelineBarrier(r.commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

        VkBufferImageCopy region = {};
        region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.imageExtent = { extent.width, extent.height, 1 };
        vkCmdCopyImageToBuffer(r.commandBuffer, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.captureBuffer, 1, &region);

        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = 0;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(r.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

        VkBufferMemoryBarrier hostBarrier = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
        hostBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        hostBarrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        hostBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        hostBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        hostBarrier.buffer = r.captureBuffer;
        hostBarrier.size = size;
        vkCmdPipelineBarrier(r.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &hostBarrier, 0, nullptr);
        return true;
    }

    static void ReadCapture(Renderer& r)
    {
        const VkExtent2D extent = r.swapchainExtent;
        const size_t pixelCount = static_cast<size_t>(extent.width) * extent.height;
        r.capturePixels.resize(pixelCount * 4u);
        const uint8_t* src = static_cast<const uint8_t*>(r.captureMapped);
        const bool bgra = r.swapchainFormat == VK_FORMAT_B8G8R8A8_UNORM || r.swapchainFormat == VK_FORMAT_B8G8R8A8_SRGB;
        for (size_t i = 0; i < pixelCount; ++i)
        {
            const uint8_t* in = src + i * 4u;
            uint8_t* out = r.capturePixels.data() + i * 4u;
            out[0] = bgra ? in[2] : in[0];
            out[1] = in[1];
            out[2] = bgra ? in[0] : in[2];
            out[3] = 255;
        }
        r.captureWidth = static_cast<int>(extent.width);
        r.captureHeight = static_cast<int>(extent.height);
        r.captureReady = true;
    }

    void RendererPresent(Renderer& r)
    {
        if (!r.frameActive)
            return;

        if (r.backbufferPassOpen)
        {
            vkCmdEndRenderPass(r.commandBuffer);
            r.backbufferPassOpen = false;
        }

        const bool capture = r.captureRequested && r.haveSwapchainImage && r.swapchainCanCopy && RecordCapture(r);
        r.captureRequested = false;

        vkEndCommandBuffer(r.commandBuffer);

        VkSubmitInfo submitInfo = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &r.commandBuffer;

        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        if (r.haveSwapchainImage)
        {
            submitInfo.waitSemaphoreCount = 1;
            submitInfo.pWaitSemaphores = &r.frames[r.frameIndex].imageAvailableSemaphore;
            submitInfo.pWaitDstStageMask = &waitStage;
            submitInfo.signalSemaphoreCount = 1;
            submitInfo.pSignalSemaphores = &r.renderFinishedSemaphores[r.currentSwapchainImageIndex];
        }

        {
            KES_ZONE(RENDER, "vkQueueSubmit");
            if (!CheckGpuResult(r, vkQueueSubmit(r.graphicsQueue, 1, &submitInfo, r.frames[r.frameIndex].inFlightFence), "vkQueueSubmit"))
                r.haveSwapchainImage = false;
        }
        if (capture && r.haveSwapchainImage)
        {
            KES_ZONE(RENDER, "Frame capture (fence wait)");
            if (CheckGpuResult(r, vkWaitForFences(r.device, 1, &r.frames[r.frameIndex].inFlightFence, VK_TRUE, UINT64_MAX), "vkWaitForFences (capture)"))
                ReadCapture(r);
        }

        if (r.haveSwapchainImage)
        {
            VkPresentInfoKHR presentInfo = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
            presentInfo.waitSemaphoreCount = 1;
            presentInfo.pWaitSemaphores = &r.renderFinishedSemaphores[r.currentSwapchainImageIndex];
            presentInfo.swapchainCount = 1;
            presentInfo.pSwapchains = &r.swapchain;
            presentInfo.pImageIndices = &r.currentSwapchainImageIndex;

            VkResult presentResult = VK_SUCCESS;
            {
                KES_ZONE(RENDER, "vkQueuePresentKHR");
                presentResult = vkQueuePresentKHR(r.presentQueue, &presentInfo);
            }
            if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR)
                r.swapchainNeedsRecreate = true;
            else
                CheckGpuResult(r, presentResult, "vkQueuePresentKHR");
        }

        r.frameActive = false;
        r.haveSwapchainImage = false;
        r.frameIndex = (r.frameIndex + 1) % kMaxFramesInFlight;
        ++r.frameNumber;

        if (r.hasDeferredOptions)
        {
            r.hasDeferredOptions = false;
            RendererSetGraphicsOptions(r, r.deferredOptions);
        }
    }

    void RendererRender(Renderer& r, const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets)
    {
        RendererRenderScene(r, scene, camera, sceneObj, assets);
        RendererBeginBackbufferOverlay(r);
        RendererPresent(r);
    }

    void RendererShutdown(Renderer& r)
    {
        if (!r.device)
        {
            if (r.surface)
            {
                vkDestroySurfaceKHR(r.instance, r.surface, nullptr);
                r.surface = VK_NULL_HANDLE;
            }
            if (r.instance)
            {
                vkDestroyInstance(r.instance, nullptr);
                r.instance = VK_NULL_HANDLE;
            }
            return;
        }
        vkDeviceWaitIdle(r.device);

#if KES_PROFILE_GPU
        if (r.gpuProfiler)
        {
            TracyVkDestroy(r.gpuProfiler);
            r.gpuProfiler = nullptr;
        }
#endif

        for (auto& [handle, texture] : r.uiTextures)
            DestroyGPUTexture(r, texture);
        r.uiTextures.clear();
        for (RetiredUiTexture& retired : r.retiredUiTextures)
            DestroyGPUTexture(r, retired.texture);
        r.retiredUiTextures.clear();
        for (RetiredMesh& retired : r.retiredMeshes)
            DestroyGPUMesh(r, retired.mesh);
        r.retiredMeshes.clear();
        if (r.uiWhiteDescriptorSet)
        {
            vkFreeDescriptorSets(r.device, r.descriptorPool, 1, &r.uiWhiteDescriptorSet);
            r.uiWhiteDescriptorSet = VK_NULL_HANDLE;
        }

        DestroyGPUTexture(r, r.whiteTexture);
        DestroyGPUTexture(r, r.environmentMap);
        DestroyGPUTexture(r, r.skyCube);
        r.skyCubeKey = 0;
        for (GPUTexture& atlas : r.decalAtlas)
            DestroyGPUTexture(r, atlas);
        r.environment.key = 0;
        DestroyShadowArray(r, r.cascadeShadows);
        DestroyShadowArray(r, r.localShadows);
        DestroyShadowArray(r, r.dummyShadows);
        DestroyRendererAssetCaches(r);
        r.assetGeneration = 0;

        for (FrameResources& frame : r.frames)
        {
            DestroyStreamBuffer(r, frame.uiVertices);
            DestroyStreamBuffer(r, frame.debugVertices);
            DestroyStreamBuffer(r, frame.uiIndices);
            DestroyStreamBuffer(r, frame.clusterLights);
            DestroyStreamBuffer(r, frame.clusterGrid);
            DestroyStreamBuffer(r, frame.decals);
            DestroyStreamBuffer(r, frame.particleVertices);
            DestroyStreamBuffer(r, frame.particleIndices);
            if (frame.inFlightFence)
            {
                vkDestroyFence(r.device, frame.inFlightFence, nullptr);
                frame.inFlightFence = VK_NULL_HANDLE;
            }
            if (frame.imageAvailableSemaphore)
            {
                vkDestroySemaphore(r.device, frame.imageAvailableSemaphore, nullptr);
                frame.imageAvailableSemaphore = VK_NULL_HANDLE;
            }
            DestroyDynamicRingBuffer(r, frame.modelCBRing);
            DestroyDynamicRingBuffer(r, frame.materialCBRing);
            frame.sceneCBMapped = nullptr;
            DestroyBuffer(r, frame.sceneCB, frame.sceneCBMemory);
            frame.skyCBMapped = nullptr;
            DestroyBuffer(r, frame.skyCB, frame.skyCBMemory);
        }

        if (r.transferCommandPool)
        {
            vkDestroyCommandPool(r.device, r.transferCommandPool, nullptr);
            r.transferCommandPool = VK_NULL_HANDLE;
        }
        if (r.commandPool)
        {
            vkDestroyCommandPool(r.device, r.commandPool, nullptr);
            r.commandPool = VK_NULL_HANDLE;
            r.commandBuffer = VK_NULL_HANDLE;
            for (FrameResources& frame : r.frames)
                frame.commandBuffer = VK_NULL_HANDLE;
        }

        const struct
        {
            VkPipeline* pipeline;
            VkShaderModule* vs;
            VkShaderModule* ps;
        } fixedPipelines[] = {
            { &r.uiPipeline, &r.uiVS, &r.uiPS }, { &r.tonemapPipeline, &r.tonemapVS, &r.tonemapPS }, { &r.skyPipeline, &r.skyVS, &r.skyPS },
            { &r.debugLinePipeline, &r.debugVS, &r.debugPS }
        };
        if (r.debugTrianglePipeline)
        {
            vkDestroyPipeline(r.device, r.debugTrianglePipeline, nullptr);
            r.debugTrianglePipeline = VK_NULL_HANDLE;
        }
        r.captureMapped = nullptr;
        DestroyBuffer(r, r.captureBuffer, r.captureMemory);
        r.captureSize = 0;
        for (const auto& entry : fixedPipelines)
        {
            if (*entry.pipeline)
            {
                vkDestroyPipeline(r.device, *entry.pipeline, nullptr);
                *entry.pipeline = VK_NULL_HANDLE;
            }
            if (*entry.vs)
            {
                vkDestroyShaderModule(r.device, *entry.vs, nullptr);
                *entry.vs = VK_NULL_HANDLE;
            }
            if (*entry.ps)
            {
                vkDestroyShaderModule(r.device, *entry.ps, nullptr);
                *entry.ps = VK_NULL_HANDLE;
            }
        }
        DestroyGPUShaderProgram(r, r.meshDefaultProgram);
        DestroyGPUShaderProgram(r, r.shadowProgram);
        DestroyGPUShaderProgram(r, r.particleProgram);

        DestroyRenderTargets(r);
        DestroyPostAAPipelines(r);
        DestroyPostProcessPipelines(r);
        DestroyScreenSpacePipelines(r);
        DestroyBuffer(r, r.histogramBuffer, r.histogramMemory);
        DestroyBuffer(r, r.exposureStateBuffer, r.exposureStateMemory);
        for (VkRenderPass* pass : { &r.sceneRenderPass, &r.sceneOpaqueRenderPass, &r.sceneResumeRenderPass, &r.shadowRenderPass, &r.shadowAtlasRenderPass, &r.backbufferRenderPass })
        {
            if (*pass)
            {
                vkDestroyRenderPass(r.device, *pass, nullptr);
                *pass = VK_NULL_HANDLE;
            }
        }

        // Descriptor sets allocated from a FREE_DESCRIPTOR_SET_BIT pool are
        // released with the pool itself.
        if (r.descriptorPool)
        {
            vkDestroyDescriptorPool(r.device, r.descriptorPool, nullptr);
            r.descriptorPool = VK_NULL_HANDLE;
        }
        for (VkPipelineLayout* layout : { &r.meshPipelineLayout, &r.sslPipelineLayout, &r.skyPipelineLayout, &r.tonemapPipelineLayout, &r.blitPipelineLayout,
                 &r.exposurePipelineLayout, &r.uiPipelineLayout, &r.debugPipelineLayout })
        {
            if (*layout)
            {
                vkDestroyPipelineLayout(r.device, *layout, nullptr);
                *layout = VK_NULL_HANDLE;
            }
        }
        for (VkDescriptorSetLayout* layout : { &r.uiTexSetLayout, &r.debugSetLayout, &r.uboSetLayout, &r.materialSetLayout, &r.globalSetLayout, &r.texSetLayout,
                 &r.tonemapSetLayout, &r.exposureSetLayout, &r.skySetLayout, &r.sslSetLayout })
        {
            if (*layout)
            {
                vkDestroyDescriptorSetLayout(r.device, *layout, nullptr);
                *layout = VK_NULL_HANDLE;
            }
        }
        DestroyTextureSamplers(r);
        for (VkSampler* sampler : { &r.materialSampler, &r.linearSampler, &r.shadowSampler })
        {
            if (*sampler)
            {
                vkDestroySampler(r.device, *sampler, nullptr);
                *sampler = VK_NULL_HANDLE;
            }
        }

        if (r.allocator)
        {
            vmaDestroyAllocator(r.allocator);
            r.allocator = VK_NULL_HANDLE;
        }
        vkDestroyDevice(r.device, nullptr);
        r.device = VK_NULL_HANDLE;

        if (r.surface)
        {
            vkDestroySurfaceKHR(r.instance, r.surface, nullptr);
            r.surface = VK_NULL_HANDLE;
        }

#ifndef NDEBUG
        if (r.debugMessenger)
        {
            auto destroyDebugUtils = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(r.instance, "vkDestroyDebugUtilsMessengerEXT"));
            if (destroyDebugUtils)
                destroyDebugUtils(r.instance, r.debugMessenger, nullptr);
            r.debugMessenger = VK_NULL_HANDLE;
        }
#endif

        if (r.instance)
        {
            vkDestroyInstance(r.instance, nullptr);
            r.instance = VK_NULL_HANDLE;
        }
    }

} // namespace kes::vk

namespace
{
    class VulkanRenderer final : public IRenderer
    {
    public:
        ~VulkanRenderer() override { Shutdown(); }

        RendererBackend GetBackend() const override { return RendererBackend::Vulkan; }

        bool Init(SDL_Window* window, const AppConfig& config) override
        {
            // RendererInit releases everything it created on failure.
            m_initialized = kes::vk::RendererInit(m_state, window, nullptr, config);
            if (!m_initialized)
                m_state = {};
            return m_initialized;
        }

        bool InitEmbedded(const NativeRenderSurface& surface, const AppConfig& config) override
        {
            m_initialized = surface.window && kes::vk::RendererInit(m_state, nullptr, &surface, config);
            if (!m_initialized)
                m_state = {};
            return m_initialized;
        }

        void Shutdown() override
        {
            if (!m_initialized)
                return;
            kes::vk::RendererShutdown(m_state);
            m_state = {};
            m_initialized = false;
        }

        bool Resize(int width, int height) override { return kes::vk::RendererResize(m_state, width, height); }
        bool SetRenderResolution(int width, int height) override { return kes::vk::RendererSetRenderResolution(m_state, width, height); }
        void SetVSync(bool enabled) override { kes::vk::RendererSetVSync(m_state, enabled); }
        bool IsVSyncEnabled() const override { return m_state.vsync; }
        void SetGraphicsOptions(const GraphicsOptions& options) override { kes::vk::RendererSetGraphicsOptions(m_state, options); }
        GraphicsOptions GetGraphicsOptions() const override { return m_state.options; }

        void RenderScene(const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets) override
        {
            kes::vk::RendererRenderScene(m_state, scene, camera, sceneObj, assets);
        }

        void PreloadAssets(const AssetSystem& assets) override { kes::vk::RendererPreloadAssets(m_state, assets); }

        void BeginBackbufferOverlay() override { kes::vk::RendererBeginBackbufferOverlay(m_state); }
        void RenderDebug(const DebugDrawList& drawList) override { kes::vk::RendererRenderDebug(m_state, drawList); }
        void RequestCapture() override { kes::vk::RendererRequestCapture(m_state); }
        bool TakeCapture(std::vector<uint8_t>& outRgba, int& outWidth, int& outHeight) override
        {
            return kes::vk::RendererTakeCapture(m_state, outRgba, outWidth, outHeight);
        }

        UiTextureHandle CreateUiTexture(int width, int height, const uint8_t* rgbaPixels) override
        {
            return kes::vk::RendererCreateUiTexture(m_state, width, height, rgbaPixels);
        }
        void DestroyUiTexture(UiTextureHandle texture) override { kes::vk::RendererDestroyUiTexture(m_state, texture); }
        void RenderUi(const UiDrawList& drawList) override { kes::vk::RendererRenderUi(m_state, drawList); }

        void Present() override { kes::vk::RendererPresent(m_state); }
        const std::string& GetFatalError() const override { return m_state.fatalError; }

    private:
        kes::vk::Renderer m_state = {};
        bool m_initialized = false;
    };
}

std::unique_ptr<IRenderer> CreateVulkanRenderer()
{
    return std::make_unique<VulkanRenderer>();
}
