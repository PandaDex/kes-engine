#include "d3d11_render.h"
#include <cstdio>
#include <cmath>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <dxgi1_5.h>
#include "file_paths.h"
#include "animation_pose.h"
#include "scene.h"
#include "asset_system.h"
#include "engine_configuration.h"
#include "texture_file.h"
#include "logger.h"
#include "pak_file_system.h"
#include "shader_binary.h"

#if KES_PROFILE_GPU
#include <tracy/TracyD3D11.hpp>
// GPU timestamp zone on the immediate context (shows in Tracy's GPU lane).
#define KES_D3D11_GPU_ZONE(r, name) TracyD3D11Zone((r).gpuProfiler, name)
#else
#define KES_D3D11_GPU_ZONE(r, name) ((void)0)
#endif

namespace kes::d3d11
{

    using render::Matrix4;

    static constexpr DXGI_FORMAT kSceneColorFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

    struct RenderVertex
    {
        float px, py, pz;
        float nx, ny, nz;
        float u, v;
        float r, g, b, a;
        uint16_t boneIndices[4];
        float boneWeights[4];
    };

    template<typename T>
    static void SafeRelease(T*& p)
    {
        if (p)
        {
            p->Release();
            p = nullptr;
        }
    }

    static void DestroyGPUTexture(GPUTexture& texture)
    {
        SafeRelease(texture.srv);
        SafeRelease(texture.texture);
    }

    static void DestroyShadowArray(GPUShadowArray& shadows)
    {
        for (ID3D11DepthStencilView*& view : shadows.sliceViews)
            SafeRelease(view);
        shadows.sliceViews.clear();
        SafeRelease(shadows.srv);
        SafeRelease(shadows.texture);
        shadows.resolution = 0;
    }

    static void DestroyRendererAssetCaches(Renderer& r);
    static void SetFatalError(Renderer& r, const char* call, HRESULT result);

    // Shaders are authored once in Slang (engine/shaders/*.slang) and compiled to
    // DXBC at build time (cmake/KesShaders.cmake). Nothing is compiled at runtime.

    static const D3D11_INPUT_ELEMENT_DESC kMeshInputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDINDICES", 0, DXGI_FORMAT_R16G16B16A16_UINT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };

    // ui.slang UiVertexInput, matches UiVertex (render_backend.h).
    static const D3D11_INPUT_ELEMENT_DESC kParticleInputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(ParticleVertex, position), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(ParticleVertex, uv), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(ParticleVertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(ParticleVertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };

    static const D3D11_INPUT_ELEMENT_DESC kDebugInputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(DebugVertex, x), D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(DebugVertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };

    static const D3D11_INPUT_ELEMENT_DESC kUiInputLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };

    // Creates a VS/PS pair from precompiled DXBC. When outLayout is non-null the
    // input layout (mesh layout by default) is created against the vertex
    // shader's signature.
    static bool CreateShaderPairFromBinaries(
        Renderer& r,
        const std::string& vsSource,
        const std::string& psSource,
        ID3D11VertexShader** outVS,
        ID3D11PixelShader** outPS,
        ID3D11InputLayout** outLayout,
        const D3D11_INPUT_ELEMENT_DESC* layoutElements = kMeshInputLayout,
        UINT layoutElementCount = ARRAYSIZE(kMeshInputLayout))
    {
        std::vector<uint8_t> vsBytes;
        std::vector<uint8_t> psBytes;
        std::string error;
        if (!LoadCompiledShader(vsSource, ShaderStage::Vertex, RendererBackend::D3D11, vsBytes, &error) ||
            !LoadCompiledShader(psSource, ShaderStage::Pixel, RendererBackend::D3D11, psBytes, &error))
        {
            EngineLogf("%s", error.c_str());
            return false;
        }

        HRESULT hr = r.device->CreateVertexShader(vsBytes.data(), vsBytes.size(), nullptr, outVS);
        if (FAILED(hr))
        {
            EngineLogf("CreateVertexShader failed for %s: 0x%08X", vsSource.c_str(), static_cast<unsigned>(hr));
            return false;
        }

        hr = r.device->CreatePixelShader(psBytes.data(), psBytes.size(), nullptr, outPS);
        if (FAILED(hr))
        {
            EngineLogf("CreatePixelShader failed for %s: 0x%08X", psSource.c_str(), static_cast<unsigned>(hr));
            SafeRelease(*outVS);
            return false;
        }

        if (outLayout)
        {
            hr = r.device->CreateInputLayout(layoutElements, layoutElementCount, vsBytes.data(), vsBytes.size(), outLayout);
            if (FAILED(hr))
            {
                EngineLogf("CreateInputLayout failed for %s: 0x%08X", vsSource.c_str(), static_cast<unsigned>(hr));
                SafeRelease(*outPS);
                SafeRelease(*outVS);
                return false;
            }
        }

        return true;
    }

    // Render targets

    static void DestroyPostAATargets(Renderer& r)
    {
        SafeRelease(r.ldrColorUAV);
        SafeRelease(r.ldrColorSRV);
        SafeRelease(r.ldrColorRTV);
        SafeRelease(r.ldrColor);
        SafeRelease(r.cmaa2EdgesUAV);
        SafeRelease(r.cmaa2Edges);
        SafeRelease(r.cmaa2HeadsUAV);
        SafeRelease(r.cmaa2Heads);
        for (int i = 0; i < Renderer::kCmaa2BufferCount; ++i)
        {
            SafeRelease(r.cmaa2BufferUAVs[i]);
            SafeRelease(r.cmaa2Buffers[i]);
        }
        r.postAA = PostAntiAliasing::Off;
    }

    static bool CreateUintTexture(Renderer& r, UINT width, UINT height, ID3D11Texture2D** outTexture, ID3D11UnorderedAccessView** outUAV)
    {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32_UINT;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        return SUCCEEDED(r.device->CreateTexture2D(&desc, nullptr, outTexture)) &&
            SUCCEEDED(r.device->CreateUnorderedAccessView(*outTexture, nullptr, outUAV));
    }

    static bool CreateCmaa2Targets(Renderer& r, UINT width, UINT height)
    {
        // An edges group covers 28x28 pixels (14x14 quads inside a one quad border).
        r.cmaa2GroupsX = (width + 27) / 28;
        r.cmaa2GroupsY = (height + 27) / 28;
        const UINT quadsX = r.cmaa2GroupsX * 14;
        const UINT quadsY = r.cmaa2GroupsY * 14;
        if (!CreateUintTexture(r, quadsX, quadsY * 2, &r.cmaa2Edges, &r.cmaa2EdgesUAV) ||
            !CreateUintTexture(r, quadsX, quadsY, &r.cmaa2Heads, &r.cmaa2HeadsUAV))
            return false;

        // Sizes from Intel's reference integration; the shaders drop what does not fit.
        const UINT pixels = width * height;
        struct BufferSpec
        {
            UINT elements;
            UINT stride;
            bool raw;
        };
        const BufferSpec specs[Renderer::kCmaa2BufferCount] = {
            { std::max(pixels / 4, 1u), 4, false }, // shape candidates
            { std::max((pixels + 3) / 6, 1u), 4, false }, // blend locations
            { std::max(pixels / 2, 1u), 8, false }, // blend items (uint2)
            { 16, 4, true }, // control counters
            { 4, 4, true }
        }; // indirect dispatch args
        const uint32_t zeros[16] = {};
        for (int i = 0; i < Renderer::kCmaa2BufferCount; ++i)
        {
            D3D11_BUFFER_DESC desc = {};
            desc.ByteWidth = specs[i].elements * specs[i].stride;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
            desc.MiscFlags = specs[i].raw ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            if (i == 4)
                desc.MiscFlags |= D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
            desc.StructureByteStride = specs[i].raw ? 0 : specs[i].stride;
            D3D11_SUBRESOURCE_DATA init = { zeros, 0, 0 };
            if (FAILED(r.device->CreateBuffer(&desc, specs[i].raw ? &init : nullptr, &r.cmaa2Buffers[i])))
                return false;

            D3D11_UNORDERED_ACCESS_VIEW_DESC uav = {};
            uav.Format = specs[i].raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
            uav.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            uav.Buffer.NumElements = specs[i].elements;
            uav.Buffer.Flags = specs[i].raw ? D3D11_BUFFER_UAV_FLAG_RAW : 0;
            if (FAILED(r.device->CreateUnorderedAccessView(r.cmaa2Buffers[i], &uav, &r.cmaa2BufferUAVs[i])))
                return false;
        }
        return true;
    }

    // Non-fatal: on failure post AA stays off.
    static void CreatePostAATargets(Renderer& r)
    {
        const PostAntiAliasing mode = r.options.postAntiAliasing;
        if (mode == PostAntiAliasing::Off || mode == PostAntiAliasing::TAA || !r.postAAAvailable || r.ldrColor)
            return;

        const UINT width = static_cast<UINT>(std::max(r.renderWidth, 1));
        const UINT height = static_cast<UINT>(std::max(r.renderHeight, 1));
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; // sRGB encoded by the tonemap shader
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (mode == PostAntiAliasing::CMAA2)
            desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;

        bool ok = SUCCEEDED(r.device->CreateTexture2D(&desc, nullptr, &r.ldrColor)) &&
            SUCCEEDED(r.device->CreateRenderTargetView(r.ldrColor, nullptr, &r.ldrColorRTV)) &&
            SUCCEEDED(r.device->CreateShaderResourceView(r.ldrColor, nullptr, &r.ldrColorSRV));
        if (ok && mode == PostAntiAliasing::CMAA2)
            ok = SUCCEEDED(r.device->CreateUnorderedAccessView(r.ldrColor, nullptr, &r.ldrColorUAV)) &&
                CreateCmaa2Targets(r, width, height);
        if (!ok)
        {
            EngineLog("Creating the post anti-aliasing targets failed; post AA is off.");
            DestroyPostAATargets(r);
            return;
        }
        r.postAA = mode;
    }

    static void DestroyBloomTargets(Renderer& r)
    {
        for (int i = 0; i < render::kBloomMaxLevels; ++i)
        {
            SafeRelease(r.bloomSRVs[i]);
            SafeRelease(r.bloomRTVs[i]);
            SafeRelease(r.bloomTextures[i]);
        }
        r.bloomLevelCount = 0;
    }

    // Non-fatal: on failure bloom stays off.
    static void CreateBloomTargets(Renderer& r)
    {
        if (!r.options.bloom || !r.bloomAvailable || r.bloomLevelCount > 0)
            return;
        const int count = render::ComputeBloomLevels(r.renderWidth, r.renderHeight, r.bloomSizes);
        for (int i = 0; i < count; ++i)
        {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = static_cast<UINT>(r.bloomSizes[i][0]);
            desc.Height = static_cast<UINT>(r.bloomSizes[i][1]);
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = kSceneColorFormat;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(r.device->CreateTexture2D(&desc, nullptr, &r.bloomTextures[i])) ||
                FAILED(r.device->CreateRenderTargetView(r.bloomTextures[i], nullptr, &r.bloomRTVs[i])) ||
                FAILED(r.device->CreateShaderResourceView(r.bloomTextures[i], nullptr, &r.bloomSRVs[i])))
            {
                EngineLog("Creating the bloom targets failed; bloom is off.");
                DestroyBloomTargets(r);
                return;
            }
        }
        r.bloomLevelCount = count;
    }

    static void DestroyScreenSpaceTargets(Renderer& r)
    {
        if (r.context)
        {
            ID3D11ShaderResourceView* nullViews[5] = {};
            r.context->PSSetShaderResources(10, 5, nullViews);
        }
        SafeRelease(r.sslSRV);
        SafeRelease(r.sslRTV);
        SafeRelease(r.ssl);
        SafeRelease(r.ssrSRV);
        SafeRelease(r.ssrRTV);
        SafeRelease(r.ssrColor);
        SafeRelease(r.historySRV);
        SafeRelease(r.historyColor);
        SafeRelease(r.taaHistorySRV);
        SafeRelease(r.taaHistory);
        r.historyValid = false;
        r.taaHistoryValid = false;
        SafeRelease(r.sslRawSRV);
        SafeRelease(r.sslRawRTV);
        SafeRelease(r.sslRaw);
        SafeRelease(r.prepassDepthSRV);
        SafeRelease(r.prepassDSV);
        SafeRelease(r.prepassDepth);
        SafeRelease(r.prepassNormalSRV);
        SafeRelease(r.prepassNormalRTV);
        SafeRelease(r.prepassNormal);
    }

    static bool CreateColorTarget(Renderer& r, UINT width, UINT height, DXGI_FORMAT format, ID3D11Texture2D** texture,
        ID3D11RenderTargetView** rtv, ID3D11ShaderResourceView** srv)
    {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return SUCCEEDED(r.device->CreateTexture2D(&desc, nullptr, texture)) &&
            SUCCEEDED(r.device->CreateRenderTargetView(*texture, nullptr, rtv)) &&
            SUCCEEDED(r.device->CreateShaderResourceView(*texture, nullptr, srv));
    }

    // Non-fatal: on failure AO and contact shadows stay off.
    static void CreateScreenSpaceTargets(Renderer& r)
    {
        if (!r.screenSpaceAvailable || r.ssl ||
            (!r.options.ambientOcclusion && !r.options.contactShadows && !r.options.screenSpaceReflections && !r.options.depthOfField &&
                !r.options.motionBlur && r.options.postAntiAliasing != PostAntiAliasing::TAA && !r.options.depthPrepass))
            return;
        const UINT width = static_cast<UINT>(std::max(r.renderWidth, 1));
        const UINT height = static_cast<UINT>(std::max(r.renderHeight, 1));
        bool ok = CreateColorTarget(r, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, &r.prepassNormal, &r.prepassNormalRTV, &r.prepassNormalSRV) &&
            CreateColorTarget(r, width, height, DXGI_FORMAT_R8G8_UNORM, &r.sslRaw, &r.sslRawRTV, &r.sslRawSRV) &&
            CreateColorTarget(r, width, height, DXGI_FORMAT_R8G8_UNORM, &r.ssl, &r.sslRTV, &r.sslSRV);
        if (ok)
        {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R32_TYPELESS;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
            D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
            dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
            dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
            srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            ok = SUCCEEDED(r.device->CreateTexture2D(&desc, nullptr, &r.prepassDepth)) &&
                SUCCEEDED(r.device->CreateDepthStencilView(r.prepassDepth, &dsvDesc, &r.prepassDSV)) &&
                SUCCEEDED(r.device->CreateShaderResourceView(r.prepassDepth, &srvDesc, &r.prepassDepthSRV));
        }
        const bool reflections = r.options.screenSpaceReflections && r.ssrPS;
        if (ok && reflections)
            ok = CreateColorTarget(r, width, height, kSceneColorFormat, &r.ssrColor, &r.ssrRTV, &r.ssrSRV);
        const bool taa = r.options.postAntiAliasing == PostAntiAliasing::TAA && r.taaPS;
        const bool sceneColorPasses = (r.options.depthOfField && r.dofPS) || taa || (r.options.motionBlur && r.motionBlurPS);
        if (ok && (reflections || sceneColorPasses))
        {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = kSceneColorFormat;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ok = SUCCEEDED(r.device->CreateTexture2D(&desc, nullptr, &r.historyColor)) &&
                SUCCEEDED(r.device->CreateShaderResourceView(r.historyColor, nullptr, &r.historySRV));
            if (ok && taa)
                ok = SUCCEEDED(r.device->CreateTexture2D(&desc, nullptr, &r.taaHistory)) &&
                    SUCCEEDED(r.device->CreateShaderResourceView(r.taaHistory, nullptr, &r.taaHistorySRV));
        }
        if (!ok)
        {
            EngineLog("Creating the screen-space targets failed; AO, contact shadows, reflections and depth of field are off.");
            DestroyScreenSpaceTargets(r);
        }
    }

    static void DestroySceneTargets(Renderer& r)
    {
        DestroyScreenSpaceTargets(r);
        DestroyPostAATargets(r);
        DestroyBloomTargets(r);
        SafeRelease(r.refractionSRV);
        SafeRelease(r.refractionColor);
        SafeRelease(r.sceneColorSRV);
        SafeRelease(r.sceneColorRTV);
        SafeRelease(r.sceneColor);
        SafeRelease(r.sceneColorMSRTV);
        SafeRelease(r.sceneColorMS);
        SafeRelease(r.dsv);
        SafeRelease(r.depthTexture);
    }

    static void DestroySwapchainTargets(Renderer& r)
    {
        SafeRelease(r.rtv);
        SafeRelease(r.backBuffer);
    }

    // Largest supported sample count <= requested (1, 2, 4, 8).
    static int ChooseMsaaSamples(Renderer& r, int requested)
    {
        for (int samples = std::clamp(requested, 1, 8); samples > 1; samples /= 2)
        {
            UINT colorQuality = 0, depthQuality = 0;
            if (SUCCEEDED(r.device->CheckMultisampleQualityLevels(kSceneColorFormat, samples, &colorQuality)) &&
                SUCCEEDED(r.device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, samples, &depthQuality)) &&
                colorQuality > 0 && depthQuality > 0)
                return samples;
        }
        return 1;
    }

    static bool CreateSceneTargets(Renderer& r)
    {
        r.msaaSamples = ChooseMsaaSamples(r, r.options.msaaSamples);
        const UINT width = static_cast<UINT>(std::max(r.renderWidth, 1));
        const UINT height = static_cast<UINT>(std::max(r.renderHeight, 1));

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = kSceneColorFormat;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = r.device->CreateTexture2D(&desc, nullptr, &r.sceneColor);
        if (SUCCEEDED(hr))
            hr = r.device->CreateRenderTargetView(r.sceneColor, nullptr, &r.sceneColorRTV);
        if (SUCCEEDED(hr))
            hr = r.device->CreateShaderResourceView(r.sceneColor, nullptr, &r.sceneColorSRV);
        if (FAILED(hr))
        {
            EngineLogf("Create HDR scene target failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        if (r.msaaSamples > 1)
        {
            D3D11_TEXTURE2D_DESC msDesc = desc;
            msDesc.SampleDesc.Count = static_cast<UINT>(r.msaaSamples);
            msDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
            hr = r.device->CreateTexture2D(&msDesc, nullptr, &r.sceneColorMS);
            if (SUCCEEDED(hr))
                hr = r.device->CreateRenderTargetView(r.sceneColorMS, nullptr, &r.sceneColorMSRTV);
            if (FAILED(hr))
            {
                EngineLogf("Create MSAA scene target failed: 0x%08X", static_cast<unsigned>(hr));
                return false;
            }
        }

        D3D11_TEXTURE2D_DESC depthDesc = desc;
        depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count = static_cast<UINT>(r.msaaSamples);
        depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        hr = r.device->CreateTexture2D(&depthDesc, nullptr, &r.depthTexture);
        if (SUCCEEDED(hr))
            hr = r.device->CreateDepthStencilView(r.depthTexture, nullptr, &r.dsv);
        if (FAILED(hr))
        {
            EngineLogf("Create depth target failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
        D3D11_TEXTURE2D_DESC refractionDesc = desc;
        refractionDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(r.device->CreateTexture2D(&refractionDesc, nullptr, &r.refractionColor)) ||
            FAILED(r.device->CreateShaderResourceView(r.refractionColor, nullptr, &r.refractionSRV)))
        {
            SafeRelease(r.refractionColor);
            EngineLog("Create refraction copy target failed; refractive materials draw without it.");
        }
        CreatePostAATargets(r);
        CreateBloomTargets(r);
        CreateScreenSpaceTargets(r);
        return true;
    }

    static bool CreateSwapchainTargets(Renderer& r)
    {
        HRESULT hr = r.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&r.backBuffer);
        if (FAILED(hr))
        {
            EngineLogf("GetBuffer failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        hr = r.device->CreateRenderTargetView(r.backBuffer, nullptr, &r.rtv);
        if (FAILED(hr))
        {
            EngineLogf("CreateRenderTargetView failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
        return true;
    }

    static bool CreateShadowArray(Renderer& r, GPUShadowArray& shadows, int slices, int resolution, const char* name)
    {
        DestroyShadowArray(shadows);
        if (slices <= 0 || resolution <= 0)
            return true;

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = static_cast<UINT>(resolution);
        desc.Height = static_cast<UINT>(resolution);
        desc.MipLevels = 1;
        desc.ArraySize = static_cast<UINT>(slices);
        desc.Format = DXGI_FORMAT_R32_TYPELESS;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = r.device->CreateTexture2D(&desc, nullptr, &shadows.texture);
        if (FAILED(hr))
        {
            EngineLogf("Create %s shadow maps failed (%d x %d): 0x%08X", name, slices, resolution, static_cast<unsigned>(hr));
            return false;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format = DXGI_FORMAT_R32_FLOAT;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        srvDesc.Texture2DArray.MipLevels = 1;
        srvDesc.Texture2DArray.ArraySize = static_cast<UINT>(slices);
        hr = r.device->CreateShaderResourceView(shadows.texture, &srvDesc, &shadows.srv);
        if (FAILED(hr))
        {
            DestroyShadowArray(shadows);
            return false;
        }

        shadows.sliceViews.resize(static_cast<size_t>(slices), nullptr);
        for (int slice = 0; slice < slices; ++slice)
        {
            D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
            dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
            dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
            dsvDesc.Texture2DArray.FirstArraySlice = static_cast<UINT>(slice);
            dsvDesc.Texture2DArray.ArraySize = 1;
            hr = r.device->CreateDepthStencilView(shadows.texture, &dsvDesc, &shadows.sliceViews[slice]);
            if (FAILED(hr))
            {
                DestroyShadowArray(shadows);
                return false;
            }
        }
        shadows.resolution = resolution;
        return true;
    }

    static bool CreateShadowTargets(Renderer& r)
    {
        const render::ShadowConfig config = render::GetShadowConfig(r.options.shadowQuality);
        render::InvalidateShadowCache(r.frame.shadowCache);
        return CreateShadowArray(r, r.cascadeShadows, config.cascadeCount, config.cascadeResolution, "cascade") &&
            CreateShadowArray(r, r.localShadows, config.atlasSize > 0 ? 1 : 0, config.atlasSize, "local");
    }

    static bool CreateDeviceAndSwapChain(Renderer& r, HWND hwnd)
    {

        UINT deviceFlags = 0;
#ifdef _DEBUG
        deviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

        D3D_FEATURE_LEVEL featureLevel;
        D3D_FEATURE_LEVEL requestedLevels[] = {
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0
        };

        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, deviceFlags,
            requestedLevels, ARRAYSIZE(requestedLevels), D3D11_SDK_VERSION, &r.device, &featureLevel, &r.context);

        if (FAILED(hr) && (deviceFlags & D3D11_CREATE_DEVICE_DEBUG) != 0)
        {
            EngineLog("D3D11 debug layer unavailable; retrying without it.");
            deviceFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, deviceFlags,
                requestedLevels, ARRAYSIZE(requestedLevels), D3D11_SDK_VERSION, &r.device, &featureLevel, &r.context);
        }

        if (FAILED(hr))
        {
            EngineLogf("D3D11CreateDevice failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        if (featureLevel < D3D_FEATURE_LEVEL_11_0)
        {
            EngineLogf("D3D11 device only supports feature level 0x%X; shader model 5.0 (feature level 11_0) is required.",
                static_cast<unsigned>(featureLevel));
            return false;
        }

        // Factory that created the device.
        IDXGIDevice* dxgiDevice = nullptr;
        IDXGIAdapter* adapter = nullptr;
        IDXGIFactory2* factory = nullptr;
        hr = r.device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice));
        if (SUCCEEDED(hr))
            hr = dxgiDevice->GetAdapter(&adapter);
        if (SUCCEEDED(hr))
            hr = adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
        SafeRelease(adapter);
        SafeRelease(dxgiDevice);
        if (FAILED(hr) || !factory)
        {
            EngineLogf("Failed to get the DXGI factory: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        // Tearing (vsync off without the compositor capping the frame rate) needs
        // DXGI 1.5 and a flip-model swapchain.
        IDXGIFactory5* factory5 = nullptr;
        if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void**>(&factory5))))
        {
            BOOL allowTearing = FALSE;
            if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing))))
                r.tearingSupported = allowTearing == TRUE;
            SafeRelease(factory5);
        }

        // Flip model (Windows 10+): lower latency, independent flip in borderless
        // fullscreen, required for tearing.
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = static_cast<UINT>(r.windowWidth);
        desc.Height = static_cast<UINT>(r.windowHeight);
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = r.tearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

        bool flipModel = true;
        IDXGISwapChain1* swapChain1 = nullptr;
        hr = factory->CreateSwapChainForHwnd(r.device, hwnd, &desc, nullptr, nullptr, &swapChain1);
        if (SUCCEEDED(hr))
        {
            r.swapChain = swapChain1;
            r.swapChainFlags = desc.Flags;
        }
        else
        {
            // Older systems: blt-model swapchain.
            EngineLogf("Flip-model swapchain unavailable (0x%08X); using the legacy swapchain.", static_cast<unsigned>(hr));
            r.tearingSupported = false;
            flipModel = false;
            DXGI_SWAP_CHAIN_DESC legacy = {};
            legacy.BufferDesc.Width = desc.Width;
            legacy.BufferDesc.Height = desc.Height;
            legacy.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            legacy.SampleDesc.Count = 1;
            legacy.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            legacy.BufferCount = 1;
            legacy.OutputWindow = hwnd;
            legacy.Windowed = TRUE;
            legacy.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            hr = factory->CreateSwapChain(r.device, &legacy, &r.swapChain);
            r.swapChainFlags = 0;
        }

        // Window modes (Alt+Enter, fullscreen) are handled by the engine through SDL.
        if (SUCCEEDED(hr))
            factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        SafeRelease(factory);

        if (FAILED(hr))
        {
            EngineLogf("Swapchain creation failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        EngineLogf("D3D11 swapchain: %s, tearing %s.",
            flipModel ? "flip model" : "legacy",
            r.tearingSupported ? "supported" : "not supported");
        return true;
    }

    // Fixed state objects

    static bool CreateRasterizerStates(Renderer& r)
    {
        D3D11_RASTERIZER_DESC solid = {};
        solid.FillMode = D3D11_FILL_SOLID;
        solid.CullMode = D3D11_CULL_BACK;
        solid.DepthClipEnable = TRUE;
        solid.MultisampleEnable = TRUE;

        D3D11_RASTERIZER_DESC solidNoCull = solid;
        solidNoCull.CullMode = D3D11_CULL_NONE;
        D3D11_RASTERIZER_DESC wire = solid;
        wire.FillMode = D3D11_FILL_WIREFRAME;
        D3D11_RASTERIZER_DESC wireNoCull = wire;
        wireNoCull.CullMode = D3D11_CULL_NONE;

        // Shadows: both faces (open brushes, foliage), slope-scaled bias against acne.
        D3D11_RASTERIZER_DESC shadow = {};
        shadow.FillMode = D3D11_FILL_SOLID;
        shadow.CullMode = D3D11_CULL_NONE;
        shadow.DepthClipEnable = TRUE;
        shadow.DepthBias = 1000;
        shadow.SlopeScaledDepthBias = 2.0f;
        shadow.DepthBiasClamp = 0.01f;

        const struct
        {
            const D3D11_RASTERIZER_DESC* desc;
            ID3D11RasterizerState** state;
        } states[] = {
            { &solid, &r.solidRS }, { &solidNoCull, &r.solidNoCullRS }, { &wire, &r.wireRS },
            { &wireNoCull, &r.wireNoCullRS }, { &shadow, &r.shadowRS }
        };
        for (const auto& entry : states)
        {
            const HRESULT hr = r.device->CreateRasterizerState(entry.desc, entry.state);
            if (FAILED(hr))
            {
                EngineLogf("Create rasterizer state failed: 0x%08X", static_cast<unsigned>(hr));
                return false;
            }
        }
        return true;
    }

    static bool CreateBlendStates(Renderer& r)
    {
        D3D11_BLEND_DESC opaque = {};
        opaque.RenderTarget[0].BlendEnable = FALSE;
        opaque.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

        HRESULT hr = r.device->CreateBlendState(&opaque, &r.opaqueBlendState);
        if (FAILED(hr))
        {
            EngineLogf("Create opaque blend state failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        D3D11_BLEND_DESC alpha = {};
        alpha.RenderTarget[0].BlendEnable = TRUE;
        alpha.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        alpha.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        alpha.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        alpha.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        alpha.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        alpha.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        alpha.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;

        hr = r.device->CreateBlendState(&alpha, &r.alphaBlendState);
        if (FAILED(hr))
        {
            EngineLogf("Create alpha blend state failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        return true;
    }

    static bool CreateDepthStates(Renderer& r)
    {
        D3D11_DEPTH_STENCIL_DESC depthWrite = {};
        depthWrite.DepthEnable = TRUE;
        depthWrite.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        depthWrite.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;

        HRESULT hr = r.device->CreateDepthStencilState(&depthWrite, &r.depthWriteState);
        if (FAILED(hr))
        {
            EngineLogf("Create depth write state failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        D3D11_DEPTH_STENCIL_DESC depthAlways = depthWrite;
        depthAlways.DepthFunc = D3D11_COMPARISON_ALWAYS;
        hr = r.device->CreateDepthStencilState(&depthAlways, &r.depthAlwaysState);
        if (FAILED(hr))
        {
            EngineLogf("Create depth always state failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        D3D11_DEPTH_STENCIL_DESC depthRead = depthWrite;
        depthRead.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;

        hr = r.device->CreateDepthStencilState(&depthRead, &r.depthReadState);
        if (FAILED(hr))
        {
            EngineLogf("Create depth read state failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        return true;
    }

    static void DestroyTextureSamplers(Renderer& r)
    {
        for (auto& [flags, sampler] : r.textureSamplers)
            SafeRelease(sampler);
        r.textureSamplers.clear();
    }

    static bool CreateMaterialSampler(Renderer& r)
    {
        SafeRelease(r.materialSampler);
        DestroyTextureSamplers(r);
        const int anisotropy = std::clamp(r.options.anisotropy, 1, 16);
        D3D11_SAMPLER_DESC samp = {};
        samp.Filter = anisotropy > 1 ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samp.MaxAnisotropy = static_cast<UINT>(anisotropy);
        samp.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
        samp.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
        samp.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        samp.MaxLOD = D3D11_FLOAT32_MAX;
        const HRESULT hr = r.device->CreateSamplerState(&samp, &r.materialSampler);
        if (FAILED(hr))
        {
            EngineLogf("Create material sampler failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
        return true;
    }

    static ID3D11SamplerState* GetTextureSampler(Renderer& r, uint32_t flags)
    {
        flags = TextureSamplerFlags(flags);
        if (flags == 0)
            return r.materialSampler;
        auto it = r.textureSamplers.find(flags);
        if (it != r.textureSamplers.end())
            return it->second;

        auto address = [](bool clamp, bool mirror)
        {
            return clamp ? D3D11_TEXTURE_ADDRESS_CLAMP : mirror ? D3D11_TEXTURE_ADDRESS_MIRROR : D3D11_TEXTURE_ADDRESS_WRAP;
        };
        const int anisotropy = std::clamp(r.options.anisotropy, 1, 16);
        D3D11_SAMPLER_DESC samp = {};
        if (flags & TextureFileFlag_PointFiltered)
            samp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        else if (flags & TextureFileFlag_NoMipFilter)
            samp.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        else if (!(flags & TextureFileFlag_NoAnisotropy) && anisotropy > 1)
            samp.Filter = D3D11_FILTER_ANISOTROPIC;
        else
            samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samp.MaxAnisotropy = samp.Filter == D3D11_FILTER_ANISOTROPIC ? static_cast<UINT>(anisotropy) : 1u;
        samp.AddressU = address(flags & TextureFileFlag_ClampU, flags & TextureFileFlag_MirrorU);
        samp.AddressV = address(flags & TextureFileFlag_ClampV, flags & TextureFileFlag_MirrorV);
        samp.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        samp.MaxLOD = D3D11_FLOAT32_MAX;
        ID3D11SamplerState* sampler = nullptr;
        if (FAILED(r.device->CreateSamplerState(&samp, &sampler)))
        {
            EngineLogf("Create texture sampler (flags 0x%X) failed", flags);
            return r.materialSampler;
        }
        return r.textureSamplers.emplace(flags, sampler).first->second;
    }

    static bool CreateSamplers(Renderer& r)
    {
        if (!CreateMaterialSampler(r))
            return false;

        D3D11_SAMPLER_DESC linear = {};
        linear.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        linear.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        linear.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        linear.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        linear.MaxLOD = D3D11_FLOAT32_MAX;
        HRESULT hr = r.device->CreateSamplerState(&linear, &r.linearClampSampler);
        if (FAILED(hr))
        {
            EngineLogf("Create linear sampler failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        // PCF: bilinear depth comparison; outside the map counts as lit.
        D3D11_SAMPLER_DESC shadow = {};
        shadow.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        shadow.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
        shadow.AddressV = D3D11_TEXTURE_ADDRESS_BORDER;
        shadow.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        shadow.BorderColor[0] = shadow.BorderColor[1] = shadow.BorderColor[2] = shadow.BorderColor[3] = 1.0f;
        shadow.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        shadow.MaxLOD = D3D11_FLOAT32_MAX;
        hr = r.device->CreateSamplerState(&shadow, &r.shadowSampler);
        if (FAILED(hr))
        {
            EngineLogf("Create shadow sampler failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
        return true;
    }

    static bool CreatePipelines(Renderer& r)
    {
        return CreateShaderPairFromBinaries(r, kEngineShaderMeshDefault, kEngineShaderMeshDefault, &r.meshVS, &r.meshPS, &r.meshLayout) &&
            CreateShaderPairFromBinaries(r, kEngineShaderShadow, kEngineShaderShadow, &r.shadowVS, &r.shadowPS, nullptr) &&
            CreateShaderPairFromBinaries(r, kEngineShaderSky, kEngineShaderSky, &r.skyVS, &r.skyPS, nullptr) &&
            CreateShaderPairFromBinaries(r, kEngineShaderBlit, kEngineShaderBlit, &r.tonemapVS, &r.tonemapPS, nullptr);
    }

    static void DestroyPostAAShaders(Renderer& r)
    {
        for (ID3D11ComputeShader*& shader : r.cmaa2Shaders)
            SafeRelease(shader);
        SafeRelease(r.presentPS);
        SafeRelease(r.presentVS);
        r.postAAAvailable = false;
    }

    // Non-fatal: without these shaders post AA stays off.
    static void CreatePostAAShaders(Renderer& r)
    {
        bool ok = CreateShaderPairFromBinaries(r, kEngineShaderPresent, kEngineShaderPresent, &r.presentVS, &r.presentPS, nullptr);
        const char* sources[Renderer::kCmaa2PassCount] = { kEngineShaderCmaa2Edges, kEngineShaderCmaa2DispatchArgs,
            kEngineShaderCmaa2ProcessCandidates, kEngineShaderCmaa2DeferredApply };
        for (int i = 0; ok && i < Renderer::kCmaa2PassCount; ++i)
        {
            std::vector<uint8_t> bytes;
            std::string error;
            if (!LoadCompiledShader(sources[i], ShaderStage::Compute, RendererBackend::D3D11, bytes, &error))
            {
                EngineLogf("%s", error.c_str());
                ok = false;
            }
            else if (FAILED(r.device->CreateComputeShader(bytes.data(), bytes.size(), nullptr, &r.cmaa2Shaders[i])))
            {
                EngineLogf("CreateComputeShader failed for %s", sources[i]);
                ok = false;
            }
        }
        if (!ok)
        {
            EngineLog("Post anti-aliasing (FXAA / CMAA2) is unavailable.");
            DestroyPostAAShaders(r);
            return;
        }
        r.postAAAvailable = true;
    }

    static void DestroyPostProcessResources(Renderer& r)
    {
        SafeRelease(r.bloomDownVS);
        SafeRelease(r.bloomDownPS);
        SafeRelease(r.bloomUpVS);
        SafeRelease(r.bloomUpPS);
        SafeRelease(r.additiveBlendState);
        SafeRelease(r.exposureHistogramCS);
        SafeRelease(r.exposureAdaptCS);
        SafeRelease(r.exposureCB);
        SafeRelease(r.histogramUAV);
        SafeRelease(r.histogramBuffer);
        SafeRelease(r.exposureStateSRV);
        SafeRelease(r.exposureStateUAV);
        SafeRelease(r.exposureStateBuffer);
        r.bloomAvailable = false;
        r.exposureAvailable = false;
        SafeRelease(r.prepassVS);
        SafeRelease(r.prepassPS);
        SafeRelease(r.sslVS);
        SafeRelease(r.sslPS);
        SafeRelease(r.sslBlurVS);
        SafeRelease(r.sslBlurPS);
        SafeRelease(r.ssrVS);
        SafeRelease(r.ssrPS);
        SafeRelease(r.dofVS);
        SafeRelease(r.dofPS);
        SafeRelease(r.taaVS);
        SafeRelease(r.taaPS);
        SafeRelease(r.motionBlurVS);
        SafeRelease(r.motionBlurPS);
        r.screenSpaceAvailable = false;
    }

    static bool CreateComputeShaderFromBinary(Renderer& r, const char* source, ID3D11ComputeShader** out)
    {
        std::vector<uint8_t> bytes;
        std::string error;
        if (!LoadCompiledShader(source, ShaderStage::Compute, RendererBackend::D3D11, bytes, &error))
        {
            EngineLogf("%s", error.c_str());
            return false;
        }
        if (FAILED(r.device->CreateComputeShader(bytes.data(), bytes.size(), nullptr, out)))
        {
            EngineLogf("CreateComputeShader failed for %s", source);
            return false;
        }
        return true;
    }

    static bool CreateStructuredBuffer(Renderer& r, UINT elements, UINT stride, bool shaderResource,
        ID3D11Buffer** outBuffer, ID3D11UnorderedAccessView** outUAV, ID3D11ShaderResourceView** outSRV)
    {
        std::vector<uint8_t> zeros(static_cast<size_t>(elements) * stride, 0);
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = elements * stride;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (shaderResource ? D3D11_BIND_SHADER_RESOURCE : 0);
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = stride;
        D3D11_SUBRESOURCE_DATA init = { zeros.data(), 0, 0 };
        if (FAILED(r.device->CreateBuffer(&desc, &init, outBuffer)) ||
            FAILED(r.device->CreateUnorderedAccessView(*outBuffer, nullptr, outUAV)))
            return false;
        return !shaderResource || SUCCEEDED(r.device->CreateShaderResourceView(*outBuffer, nullptr, outSRV));
    }

    // Non-fatal: bloom and eye adaptation are each switched off when their part fails.
    static void CreatePostProcessResources(Renderer& r)
    {
        D3D11_BLEND_DESC additive = {};
        additive.RenderTarget[0].BlendEnable = TRUE;
        additive.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        additive.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        additive.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        additive.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        additive.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        additive.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        additive.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        r.bloomAvailable = SUCCEEDED(r.device->CreateBlendState(&additive, &r.additiveBlendState)) &&
            CreateShaderPairFromBinaries(r, kEngineShaderBloomDownsample, kEngineShaderBloomDownsample, &r.bloomDownVS, &r.bloomDownPS, nullptr) &&
            CreateShaderPairFromBinaries(r, kEngineShaderBloomUpsample, kEngineShaderBloomUpsample, &r.bloomUpVS, &r.bloomUpPS, nullptr);
        if (!r.bloomAvailable)
            EngineLog("Bloom is unavailable.");

        D3D11_BUFFER_DESC cb = {};
        cb.ByteWidth = sizeof(render::ExposureCBData);
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        r.exposureAvailable = SUCCEEDED(r.device->CreateBuffer(&cb, nullptr, &r.exposureCB)) &&
            CreateComputeShaderFromBinary(r, kEngineShaderExposureHistogram, &r.exposureHistogramCS) &&
            CreateComputeShaderFromBinary(r, kEngineShaderExposureAdapt, &r.exposureAdaptCS) &&
            CreateStructuredBuffer(r, render::kHistogramBins, 4, false, &r.histogramBuffer, &r.histogramUAV, nullptr) &&
            CreateStructuredBuffer(r, render::kExposureStateFloats, 4, true, &r.exposureStateBuffer, &r.exposureStateUAV, &r.exposureStateSRV);
        if (!r.exposureAvailable)
            EngineLog("Auto exposure is unavailable; the manual exposure is used.");

        r.screenSpaceAvailable =
            CreateShaderPairFromBinaries(r, kEngineShaderDepthNormal, kEngineShaderDepthNormal, &r.prepassVS, &r.prepassPS, nullptr) &&
            CreateShaderPairFromBinaries(r, kEngineShaderScreenSpaceLighting, kEngineShaderScreenSpaceLighting, &r.sslVS, &r.sslPS, nullptr) &&
            CreateShaderPairFromBinaries(r, kEngineShaderScreenSpaceLightingBlur, kEngineShaderScreenSpaceLightingBlur, &r.sslBlurVS,
                &r.sslBlurPS, nullptr);
        if (!r.screenSpaceAvailable)
            EngineLog("Screen-space lighting is unavailable.");
        else
        {
            if (!CreateShaderPairFromBinaries(r, kEngineShaderScreenSpaceReflections, kEngineShaderScreenSpaceReflections, &r.ssrVS,
                    &r.ssrPS, nullptr))
                EngineLog("Screen-space reflections are unavailable.");
            if (!CreateShaderPairFromBinaries(r, kEngineShaderDepthOfField, kEngineShaderDepthOfField, &r.dofVS, &r.dofPS, nullptr))
                EngineLog("Depth of field is unavailable.");
            if (!CreateShaderPairFromBinaries(r, kEngineShaderTemporalAA, kEngineShaderTemporalAA, &r.taaVS, &r.taaPS, nullptr))
                EngineLog("TAA is unavailable.");
            if (!CreateShaderPairFromBinaries(r, kEngineShaderMotionBlur, kEngineShaderMotionBlur, &r.motionBlurVS, &r.motionBlurPS, nullptr))
                EngineLog("Motion blur is unavailable.");
        }
    }

    // CMAA2 on ldrColor, in place. D3D11 unbinds an SRV whose resource is bound
    // as a UAV, so the color is read through t0 in the first passes and written
    // through u0 only in the last one.
    static void RunCmaa2(Renderer& r)
    {
        ID3D11DeviceContext* ctx = r.context;
        ID3D11UnorderedAccessView* uavs[8] = { nullptr, r.cmaa2EdgesUAV, r.cmaa2BufferUAVs[0], r.cmaa2BufferUAVs[1],
            r.cmaa2BufferUAVs[2], r.cmaa2HeadsUAV, r.cmaa2BufferUAVs[3], r.cmaa2BufferUAVs[4] };
        ID3D11Buffer* indirectArgs = r.cmaa2Buffers[4];
        auto setUavs = [&](bool color, bool indirect)
        {
            uavs[0] = color ? r.ldrColorUAV : nullptr;
            uavs[7] = indirect ? r.cmaa2BufferUAVs[4] : nullptr; // not bound while it feeds DispatchIndirect
            ctx->CSSetUnorderedAccessViews(0, 8, uavs, nullptr);
        };

        ctx->CSSetShaderResources(0, 1, &r.ldrColorSRV);
        setUavs(false, false);
        ctx->CSSetShader(r.cmaa2Shaders[0], nullptr, 0);
        ctx->Dispatch(r.cmaa2GroupsX, r.cmaa2GroupsY, 1);

        setUavs(false, true);
        ctx->CSSetShader(r.cmaa2Shaders[1], nullptr, 0);
        ctx->Dispatch(2, 1, 1);

        setUavs(false, false);
        ctx->CSSetShader(r.cmaa2Shaders[2], nullptr, 0);
        ctx->DispatchIndirect(indirectArgs, 0);

        setUavs(false, true);
        ctx->CSSetShader(r.cmaa2Shaders[1], nullptr, 0);
        ctx->Dispatch(1, 2, 1);

        ID3D11ShaderResourceView* nullSRV = nullptr;
        ctx->CSSetShaderResources(0, 1, &nullSRV);
        setUavs(true, false);
        ctx->CSSetShader(r.cmaa2Shaders[3], nullptr, 0);
        ctx->DispatchIndirect(indirectArgs, 0);

        ID3D11UnorderedAccessView* nullUavs[8] = {};
        ctx->CSSetUnorderedAccessViews(0, 8, nullUavs, nullptr);
        ctx->CSSetShader(nullptr, nullptr, 0);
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
        if (!CreateShaderPairFromBinaries(r, vs, ps, &program.vertexShader, &program.pixelShader, &program.inputLayout))
        {
            EngineLogf("Failed to create shader program for \"%s\".", shader->name.c_str());
            r.gpuShaders.emplace(handle, GPUShaderProgram{});
            return nullptr;
        }

        auto inserted = r.gpuShaders.emplace(handle, program);
        return &inserted.first->second;
    }

    // Non-fatal: RenderDebug draws nothing without it.
    static bool CreateDebugPipeline(Renderer& r)
    {
        if (!CreateShaderPairFromBinaries(r, kEngineShaderDebugDraw, kEngineShaderDebugDraw, &r.debugVS, &r.debugPS, &r.debugLayout,
                kDebugInputLayout, ARRAYSIZE(kDebugInputLayout)))
            return false;
        D3D11_BUFFER_DESC cbDesc = {};
        cbDesc.ByteWidth = sizeof(render::DebugDrawCBData);
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        const HRESULT hr = r.device->CreateBuffer(&cbDesc, nullptr, &r.debugCB);
        if (FAILED(hr))
        {
            EngineLogf("Create debug draw constant buffer failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
        return true;
    }

    static bool CreateUiPipeline(Renderer& r)
    {
        if (!CreateShaderPairFromBinaries(r, kEngineShaderUi, kEngineShaderUi, &r.uiVS, &r.uiPS, &r.uiLayout,
                kUiInputLayout, ARRAYSIZE(kUiInputLayout)))
            return false;

        D3D11_BUFFER_DESC cbDesc = {};
        cbDesc.ByteWidth = 16; // float4 scaleOffset
        cbDesc.Usage = D3D11_USAGE_DYNAMIC;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        HRESULT hr = r.device->CreateBuffer(&cbDesc, nullptr, &r.uiCB);
        if (FAILED(hr))
        {
            EngineLogf("Create UI constant buffer failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        D3D11_BLEND_DESC blend = {};
        blend.RenderTarget[0].BlendEnable = TRUE;
        blend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        hr = r.device->CreateBlendState(&blend, &r.uiBlendState);
        if (FAILED(hr))
        {
            EngineLogf("Create UI blend state failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        raster.ScissorEnable = TRUE;
        hr = r.device->CreateRasterizerState(&raster, &r.uiRS);
        if (FAILED(hr))
        {
            EngineLogf("Create UI rasterizer state failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
        return true;
    }

    // Dynamic buffer holding at least `required` elements of `stride` bytes.
    static bool EnsureUiBuffer(Renderer& r, ID3D11Buffer*& buffer, UINT& capacity, size_t required, UINT stride, UINT bindFlags)
    {
        if (buffer && capacity >= required)
            return true;

        SafeRelease(buffer);
        capacity = 0;
        UINT newCapacity = 4096;
        while (newCapacity < required)
            newCapacity *= 2;

        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = newCapacity * stride;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = bindFlags;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        const HRESULT hr = r.device->CreateBuffer(&desc, nullptr, &buffer);
        if (FAILED(hr))
        {
            EngineLogf("Create UI buffer failed: 0x%08X", static_cast<unsigned>(hr));
            return false;
        }
        capacity = newCapacity;
        return true;
    }

    static bool UploadDynamic(Renderer& r, ID3D11Buffer* buffer, const void* data, size_t bytes)
    {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(r.context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return false;
        std::memcpy(mapped.pData, data, bytes);
        r.context->Unmap(buffer, 0);
        return true;
    }

    static bool CreateDynamicStructuredBuffer(Renderer& r, UINT elements, UINT stride, ID3D11Buffer** outBuffer, ID3D11ShaderResourceView** outSRV)
    {
        std::vector<uint8_t> zeros(static_cast<size_t>(elements) * stride, 0);
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = elements * stride;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        desc.StructureByteStride = stride;
        D3D11_SUBRESOURCE_DATA init = { zeros.data(), 0, 0 };
        return SUCCEEDED(r.device->CreateBuffer(&desc, &init, outBuffer)) &&
            SUCCEEDED(r.device->CreateShaderResourceView(*outBuffer, nullptr, outSRV));
    }

    static bool CreateClusterBuffers(Renderer& r)
    {
        if (CreateDynamicStructuredBuffer(r, render::kMaxClusterLights, sizeof(render::GPULight), &r.clusterLightBuffer, &r.clusterLightSRV) &&
            CreateDynamicStructuredBuffer(r, render::kClusterGridUints, sizeof(uint32_t), &r.clusterGridBuffer, &r.clusterGridSRV) &&
            CreateDynamicStructuredBuffer(r, render::kMaxClusterDecals, sizeof(render::GPUDecal), &r.decalBuffer, &r.decalSRV))
            return true;
        EngineLog("Create cluster light buffers failed");
        return false;
    }

    static void CreateParticleResources(Renderer& r)
    {
        if (!CreateShaderPairFromBinaries(r, kEngineShaderParticle, kEngineShaderParticle, &r.particleVS, &r.particlePS, &r.particleLayout,
                kParticleInputLayout, ARRAYSIZE(kParticleInputLayout)))
        {
            EngineLog("Particle shader unavailable; particles are not drawn.");
            return;
        }
        for (int i = 0; i < 3; ++i)
        {
            const ParticleBlend blend = static_cast<ParticleBlend>(i);
            D3D11_BLEND_DESC desc = {};
            D3D11_RENDER_TARGET_BLEND_DESC& rt = desc.RenderTarget[0];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = blend == ParticleBlend::Alpha ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_ONE;
            rt.DestBlend = blend == ParticleBlend::Additive ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
            rt.BlendOp = D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha = blend == ParticleBlend::Additive ? D3D11_BLEND_ZERO : D3D11_BLEND_ONE;
            rt.DestBlendAlpha = blend == ParticleBlend::Additive ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
            rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            if (FAILED(r.device->CreateBlendState(&desc, &r.particleBlendStates[i])))
            {
                EngineLog("Create particle blend state failed; particles are not drawn.");
                SafeRelease(r.particleVS);
                return;
            }
        }
    }

    static bool UploadParticleGeometry(Renderer& r, const render::ParticleGeometry& geometry)
    {
        if (!EnsureUiBuffer(r, r.particleVertexBuffer, r.particleVertexCapacity, geometry.vertices.size(), sizeof(ParticleVertex), D3D11_BIND_VERTEX_BUFFER) ||
            !EnsureUiBuffer(r, r.particleIndexBuffer, r.particleIndexCapacity, geometry.indices.size(), sizeof(uint32_t), D3D11_BIND_INDEX_BUFFER))
            return false;
        return UploadDynamic(r, r.particleVertexBuffer, geometry.vertices.data(), geometry.vertices.size() * sizeof(ParticleVertex)) &&
            UploadDynamic(r, r.particleIndexBuffer, geometry.indices.data(), geometry.indices.size() * sizeof(uint32_t));
    }

    static bool CreateConstantBuffers(Renderer& r)
    {
        const struct
        {
            UINT size;
            ID3D11Buffer** buffer;
            bool dynamic;
        } buffers[] = {
            { sizeof(render::SceneCBData), &r.sceneCB, false },
            { sizeof(render::SkyCBData), &r.skyCB, false },
            // Model constants change every draw: dynamic, written with
            // MAP_WRITE_DISCARD so only the used part of the 8 KB block is touched.
            { sizeof(render::ModelCBData), &r.modelCB, true },
            { sizeof(render::MaterialCBData), &r.materialCB, false },
            { sizeof(render::TonemapCBData), &r.tonemapCB, true },
        };
        for (const auto& entry : buffers)
        {
            D3D11_BUFFER_DESC cb = {};
            cb.ByteWidth = entry.size;
            cb.Usage = entry.dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
            cb.CPUAccessFlags = entry.dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
            cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            const HRESULT hr = r.device->CreateBuffer(&cb, nullptr, entry.buffer);
            if (FAILED(hr))
            {
                EngineLogf("Create constant buffer (%u bytes) failed: 0x%08X", entry.size, static_cast<unsigned>(hr));
                return false;
            }
        }
        return true;
    }

    static D3D11_VIEWPORT BuildPresentationViewport(const Renderer& r)
    {
        D3D11_VIEWPORT vp = {};
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;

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

        vp.Width = targetWidth;
        vp.Height = targetHeight;
        vp.TopLeftX = (static_cast<float>(r.windowWidth) - targetWidth) * 0.5f;
        vp.TopLeftY = (static_cast<float>(r.windowHeight) - targetHeight) * 0.5f;
        return vp;
    }

    // Textures

    static bool CreateTexture2D(Renderer& r, const std::vector<render::MipLevel>& levels, DXGI_FORMAT format, GPUTexture& out,
        TexturePixelFormat pixelFormat = TexturePixelFormat::RGBA8)
    {
        if (levels.empty())
            return false;
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = levels[0].width;
        desc.Height = levels[0].height;
        desc.MipLevels = static_cast<UINT>(levels.size());
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        std::vector<D3D11_SUBRESOURCE_DATA> init(levels.size());
        for (size_t i = 0; i < levels.size(); ++i)
        {
            init[i].pSysMem = levels[i].pixels.data();
            init[i].SysMemPitch = TextureRowPitch(pixelFormat, levels[i].width);
        }
        HRESULT hr = r.device->CreateTexture2D(&desc, init.data(), &out.texture);
        if (SUCCEEDED(hr))
            hr = r.device->CreateShaderResourceView(out.texture, nullptr, &out.srv);
        if (FAILED(hr))
        {
            EngineLogf("Create texture failed (%ux%u): 0x%08X", desc.Width, desc.Height, static_cast<unsigned>(hr));
            DestroyGPUTexture(out);
            return false;
        }
        return true;
    }

    // Copies new decal tiles into the atlases (created on first use).
    static void UploadDecalTiles(Renderer& r)
    {
        render::DecalAtlas& atlas = r.frame.decalAtlas;
        for (const render::DecalTileUpload& upload : atlas.uploads)
        {
            const int layer = upload.layer;
            GPUTexture& texture = r.decalAtlas[layer];
            const TexturePixelFormat pixelFormat = render::DecalAtlasFormat(layer, atlas.blockCompressed);
            if (!texture.texture)
            {
                D3D11_TEXTURE2D_DESC desc = {};
                desc.Width = desc.Height = static_cast<UINT>(render::kDecalAtlasSize);
                desc.MipLevels = static_cast<UINT>(render::kDecalAtlasMips);
                desc.ArraySize = 1;
                desc.Format = pixelFormat == TexturePixelFormat::RGBA8 ? (render::DecalAtlasSrgb(layer) ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM)
                    : layer == render::DecalAtlas_Base ? DXGI_FORMAT_BC7_UNORM_SRGB
                    : layer == render::DecalAtlas_Normal ? DXGI_FORMAT_BC5_UNORM : DXGI_FORMAT_BC7_UNORM;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                HRESULT hr = r.device->CreateTexture2D(&desc, nullptr, &texture.texture);
                if (SUCCEEDED(hr))
                    hr = r.device->CreateShaderResourceView(texture.texture, nullptr, &texture.srv);
                if (FAILED(hr))
                {
                    EngineLogf("Create decal atlas failed: 0x%08X", static_cast<unsigned>(hr));
                    DestroyGPUTexture(texture);
                    continue;
                }
            }
            for (size_t mip = 0; mip < upload.mips.size(); ++mip)
            {
                const render::MipLevel& level = upload.mips[mip];
                D3D11_BOX box = {};
                box.left = static_cast<UINT>(upload.x >> mip);
                box.top = static_cast<UINT>(upload.y >> mip);
                box.right = box.left + level.width;
                box.bottom = box.top + level.height;
                box.back = 1;
                r.context->UpdateSubresource(texture.texture, static_cast<UINT>(mip), &box, level.pixels.data(),
                    TextureRowPitch(pixelFormat, level.width), 0);
            }
        }
        atlas.uploads.clear();
    }

    static bool CreateWhiteTexture(Renderer& r)
    {
        const uint32_t pixel = 0xFFFFFFFFu;
        std::vector<render::MipLevel> levels(1);
        levels[0].width = levels[0].height = 1;
        levels[0].pixels.assign(reinterpret_cast<const uint8_t*>(&pixel), reinterpret_cast<const uint8_t*>(&pixel) + 4);
        return CreateTexture2D(r, levels, DXGI_FORMAT_R8G8B8A8_UNORM, r.whiteTexture);
    }

    // Failed loads are cached as empty so they aren't retried every frame.
    static ID3D11ShaderResourceView* GetMaterialTexture(Renderer& r, const std::string& path, render::TextureUsage usage,
        uint32_t* outSamplerFlags = nullptr)
    {
        if (outSamplerFlags)
            *outSamplerFlags = 0;
        if (path.empty())
            return nullptr;
        const std::string key = std::to_string(static_cast<int>(usage)) + "|" + path;
        auto it = r.gpuTextures.find(key);
        if (it != r.gpuTextures.end())
        {
            if (outSamplerFlags)
                *outSamplerFlags = it->second.samplerFlags;
            return it->second.srv;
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
            const DXGI_FORMAT format = usage == render::TextureUsage::Color ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
            CreateTexture2D(r, levels, format, texture);
        }
        else
        {
            // Feature level 11_0 is required, so every BC format can be sampled.
            const bool srgb = (file.flags & TextureFileFlag_Srgb) != 0;
            std::vector<render::MipLevel> levels(file.mipCount);
            for (uint32_t mip = 0; mip < file.mipCount; ++mip)
            {
                levels[mip].width = TextureMipWidth(file.width, mip);
                levels[mip].height = TextureMipWidth(file.height, mip);
                const uint8_t* begin = file.pixels.data() + TextureMipOffset(file, mip);
                levels[mip].pixels.assign(begin, begin + TextureMipByteSize(file.format, levels[mip].width, levels[mip].height));
            }
            DXGI_FORMAT format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
            switch (file.format)
            {
            case TexturePixelFormat::BC1: format = srgb ? DXGI_FORMAT_BC1_UNORM_SRGB : DXGI_FORMAT_BC1_UNORM; break;
            case TexturePixelFormat::BC4: format = DXGI_FORMAT_BC4_UNORM; break;
            case TexturePixelFormat::BC5: format = DXGI_FORMAT_BC5_UNORM; break;
            case TexturePixelFormat::BC7: format = srgb ? DXGI_FORMAT_BC7_UNORM_SRGB : DXGI_FORMAT_BC7_UNORM; break;
            case TexturePixelFormat::RGBA8: break;
            }
            CreateTexture2D(r, levels, format, texture, file.format);
        }
        texture.samplerFlags = TextureSamplerFlags(file.flags);
        if (outSamplerFlags)
            *outSamplerFlags = texture.samplerFlags;
        return r.gpuTextures.emplace(key, texture).first->second.srv;
    }

    // Binds the material's five textures (white where missing) and returns the
    // Has*Texture flags for the shader.
    static uint32_t BindMaterialTextures(Renderer& r, const MaterialData* material)
    {
        ID3D11ShaderResourceView* views[render::kMaterialTextureCount] = {};
        uint32_t samplerFlags[render::kMaterialTextureCount] = {};
        uint32_t flags = 0;
        if (material)
        {
            const struct
            {
                const std::string* path;
                render::TextureUsage usage;
                uint32_t flag;
            } slots[render::kMaterialTextureCount] = {
                { &material->baseTexturePath, render::TextureUsage::Color, MaterialFlag_HasBaseTexture },
                { &material->normalTexturePath, render::TextureUsage::Normal, MaterialFlag_HasNormalTexture },
                { &material->metallicRoughnessTexturePath, render::TextureUsage::Linear, MaterialFlag_HasMetallicRoughnessTexture },
                { &material->occlusionTexturePath, render::TextureUsage::Linear, MaterialFlag_HasOcclusionTexture },
                { &material->emissiveTexturePath, render::TextureUsage::Color, MaterialFlag_HasEmissiveTexture },
            };
            for (int i = 0; i < render::kMaterialTextureCount; ++i)
            {
                views[i] = GetMaterialTexture(r, *slots[i].path, slots[i].usage, &samplerFlags[i]);
                if (views[i])
                    flags |= slots[i].flag;
            }
        }
        for (ID3D11ShaderResourceView*& view : views)
        {
            if (!view)
                view = r.whiteTexture.srv;
        }
        r.context->PSSetShaderResources(0, render::kMaterialTextureCount, views);
        ID3D11SamplerState* samplers[render::kMaterialTextureCount] = {};
        for (int i = 0; i < render::kMaterialTextureCount; ++i)
            samplers[i] = GetTextureSampler(r, samplerFlags[i]);
        r.context->PSSetSamplers(0, render::kMaterialTextureCount, samplers);
        return flags;
    }

    static void UploadSkyCube(Renderer& r, const EnvironmentFileData& env)
    {
        DestroyGPUTexture(r.skyCube);
        const bool bc = env.skyFormat == EnvironmentSkyFormat::BC6H;
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = env.skyFaceSize;
        desc.Height = env.skyFaceSize;
        desc.MipLevels = env.skyMipCount;
        desc.ArraySize = 6;
        desc.Format = bc ? DXGI_FORMAT_BC6H_UF16 : DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;

        std::vector<D3D11_SUBRESOURCE_DATA> init(static_cast<size_t>(6 * env.skyMipCount));
        for (uint32_t face = 0; face < 6; ++face)
        {
            for (uint32_t mip = 0; mip < env.skyMipCount; ++mip)
            {
                const uint32_t size = std::max(env.skyFaceSize >> mip, 1u);
                D3D11_SUBRESOURCE_DATA& data = init[static_cast<size_t>(face * env.skyMipCount + mip)];
                data.pSysMem = env.sky.data() + EnvironmentSkyOffset(env, face, mip);
                data.SysMemPitch = bc ? ((size + 3u) / 4u) * 16u : size * 8u;
            }
        }
        HRESULT hr = r.device->CreateTexture2D(&desc, init.data(), &r.skyCube.texture);
        if (SUCCEEDED(hr))
            hr = r.device->CreateShaderResourceView(r.skyCube.texture, nullptr, &r.skyCube.srv);
        if (FAILED(hr))
        {
            EngineLogf("Create sky cube failed: 0x%08X", static_cast<unsigned>(hr));
            DestroyGPUTexture(r.skyCube);
        }
    }

    static bool UploadEnvironment(Renderer& r)
    {
        DestroyGPUTexture(r.environmentMap);
        const render::EnvironmentMaps& env = r.environment;

        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = static_cast<UINT>(env.faceSize);
        desc.Height = static_cast<UINT>(env.faceSize);
        desc.MipLevels = static_cast<UINT>(env.mipCount);
        desc.ArraySize = 6;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;

        std::vector<D3D11_SUBRESOURCE_DATA> init(static_cast<size_t>(6 * env.mipCount));
        for (int face = 0; face < 6; ++face)
        {
            for (int mip = 0; mip < env.mipCount; ++mip)
            {
                D3D11_SUBRESOURCE_DATA& data = init[static_cast<size_t>(face * env.mipCount + mip)];
                data.pSysMem = env.faces[mip][face].data();
                data.SysMemPitch = static_cast<UINT>(std::max(env.faceSize >> mip, 1)) * 8u;
            }
        }
        HRESULT hr = r.device->CreateTexture2D(&desc, init.data(), &r.environmentMap.texture);
        if (SUCCEEDED(hr))
            hr = r.device->CreateShaderResourceView(r.environmentMap.texture, nullptr, &r.environmentMap.srv);
        if (FAILED(hr))
        {
            EngineLogf("Create environment cube failed: 0x%08X", static_cast<unsigned>(hr));
            DestroyGPUTexture(r.environmentMap);
            return false;
        }
        return true;
    }

    // Meshes

    static bool UploadMeshBuffers(Renderer& r, const std::vector<RenderVertex>& vertices, const std::vector<uint32_t>& indices, GPUMesh& gpu)
    {
        gpu.indexCount = static_cast<UINT>(indices.empty() ? vertices.size() : indices.size());
        render::ComputeBoundingSphere(vertices.data(), vertices.size(), sizeof(RenderVertex), gpu.boundsCenter, gpu.boundsRadius);

        D3D11_BUFFER_DESC bd = {};
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(RenderVertex));
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init = {};
        init.pSysMem = vertices.data();
        if (FAILED(r.device->CreateBuffer(&bd, &init, &gpu.vertexBuffer)))
            return false;

        if (!indices.empty())
        {
            bd.ByteWidth = static_cast<UINT>(indices.size() * sizeof(uint32_t));
            bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            init.pSysMem = indices.data();
            if (FAILED(r.device->CreateBuffer(&bd, &init, &gpu.indexBuffer)))
            {
                SafeRelease(gpu.vertexBuffer);
                return false;
            }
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
            SafeRelease(it->second.vertexBuffer);
            SafeRelease(it->second.indexBuffer);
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

    static void DestroyRendererAssetCaches(Renderer& r)
    {
        render::InvalidateDecalAtlas(r.frame.decalAtlas);
        KES_ZONE_FN(RENDER);
        render::InvalidateShadowCache(r.frame.shadowCache);
        for (auto& pair : r.gpuTextures)
            DestroyGPUTexture(pair.second);
        r.gpuTextures.clear();

        for (auto& pair : r.gpuMeshes)
        {
            SafeRelease(pair.second.vertexBuffer);
            SafeRelease(pair.second.indexBuffer);
        }
        r.gpuMeshes.clear();

        for (auto& pair : r.gpuModelMeshes)
        {
            SafeRelease(pair.second.vertexBuffer);
            SafeRelease(pair.second.indexBuffer);
        }
        r.gpuModelMeshes.clear();

        for (auto& pair : r.gpuShaders)
        {
            SafeRelease(pair.second.inputLayout);
            SafeRelease(pair.second.pixelShader);
            SafeRelease(pair.second.vertexShader);
        }
        r.gpuShaders.clear();
    }

    void RendererPreloadAssets(Renderer& r, const AssetSystem& assets)
    {
        KES_ZONE_FN(RENDER);
        if (!r.device)
            return;
        const uint64_t startTicks = SDL_GetPerformanceCounter();

        // Textures are keyed by file path and survive a level change; everything
        // keyed by asset handles is rebuilt.
        const bool generationChanged = r.assetGeneration != assets.GetGeneration();
        if (generationChanged)
        {
            std::unordered_map<std::string, GPUTexture> textures;
            textures.swap(r.gpuTextures);
            DestroyRendererAssetCaches(r);
            r.gpuTextures.swap(textures);
            r.assetGeneration = assets.GetGeneration();
        }

        size_t meshCount = 0;
        for (MeshHandle handle = 1; handle < assets.GetMeshCount(); ++handle)
            meshCount += GetOrUploadMesh(r, handle, assets) ? 1 : 0;
        for (ModelHandle handle = 1; handle < assets.GetModelCount(); ++handle)
        {
            const KModelData* model = assets.GetModel(handle);
            for (uint32_t index = 0; model && index < static_cast<uint32_t>(model->meshes.size()); ++index)
                meshCount += GetOrUploadModelMesh(r, handle, index, assets) ? 1 : 0;
        }

        std::unordered_set<std::string> used;
        for (MaterialHandle handle = 1; handle < assets.GetMaterialCount(); ++handle)
        {
            const MaterialData* material = assets.GetMaterial(handle);
            if (!material)
                continue;
            const struct
            {
                const std::string* path;
                render::TextureUsage usage;
            } slots[] = {
                { &material->baseTexturePath, render::TextureUsage::Color },
                { &material->normalTexturePath, render::TextureUsage::Normal },
                { &material->metallicRoughnessTexturePath, render::TextureUsage::Linear },
                { &material->occlusionTexturePath, render::TextureUsage::Linear },
                { &material->emissiveTexturePath, render::TextureUsage::Color },
            };
            for (const auto& slot : slots)
            {
                if (slot.path->empty())
                    continue;
                GetMaterialTexture(r, *slot.path, slot.usage);
                used.insert(std::to_string(static_cast<int>(slot.usage)) + "|" + *slot.path);
            }
            if (material->shader != 0)
                GetOrCompileShaderProgram(r, material->shader, assets);
        }

        size_t evicted = 0;
        if (generationChanged)
        {
            for (auto it = r.gpuTextures.begin(); it != r.gpuTextures.end();)
            {
                if (used.count(it->first))
                {
                    ++it;
                    continue;
                }
                DestroyGPUTexture(it->second);
                it = r.gpuTextures.erase(it);
                ++evicted;
            }
        }
        const double ms = static_cast<double>(SDL_GetPerformanceCounter() - startTicks) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency());
        EngineLogf("Renderer preload: %zu mesh(es), %zu texture(s) resident, %zu released, %.1f ms.", meshCount, r.gpuTextures.size(), evicted, ms);
    }

    // Init / resize / options

    bool RendererInit(Renderer& r, SDL_Window* window, const NativeRenderSurface* native, const AppConfig& config)
    {
        r.windowWidth = config.windowWidth;
        r.windowHeight = config.windowHeight;
        r.renderWidth = config.renderWidth;
        r.renderHeight = config.renderHeight;
        r.preservePresentationAspect = config.preservePresentationAspect;
        r.preferIntegerPresentationScale = config.preferIntegerPresentationScale;
        r.vsync = config.vsync;

        HWND hwnd = native ? static_cast<HWND>(native->window)
                           : (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
        if (!hwnd || !CreateDeviceAndSwapChain(r, hwnd))
        {
            RendererShutdown(r);
            return false;
        }

#if KES_PROFILE_GPU
        r.gpuProfiler = TracyD3D11Context(r.device, r.context);
        TracyD3D11ContextName(r.gpuProfiler, "D3D11", 5);
#endif

        const bool ok = CreateSwapchainTargets(r) && CreateSceneTargets(r) && CreateShadowTargets(r) &&
            CreatePipelines(r) && CreateUiPipeline(r) && CreateConstantBuffers(r) &&
            CreateRasterizerStates(r) && CreateBlendStates(r) && CreateDepthStates(r) &&
            CreateSamplers(r) && CreateWhiteTexture(r) && CreateClusterBuffers(r);
        if (!ok)
        {
            RendererShutdown(r);
            return false;
        }
        CreateParticleResources(r); // non-fatal: particles aren't drawn on failure
        if (!CreateDebugPipeline(r)) // non-fatal: RenderDebug draws nothing
            EngineLog("Debug draw pipeline unavailable; RenderDebug is disabled.");
        CreatePostAAShaders(r); // non-fatal: post AA stays off on failure
        CreatePostAATargets(r);
        CreatePostProcessResources(r); // non-fatal as well
        CreateBloomTargets(r);
        CreateScreenSpaceTargets(r);

        EngineLogf("Renderer initialized successfully. window=%dx%d render=%dx%d, MSAA %dx.", r.windowWidth, r.windowHeight,
            r.renderWidth, r.renderHeight, r.msaaSamples);
        return true;
    }

    bool RendererResize(Renderer& r, int width, int height)
    {
        KES_ZONE_FN(RENDER);
        if (!r.swapChain || width <= 0 || height <= 0)
            return false;

        r.windowWidth = width;
        r.windowHeight = height;

        r.context->OMSetRenderTargets(0, nullptr, nullptr);
        DestroySwapchainTargets(r);

        HRESULT hr = r.swapChain->ResizeBuffers(
            0,
            static_cast<UINT>(width),
            static_cast<UINT>(height),
            DXGI_FORMAT_UNKNOWN,
            r.swapChainFlags); // must match the creation flags (ALLOW_TEARING)

        if (FAILED(hr))
        {
            SetFatalError(r, "ResizeBuffers", hr);
            return false;
        }

        if (CreateSwapchainTargets(r))
            return true;
        SetFatalError(r, "Creating the swapchain targets", r.device->GetDeviceRemovedReason());
        return false;
    }

    bool RendererSetRenderResolution(Renderer& r, int width, int height)
    {
        KES_ZONE_FN(RENDER);
        if (!r.swapChain || width <= 0 || height <= 0)
            return false;
        if (width == r.renderWidth && height == r.renderHeight)
            return true;

        r.renderWidth = width;
        r.renderHeight = height;
        r.context->OMSetRenderTargets(0, nullptr, nullptr);
        DestroySceneTargets(r);
        if (CreateSceneTargets(r))
            return true;
        SetFatalError(r, "Creating the scene targets", r.device->GetDeviceRemovedReason());
        return false;
    }

    void RendererSetVSync(Renderer& r, bool enabled)
    {
        r.vsync = enabled;
    }

    void RendererSetGraphicsOptions(Renderer& r, const GraphicsOptions& options)
    {
        const GraphicsOptions previous = r.options;
        r.options = options;
        if (!r.device || previous == options)
            return;

        r.context->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* nullViews[8] = {};
        r.context->PSSetShaderResources(0, 8, nullViews);
        if (previous.msaaSamples != options.msaaSamples)
        {
            DestroySceneTargets(r);
            if (!CreateSceneTargets(r))
                SetFatalError(r, "Creating the scene targets", r.device->GetDeviceRemovedReason());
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
            CreateMaterialSampler(r);
        static const char* const kPostAANames[] = { "off", "FXAA", "CMAA2", "TAA" };
        EngineLogf("Graphics options: MSAA %dx, post AA %s, bloom %s, shadows %d, anisotropy %dx.", r.msaaSamples,
            kPostAANames[static_cast<int>(r.taaPS && options.postAntiAliasing == PostAntiAliasing::TAA ? PostAntiAliasing::TAA : r.postAA)], r.bloomLevelCount > 0 ? "on" : "off", static_cast<int>(options.shadowQuality),
            std::clamp(options.anisotropy, 1, 16));
    }

    // Per-draw constants

    // Writes the model constants the shader reads (matrices, skin info, used skin
    // matrices) instead of the whole 8 KB block. The rest of the discarded buffer
    // is undefined, which is fine: the shader only reads skin matrices < count.
    static void UpdateModelConstants(Renderer& r, const Matrix4& wvp, const Matrix4& world, const float* skinMatrices, uint32_t skinMatrixCount,
        bool receiveDecals = true)
    {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(r.context->Map(r.modelCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return;
        uint8_t* dst = static_cast<uint8_t*>(mapped.pData);
        std::memcpy(dst + offsetof(render::ModelCBData, worldViewProj), wvp.m, sizeof(wvp.m));
        std::memcpy(dst + offsetof(render::ModelCBData, world), world.m, sizeof(world.m));
        if (skinMatrices && skinMatrixCount > 0)
            std::memcpy(dst + offsetof(render::ModelCBData, skinMatrices), skinMatrices, skinMatrixCount * 16u * sizeof(float));
        const float skinInfo[4] = { skinMatrixCount > 0 ? 1.0f : 0.0f, static_cast<float>(skinMatrixCount), receiveDecals ? 0.0f : 1.0f, 0.0f };
        std::memcpy(dst + offsetof(render::ModelCBData, skinInfo), skinInfo, sizeof(skinInfo));
        r.context->Unmap(r.modelCB, 0);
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

    static void BindFullscreenTriangle(Renderer& r)
    {
        ID3D11Buffer* noVB = nullptr;
        UINT zero = 0;
        r.context->IASetInputLayout(nullptr);
        r.context->IASetVertexBuffers(0, 1, &noVB, &zero, &zero);
        r.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }

    static void RenderSkyBackground(Renderer& r, const Camera& camera, const Scene& sceneObj)
    {
        if (sceneObj.GetFog().active || !sceneObj.GetSky().active)
            return;

        const float aspect = static_cast<float>(r.renderWidth) / static_cast<float>(r.renderHeight);
        const bool cubeSky = r.skyCube.srv != nullptr;
        const render::SkyCBData skyCB = render::BuildSkyConstants(sceneObj.GetSky(), camera, aspect, cubeSky);
        r.context->UpdateSubresource(r.skyCB, 0, nullptr, &skyCB, 0, 0);
        ID3D11ShaderResourceView* skyMap = cubeSky ? r.skyCube.srv : r.environmentMap.srv;
        r.context->PSSetShaderResources(0, 1, &skyMap);
        r.context->PSSetSamplers(0, 1, &r.linearClampSampler);

        const float blendFactor[4] = { 0, 0, 0, 0 };
        BindFullscreenTriangle(r);
        r.context->VSSetShader(r.skyVS, nullptr, 0);
        r.context->PSSetShader(r.skyPS, nullptr, 0);
        r.context->PSSetConstantBuffers(0, 1, &r.skyCB);
        r.context->RSSetState(r.solidNoCullRS);
        r.context->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
        r.context->OMSetDepthStencilState(r.depthReadState, 0);
        r.context->Draw(3, 0);
    }

    // Redundant-state filter for consecutive draws.
    struct DrawState
    {
        ID3D11RasterizerState* rs = nullptr;
        ID3D11InputLayout* layout = nullptr;
        ID3D11VertexShader* vs = nullptr;
        ID3D11PixelShader* ps = nullptr;
        ID3D11Buffer* vb = nullptr;
        ID3D11Buffer* ib = nullptr;
        const MaterialData* material = nullptr;
        bool haveMaterial = false;
    };

    static void DrawGPUMesh(Renderer& r, DrawState& state, const GPUMesh& gpuMesh, uint32_t firstIndex, uint32_t indexCount)
    {
        if (gpuMesh.vertexBuffer != state.vb)
        {
            UINT stride = sizeof(RenderVertex);
            UINT offset = 0;
            r.context->IASetVertexBuffers(0, 1, &gpuMesh.vertexBuffer, &stride, &offset);
            state.vb = gpuMesh.vertexBuffer;
        }
        if (gpuMesh.indexBuffer)
        {
            if (gpuMesh.indexBuffer != state.ib)
            {
                r.context->IASetIndexBuffer(gpuMesh.indexBuffer, DXGI_FORMAT_R32_UINT, 0);
                state.ib = gpuMesh.indexBuffer;
            }
            r.context->DrawIndexed(indexCount, firstIndex, 0);
        }
        else
        {
            r.context->Draw(indexCount, firstIndex);
        }
    }

    // Draws one scene object with `viewProj` (camera or shadow view), culled
    // against `frustum`. Shadow passes use the shadow program.
    static void DrawSceneObject(Renderer& r, DrawState& state, const DrawItem& item, const Matrix4& viewProj,
        const render::Frustum& frustum, const AssetSystem& assets, bool shadowPass, bool wireframe, bool prepass = false)
    {
        if (item.occluded && !shadowPass)
            return;
        if ((!item.skinned || item.boundsRadius > 0.0f) && !render::SphereInFrustum(frustum, item.boundsCenter, item.boundsRadius))
            return;
        const SceneObject& obj = *item.object;

        const bool doubleSided = IsDoubleSidedMaterial(item.material);
        ID3D11RasterizerState* rs = shadowPass ? r.shadowRS
                                               : (wireframe && !prepass ? (doubleSided ? r.wireNoCullRS : r.wireRS)
                                                                        : (doubleSided ? r.solidNoCullRS : r.solidRS));
        ID3D11InputLayout* layout = r.meshLayout;
        ID3D11VertexShader* vs = shadowPass ? r.shadowVS : prepass ? r.prepassVS : r.meshVS;
        ID3D11PixelShader* ps = shadowPass ? r.shadowPS : prepass ? r.prepassPS : r.meshPS;
        if (!shadowPass && !prepass && item.material && item.material->shader != 0)
        {
            if (GPUShaderProgram* custom = GetOrCompileShaderProgram(r, item.material->shader, assets))
            {
                layout = custom->inputLayout;
                vs = custom->vertexShader;
                ps = custom->pixelShader;
            }
        }
        if (rs != state.rs)
        {
            r.context->RSSetState(rs);
            state.rs = rs;
        }
        if (layout != state.layout)
        {
            r.context->IASetInputLayout(layout);
            state.layout = layout;
        }
        if (vs != state.vs)
        {
            r.context->VSSetShader(vs, nullptr, 0);
            state.vs = vs;
        }
        if (ps != state.ps)
        {
            r.context->PSSetShader(ps, nullptr, 0);
            state.ps = ps;
        }

        if (!state.haveMaterial || item.material != state.material)
        {
            const uint32_t textureFlags = BindMaterialTextures(r, item.material);
            const render::MaterialCBData cb = render::BuildMaterialConstants(item.material, textureFlags);
            r.context->UpdateSubresource(r.materialCB, 0, nullptr, &cb, 0, 0);
            state.material = item.material;
            state.haveMaterial = true;
        }

        // Skinned: glTF semantics, the skin matrices already place the mesh, so the mesh node's
        // own transform doesn't apply. Not culled (the bind-pose bounds don't cover the animation).
        const Matrix4 worldViewProj = render::MatrixMultiply(item.world, viewProj);
        const uint32_t matrixCount = item.skinned ? std::min<uint32_t>(obj.skinMatrixCount, SceneObject::MaxSkinMatrices) : 0u;
        UpdateModelConstants(r, worldViewProj, item.world, item.skinned ? obj.skinMatrices.data() : nullptr, matrixCount, obj.receiveDecals);
        DrawGPUMesh(r, state, *item.mesh, item.firstIndex, item.indexCount);
    }

    // In the scene pass after the transparent meshes (scene constants, samplers and globals bound).
    static void DrawParticles(Renderer& r, const AssetSystem& assets)
    {
        ID3D11DeviceContext* ctx = r.context;
        const UINT stride = sizeof(ParticleVertex);
        const UINT offset = 0;
        ctx->IASetVertexBuffers(0, 1, &r.particleVertexBuffer, &stride, &offset);
        ctx->IASetIndexBuffer(r.particleIndexBuffer, DXGI_FORMAT_R32_UINT, 0);
        ctx->IASetInputLayout(r.particleLayout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(r.particleVS, nullptr, 0);
        ctx->PSSetShader(r.particlePS, nullptr, 0);
        ctx->PSSetConstantBuffers(1, 1, &r.modelCB);
        ctx->RSSetState(r.solidNoCullRS);
        ctx->OMSetDepthStencilState(r.depthReadState, 0);
        const float blendFactor[4] = { 0, 0, 0, 0 };
        const Matrix4 identity = render::MatrixIdentity();
        for (const render::ParticleDraw& draw : r.particleGeometry.draws)
        {
            ctx->OMSetBlendState(r.particleBlendStates[static_cast<int>(draw.blend)], blendFactor, 0xFFFFFFFF);
            const MaterialData* material = assets.GetMaterial(draw.material);
            const uint32_t textureFlags = BindMaterialTextures(r, material);
            const render::MaterialCBData cb = render::BuildMaterialConstants(material, textureFlags);
            ctx->UpdateSubresource(r.materialCB, 0, nullptr, &cb, 0, 0);

            D3D11_MAPPED_SUBRESOURCE mapped = {};
            if (FAILED(ctx->Map(r.modelCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                continue;
            uint8_t* dst = static_cast<uint8_t*>(mapped.pData);
            std::memcpy(dst + offsetof(render::ModelCBData, worldViewProj), r.frame.viewProj.m, sizeof(identity.m));
            std::memcpy(dst + offsetof(render::ModelCBData, world), identity.m, sizeof(identity.m));
            float skinInfo[4];
            render::ParticleDrawFlags(draw, skinInfo);
            std::memcpy(dst + offsetof(render::ModelCBData, skinInfo), skinInfo, sizeof(skinInfo));
            ctx->Unmap(r.modelCB, 0);
            ctx->DrawIndexed(draw.indexCount, draw.firstIndex, 0);
        }
    }

    static void DrawScreenSpaceLightingPass(Renderer& r, ID3D11RenderTargetView* target, ID3D11VertexShader* vs, ID3D11PixelShader* ps,
        ID3D11ShaderResourceView* second, ID3D11ShaderResourceView* third = nullptr)
    {
        ID3D11ShaderResourceView* nullViews[3] = {};
        r.context->PSSetShaderResources(12, 3, nullViews);
        r.context->OMSetRenderTargets(1, &target, nullptr);
        r.context->VSSetShader(vs, nullptr, 0);
        r.context->PSSetShader(ps, nullptr, 0);
        ID3D11ShaderResourceView* inputs[3] = { r.prepassDepthSRV, second, third };
        r.context->PSSetShaderResources(12, 3, inputs);
        r.context->Draw(3, 0);
    }

    // t12 decals, t13-t15 decal atlases (the screen-space passes reuse t12-t14 for their inputs).
    static void BindDecalResources(Renderer& r)
    {
        ID3D11ShaderResourceView* views[1 + render::DecalAtlas_Count] = { r.decalSRV };
        for (int i = 0; i < render::DecalAtlas_Count; ++i)
            views[1 + i] = r.decalAtlas[i].srv ? r.decalAtlas[i].srv : r.whiteTexture.srv;
        r.context->PSSetShaderResources(12, 1 + render::DecalAtlas_Count, views);
    }

    // Depth + normal prepass of the opaque draws, then AO / contact shadows into r.ssl.
    static void RenderScreenSpaceLighting(Renderer& r, const AssetSystem& assets)
    {
        KES_ZONE(RENDER, "Screen-space lighting");
        ID3D11DeviceContext* ctx = r.context;
        ID3D11ShaderResourceView* nullViews[4] = {};
        ctx->PSSetShaderResources(10, 4, nullViews);
        {
            KES_D3D11_GPU_ZONE(r, "Depth prepass");
            ctx->OMSetRenderTargets(1, &r.prepassNormalRTV, r.prepassDSV);
            const float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            ctx->ClearRenderTargetView(r.prepassNormalRTV, clear);
            ctx->ClearDepthStencilView(r.prepassDSV, D3D11_CLEAR_DEPTH, 1.0f, 0);
            const D3D11_VIEWPORT vp = { 0.0f, 0.0f, static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight), 0.0f, 1.0f };
            ctx->RSSetViewports(1, &vp);
            const float blendFactor[4] = { 0, 0, 0, 0 };
            ctx->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
            ctx->OMSetDepthStencilState(r.depthWriteState, 0);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetConstantBuffers(0, 1, &r.sceneCB);
            ctx->VSSetConstantBuffers(1, 1, &r.modelCB);
            ctx->VSSetConstantBuffers(2, 1, &r.materialCB);
            ctx->PSSetConstantBuffers(0, 1, &r.sceneCB);
            ctx->PSSetConstantBuffers(1, 1, &r.modelCB);
            ctx->PSSetConstantBuffers(2, 1, &r.materialCB);
            ID3D11SamplerState* materialSamplers[render::kMaterialTextureCount] = { r.materialSampler, r.materialSampler, r.materialSampler,
                r.materialSampler, r.materialSampler };
            ctx->PSSetSamplers(0, render::kMaterialTextureCount, materialSamplers);
            ctx->PSSetSamplers(5, 1, &r.linearClampSampler);
            ctx->PSSetShaderResources(9, 1, &r.clusterGridSRV);
            BindDecalResources(r);
            DrawState state;
            for (const DrawItem& item : r.opaqueDrawItems)
                DrawSceneObject(r, state, item, r.frame.viewProj, r.frame.frustum, assets, false, false, true);
        }
        KES_D3D11_GPU_ZONE(r, "AO + contact shadows");
        BindFullscreenTriangle(r);
        ctx->RSSetState(r.solidNoCullRS);
        ctx->OMSetDepthStencilState(nullptr, 0);
        DrawScreenSpaceLightingPass(r, r.sslRawRTV, r.sslVS, r.sslPS, r.prepassNormalSRV);
        DrawScreenSpaceLightingPass(r, r.sslRTV, r.sslBlurVS, r.sslBlurPS, r.sslRawSRV);
        if (r.ssrRTV)
        {
            KES_D3D11_GPU_ZONE(r, "Reflections");
            ctx->PSSetSamplers(0, 1, &r.linearClampSampler);
            DrawScreenSpaceLightingPass(r, r.ssrRTV, r.ssrVS, r.ssrPS, r.prepassNormalSRV, r.historySRV);
        }
        ID3D11ShaderResourceView* nullInputs[3] = {};
        ctx->PSSetShaderResources(12, 3, nullInputs);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
    }

    // TAA, depth of field and motion blur, in that order, each on a fresh copy
    // of the scene color. The first copy also feeds next frame's reflections.
    static void RenderSceneColorPasses(Renderer& r, bool copyForReflections)
    {
        const render::SceneCBData& cb = r.frame.scene;
        const bool taa = cb.taaParams[2] > 0.5f;
        const bool dof = cb.dofParams[3] > 0.5f;
        const bool motionBlur = cb.motionBlurParams[2] > 0.5f;
        if (!copyForReflections && !taa && !dof && !motionBlur)
            return;
        ID3D11DeviceContext* ctx = r.context;
        ctx->CopyResource(r.historyColor, r.sceneColor);
        if (!taa && !dof && !motionBlur)
            return;

        BindFullscreenTriangle(r);
        ctx->RSSetState(r.solidNoCullRS);
        ctx->OMSetDepthStencilState(nullptr, 0);
        const float blendFactor[4] = { 0, 0, 0, 0 };
        ctx->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
        const D3D11_VIEWPORT vp = { 0.0f, 0.0f, static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight), 0.0f, 1.0f };
        ctx->RSSetViewports(1, &vp);
        ctx->PSSetConstantBuffers(0, 1, &r.sceneCB);
        ctx->PSSetSamplers(0, 1, &r.linearClampSampler);
        ID3D11ShaderResourceView* nullInputs[3] = {};
        const auto finishPass = [&]()
        {
            ctx->PSSetShaderResources(12, 3, nullInputs);
            ctx->OMSetRenderTargets(0, nullptr, nullptr);
        };

        bool historyIsScene = true;
        if (taa)
        {
            KES_D3D11_GPU_ZONE(r, "TAA");
            DrawScreenSpaceLightingPass(r, r.sceneColorRTV, r.taaVS, r.taaPS, r.taaHistorySRV, r.historySRV);
            finishPass();
            ctx->CopyResource(r.taaHistory, r.sceneColor);
            r.taaHistoryValid = true;
            historyIsScene = false;
        }
        if (dof)
        {
            KES_D3D11_GPU_ZONE(r, "Depth of field");
            if (!historyIsScene)
                ctx->CopyResource(r.historyColor, r.sceneColor);
            DrawScreenSpaceLightingPass(r, r.sceneColorRTV, r.dofVS, r.dofPS, nullptr, r.historySRV);
            finishPass();
            historyIsScene = false;
        }
        if (motionBlur)
        {
            KES_D3D11_GPU_ZONE(r, "Motion blur");
            if (!historyIsScene)
                ctx->CopyResource(r.historyColor, r.sceneColor);
            DrawScreenSpaceLightingPass(r, r.sceneColorRTV, r.motionBlurVS, r.motionBlurPS, nullptr, r.historySRV);
            finishPass();
        }
    }

    static void RenderShadowMaps(Renderer& r, const AssetSystem& assets)
    {
        if (r.frame.shadowViews.empty())
            return;
        KES_ZONE(RENDER, "Shadow maps");
        KES_D3D11_GPU_ZONE(r, "Shadows");

        // The arrays are written now and sampled by the scene pass.
        ID3D11ShaderResourceView* nullViews[3] = {};
        r.context->PSSetShaderResources(5, 3, nullViews);

        const float blendFactor[4] = { 0, 0, 0, 0 };
        r.context->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
        r.context->OMSetDepthStencilState(r.depthWriteState, 0);
        r.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.context->VSSetConstantBuffers(0, 1, &r.sceneCB);
        r.context->VSSetConstantBuffers(1, 1, &r.modelCB);
        r.context->VSSetConstantBuffers(2, 1, &r.materialCB);
        r.context->PSSetConstantBuffers(2, 1, &r.materialCB);
        ID3D11SamplerState* materialSamplers[render::kMaterialTextureCount] = { r.materialSampler, r.materialSampler, r.materialSampler, r.materialSampler, r.materialSampler };
        r.context->PSSetSamplers(0, render::kMaterialTextureCount, materialSamplers);

        const auto drawCasters = [&](const render::ShadowView& view)
        {
            // The light's frustum (far plane = range for local lights) culls casters.
            const render::Frustum frustum = render::ExtractFrustum(view.viewProj);
            DrawState state;
            for (const DrawItem& item : r.opaqueDrawItems)
            {
                if (CastsShadows(item.material))
                    DrawSceneObject(r, state, item, view.viewProj, frustum, assets, true, false);
            }
        };

        for (const render::ShadowView& view : r.frame.shadowViews)
        {
            if (!view.cascade || view.slice >= static_cast<int>(r.cascadeShadows.sliceViews.size()))
                continue;
            ID3D11DepthStencilView* dsv = r.cascadeShadows.sliceViews[static_cast<size_t>(view.slice)];
            r.context->OMSetRenderTargets(0, nullptr, dsv);
            r.context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
            D3D11_VIEWPORT vp = {};
            vp.Width = vp.Height = static_cast<float>(r.cascadeShadows.resolution);
            vp.MaxDepth = 1.0f;
            r.context->RSSetViewports(1, &vp);
            drawCasters(view);
        }

        // Local tiles share the atlas, so a tile is cleared on its own: a
        // fullscreen triangle squeezed into it with the depth range at 1.
        if (r.localShadows.sliceViews.empty())
            return;
        r.context->OMSetRenderTargets(0, nullptr, r.localShadows.sliceViews[0]);
        for (const render::ShadowView& view : r.frame.shadowViews)
        {
            if (view.cascade)
                continue;
            D3D11_VIEWPORT vp = {};
            vp.TopLeftX = static_cast<float>(view.x);
            vp.TopLeftY = static_cast<float>(view.y);
            vp.Width = vp.Height = static_cast<float>(view.size);
            vp.MinDepth = vp.MaxDepth = 1.0f;
            r.context->RSSetViewports(1, &vp);
            r.context->OMSetDepthStencilState(r.depthAlwaysState, 0);
            r.context->RSSetState(r.solidNoCullRS);
            r.context->IASetInputLayout(nullptr);
            r.context->VSSetShader(r.tonemapVS, nullptr, 0);
            r.context->PSSetShader(nullptr, nullptr, 0);
            r.context->Draw(3, 0);

            vp.MinDepth = 0.0f;
            r.context->RSSetViewports(1, &vp);
            r.context->OMSetDepthStencilState(r.depthWriteState, 0);
            drawCasters(view);
        }
    }

    static void RunAutoExposure(Renderer& r, const render::ExposureCBData& constants)
    {
        ID3D11DeviceContext* ctx = r.context;
        UploadDynamic(r, r.exposureCB, &constants, sizeof(constants));
        ctx->CSSetConstantBuffers(0, 1, &r.exposureCB);

        ctx->CSSetShaderResources(0, 1, &r.sceneColorSRV);
        ctx->CSSetUnorderedAccessViews(0, 1, &r.histogramUAV, nullptr);
        ctx->CSSetShader(r.exposureHistogramCS, nullptr, 0);
        ctx->Dispatch((static_cast<UINT>(r.renderWidth) + 15) / 16, (static_cast<UINT>(r.renderHeight) + 15) / 16, 1);

        ID3D11ShaderResourceView* nullSRV = nullptr;
        ctx->CSSetShaderResources(0, 1, &nullSRV);
        ID3D11UnorderedAccessView* uavs[2] = { r.histogramUAV, r.exposureStateUAV };
        ctx->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
        ctx->CSSetShader(r.exposureAdaptCS, nullptr, 0);
        ctx->Dispatch(1, 1, 1);

        ID3D11UnorderedAccessView* nullUavs[2] = {};
        ctx->CSSetUnorderedAccessViews(0, 2, nullUavs, nullptr);
        ctx->CSSetShader(nullptr, nullptr, 0);
    }

    static void RunBloom(Renderer& r, float radius)
    {
        ID3D11DeviceContext* ctx = r.context;
        ID3D11ShaderResourceView* nullSRV = nullptr;
        const float blendFactor[4] = { 0, 0, 0, 0 };
        BindFullscreenTriangle(r);
        ctx->RSSetState(r.solidNoCullRS);
        ctx->OMSetDepthStencilState(nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &r.tonemapCB);
        ctx->PSSetSamplers(0, 1, &r.linearClampSampler);

        auto drawLevel = [&](int target, ID3D11ShaderResourceView* source, float sourceWidth, float sourceHeight, float z)
        {
            render::BlitCBData constants = { { 1.0f / sourceWidth, 1.0f / sourceHeight, z, 0.0f } };
            UploadDynamic(r, r.tonemapCB, &constants, sizeof(constants));
            ctx->PSSetShaderResources(0, 1, &nullSRV);
            ctx->OMSetRenderTargets(1, &r.bloomRTVs[target], nullptr);
            const D3D11_VIEWPORT vp = { 0.0f, 0.0f, static_cast<float>(r.bloomSizes[target][0]), static_cast<float>(r.bloomSizes[target][1]), 0.0f, 1.0f };
            ctx->RSSetViewports(1, &vp);
            ctx->PSSetShaderResources(0, 1, &source);
            ctx->Draw(3, 0);
        };

        ctx->VSSetShader(r.bloomDownVS, nullptr, 0);
        ctx->PSSetShader(r.bloomDownPS, nullptr, 0);
        ctx->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
        for (int i = 0; i < r.bloomLevelCount; ++i)
        {
            if (i == 0)
                drawLevel(0, r.sceneColorSRV, static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight), 1.0f);
            else
                drawLevel(i, r.bloomSRVs[i - 1], static_cast<float>(r.bloomSizes[i - 1][0]), static_cast<float>(r.bloomSizes[i - 1][1]), 0.0f);
        }

        ctx->VSSetShader(r.bloomUpVS, nullptr, 0);
        ctx->PSSetShader(r.bloomUpPS, nullptr, 0);
        ctx->OMSetBlendState(r.additiveBlendState, blendFactor, 0xFFFFFFFF);
        for (int i = r.bloomLevelCount - 1; i > 0; --i)
            drawLevel(i - 1, r.bloomSRVs[i], static_cast<float>(r.bloomSizes[i][0]), static_cast<float>(r.bloomSizes[i][1]), radius);

        ctx->PSSetShaderResources(0, 1, &nullSRV);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
    }

    // Eye adaptation and bloom on the resolved scene; fills r.tonemap.
    static void RenderPostProcess(Renderer& r, const SceneState& scene, const Scene& sceneObj)
    {
        const PostProcessSettings& post = sceneObj.GetPostProcess();
        const bool autoExposure = r.exposureAvailable && post.autoExposure;
        const bool bloom = r.bloomLevelCount > 0 && post.bloomIntensity > 0.0f;
        r.tonemap = render::BuildTonemapConstants(scene, post, autoExposure, bloom ? r.bloomLevelCount : 0, r.renderWidth, r.renderHeight);

        if (autoExposure)
        {
            KES_D3D11_GPU_ZONE(r, "Auto exposure");
            const bool reset = r.exposureResetSerial != sceneObj.GetExposureResetSerial() || !r.autoExposureWasOn;
            r.exposureResetSerial = sceneObj.GetExposureResetSerial();
            RunAutoExposure(r, render::BuildExposureConstants(post, scene.deltaTime, reset, r.renderWidth, r.renderHeight));
        }
        r.autoExposureWasOn = autoExposure;

        if (bloom)
        {
            KES_D3D11_GPU_ZONE(r, "Bloom");
            RunBloom(r, std::clamp(post.bloomRadius, 0.0f, 4.0f));
        }
    }

    void RendererRenderScene(Renderer& r, const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets)
    {
        if (!r.sceneColor || !r.dsv || (r.msaaSamples > 1 && !r.sceneColorMSRTV))
            return;
        if (r.assetGeneration != assets.GetGeneration())
        {
            DestroyRendererAssetCaches(r);
            r.assetGeneration = assets.GetGeneration();
        }

        KES_D3D11_GPU_ZONE(r, "Scene");
        const float aspect = static_cast<float>(r.renderWidth) / static_cast<float>(r.renderHeight);

        // Ambient environment, rebuilt when the sky (or flat ambient) changes.
        const uint64_t environmentKey = render::EnvironmentKey(scene, sceneObj, assets);
        if (environmentKey != r.environment.key || !r.environmentMap.srv)
        {
            KES_ZONE(RENDER, "Build environment");
            render::BuildEnvironment(scene, sceneObj, assets, r.environment);
            UploadEnvironment(r);
        }
        const uint64_t skyCubeKey = render::SkyCubeKey(sceneObj, assets);
        if (skyCubeKey != r.skyCubeKey)
        {
            KES_ZONE(RENDER, "Upload sky cube");
            r.skyCubeKey = skyCubeKey;
            DestroyGPUTexture(r.skyCube);
            if (const EnvironmentFileData* file = render::ActiveEnvironmentFile(sceneObj, assets))
                UploadSkyCube(r, *file);
        }

        render::BuildFrameSetup(r.frame, scene, camera, sceneObj, aspect, r.options);
        r.frame.decalAtlas.blockCompressed = true;
        render::UpdateDecals(r.frame, assets);
        UploadDecalTiles(r);
        render::ApplyEnvironment(r.environment, sceneObj, r.frame.scene);
        // Reflections need a history first, so the prepass and the copy run before they show.
        const bool reflectionsWanted = r.ssrRTV && render::WantsScreenReflections(sceneObj.GetPostProcess(), r.options);
        if (!reflectionsWanted)
            r.historyValid = false;
        float unjitteredViewProj[16];
        std::memcpy(unjitteredViewProj, r.frame.scene.viewProj, sizeof(unjitteredViewProj));
        const bool taaActive = r.options.postAntiAliasing == PostAntiAliasing::TAA && r.taaHistory && r.taaPS;
        if (taaActive)
            render::ApplyTemporalJitter(r.frame, r.taaFrameIndex++, r.renderWidth, r.renderHeight);
        render::ScreenSpaceAvailability screenSpaceAvailability;
        screenSpaceAvailability.lighting = r.sslSRV != nullptr;
        screenSpaceAvailability.reflections = r.ssrRTV != nullptr && r.historyValid;
        screenSpaceAvailability.depthOfField = r.historyColor && r.dofPS;
        screenSpaceAvailability.temporalAA = taaActive;
        screenSpaceAvailability.temporalHistory = r.taaHistoryValid;
        screenSpaceAvailability.motionBlur = r.historyColor && r.motionBlurPS;
        screenSpaceAvailability.prevViewProj = r.havePrevViewProj ? r.prevViewProj : nullptr;
        render::SetScreenSpaceLighting(r.frame.scene, sceneObj.GetPostProcess(), r.options, r.renderWidth, r.renderHeight, screenSpaceAvailability);
        std::memcpy(r.prevViewProj, unjitteredViewProj, sizeof(r.prevViewProj));
        r.havePrevViewProj = true;
        bool prepass = render::WantsDepthPrepass(r.frame.scene) || reflectionsWanted || (r.options.depthPrepass && r.prepassDepthSRV);
        std::memcpy(r.debugViewProj, unjitteredViewProj, sizeof(r.debugViewProj));
        r.debugNearPlane = camera.nearPlane;
        r.debugFarPlane = camera.farPlane;
        if (!r.cascadeShadows.srv)
        {
            r.frame.scene.shadowParams[3] = 0.0f;
            r.frame.shadowViews.clear();
        }
        r.context->UpdateSubresource(r.sceneCB, 0, nullptr, &r.frame.scene, 0, 0);
        if (!r.frame.clusterLights.empty())
        {
            UploadDynamic(r, r.clusterLightBuffer, r.frame.clusterLights.data(), r.frame.clusterLights.size() * sizeof(render::GPULight));
            UploadDynamic(r, r.clusterGridBuffer, r.frame.clusterGrid.data(), r.frame.clusterGrid.size() * sizeof(uint32_t));
        }
        else if (!r.frame.decals.empty())
            UploadDynamic(r, r.clusterGridBuffer, r.frame.clusterGrid.data(), r.frame.clusterGrid.size() * sizeof(uint32_t));
        if (!r.frame.decals.empty())
            UploadDynamic(r, r.decalBuffer, r.frame.decals.data(), r.frame.decals.size() * sizeof(render::GPUDecal));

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

        if (r.cascadeShadows.srv && r.localShadows.srv)
        {
            render::GatherShadowCasters(opaqueItems, [](const MaterialData* m) { return CastsShadows(m); }, r.shadowCasters);
            render::UpdateLocalShadows(r.frame, r.shadowCasters);
        }
        const bool refraction = r.refractionSRV && render::AnyRefractiveDraw(transparentItems);
        if (refraction && r.prepassDepthSRV)
            prepass = true;
        r.prepassThisFrame = prepass;
        render::SetRefractionAvailability(r.frame.scene, refraction, refraction && prepass && r.prepassDepthSRV);
        if (refraction)
            r.context->UpdateSubresource(r.sceneCB, 0, nullptr, &r.frame.scene, 0, 0);
        RenderShadowMaps(r, assets);
        if (prepass)
            RenderScreenSpaceLighting(r, assets);

        // HDR scene pass
        ID3D11RenderTargetView* sceneRTV = r.msaaSamples > 1 ? r.sceneColorMSRTV : r.sceneColorRTV;
        r.context->OMSetRenderTargets(1, &sceneRTV, r.dsv);
        D3D11_VIEWPORT vp = {};
        vp.Width = static_cast<FLOAT>(r.renderWidth);
        vp.Height = static_cast<FLOAT>(r.renderHeight);
        vp.MaxDepth = 1.0f;
        r.context->RSSetViewports(1, &vp);

        float clearColor[4] = {};
        BuildClearColor(sceneObj, clearColor);
        r.context->ClearRenderTargetView(sceneRTV, clearColor);
        r.context->ClearDepthStencilView(r.dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

        RenderSkyBackground(r, camera, sceneObj);

        r.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.context->VSSetConstantBuffers(0, 1, &r.sceneCB);
        r.context->VSSetConstantBuffers(1, 1, &r.modelCB);
        r.context->VSSetConstantBuffers(2, 1, &r.materialCB);
        r.context->PSSetConstantBuffers(0, 1, &r.sceneCB);
        r.context->PSSetConstantBuffers(2, 1, &r.materialCB);
        ID3D11SamplerState* samplers[7] = { r.materialSampler, r.materialSampler, r.materialSampler, r.materialSampler,
            r.materialSampler, r.linearClampSampler, r.shadowSampler };
        r.context->PSSetSamplers(0, 7, samplers);
        ID3D11ShaderResourceView* globals[5] = { r.environmentMap.srv, r.cascadeShadows.srv, r.localShadows.srv, r.clusterLightSRV, r.clusterGridSRV };
        r.context->PSSetShaderResources(5, 5, globals);
        ID3D11ShaderResourceView* screenSpace[2] = { prepass ? r.sslSRV : r.whiteTexture.srv,
            prepass && r.ssrSRV ? r.ssrSRV : r.whiteTexture.srv };
        r.context->PSSetShaderResources(10, 2, screenSpace);
        r.context->PSSetConstantBuffers(1, 1, &r.modelCB);
        BindDecalResources(r);

        const float blendFactor[4] = { 0, 0, 0, 0 };
        DrawState state;
        {
            KES_ZONE(RENDER, "Draw opaque");
            KES_D3D11_GPU_ZONE(r, "Opaque");
            r.context->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
            r.context->OMSetDepthStencilState(r.depthWriteState, 0);
            for (const DrawItem& item : opaqueItems)
                DrawSceneObject(r, state, item, r.frame.viewProj, r.frame.frustum, assets, false, scene.wireframe);
        }
        if (refraction)
        {
            KES_D3D11_GPU_ZONE(r, "Refraction copy");
            if (r.msaaSamples > 1)
                r.context->ResolveSubresource(r.refractionColor, 0, r.sceneColorMS, 0, kSceneColorFormat);
            else
                r.context->CopyResource(r.refractionColor, r.sceneColor);
            ID3D11ShaderResourceView* refractionViews[2] = { r.refractionSRV, prepass && r.prepassDepthSRV ? r.prepassDepthSRV : r.whiteTexture.srv };
            r.context->PSSetShaderResources(16, 2, refractionViews);
        }
        {
            KES_ZONE(RENDER, "Draw transparent");
            KES_D3D11_GPU_ZONE(r, "Transparent");
            r.context->OMSetBlendState(r.alphaBlendState, blendFactor, 0xFFFFFFFF);
            r.context->OMSetDepthStencilState(r.depthReadState, 0);
            for (const DrawItem& item : transparentItems)
                DrawSceneObject(r, state, item, r.frame.viewProj, r.frame.frustum, assets, false, scene.wireframe);
        }
        render::BuildParticleGeometry(sceneObj, camera, r.particleGeometry);
        if (!r.particleGeometry.draws.empty() && r.particleVS && UploadParticleGeometry(r, r.particleGeometry))
        {
            KES_ZONE(RENDER, "Draw particles");
            KES_D3D11_GPU_ZONE(r, "Particles");
            DrawParticles(r, assets);
        }

        if (r.msaaSamples > 1)
        {
            KES_D3D11_GPU_ZONE(r, "MSAA resolve");
            r.context->ResolveSubresource(r.sceneColor, 0, r.sceneColorMS, 0, kSceneColorFormat);
        }
        r.context->OMSetRenderTargets(0, nullptr, nullptr);
        if (refraction)
        {
            ID3D11ShaderResourceView* nullViews[2] = {};
            r.context->PSSetShaderResources(16, 2, nullViews);
        }
        if (prepass)
            RenderSceneColorPasses(r, reflectionsWanted);
        r.historyValid = prepass && reflectionsWanted;
        if (r.frame.scene.taaParams[2] < 0.5f)
            r.taaHistoryValid = false;
        RenderPostProcess(r, scene, sceneObj);
    }

    void RendererBeginBackbufferOverlay(Renderer& r)
    {
        if (!r.rtv)
            return;
        ID3D11ShaderResourceView* nullSRVs[3] = {};
        const float blendFactor[4] = { 0, 0, 0, 0 };
        const render::TonemapCBData& tonemap = r.tonemap;
        // t0 scene, t1 bloom (white when unused: intensity 0), t2 exposure state.
        ID3D11ShaderResourceView* tonemapInputs[3] = { r.sceneColorSRV,
            tonemap.params[3] > 0.0f ? r.bloomSRVs[0] : r.whiteTexture.srv,
            r.exposureStateSRV };
        ID3D11SamplerState* tonemapSamplers[2] = { r.linearClampSampler, r.linearClampSampler };

        // Post AA: tonemap into ldrColor at render resolution, CMAA2 in place,
        // then present.slang (FXAA or copy) replaces the tonemap draw below.
        const bool postAA = r.postAA != PostAntiAliasing::Off && r.ldrColorRTV && r.sceneColorSRV;
        if (postAA)
        {
            {
                KES_D3D11_GPU_ZONE(r, "Tonemap");
                r.context->OMSetRenderTargets(1, &r.ldrColorRTV, nullptr);
                D3D11_VIEWPORT ldrViewport = { 0.0f, 0.0f, static_cast<float>(r.renderWidth), static_cast<float>(r.renderHeight), 0.0f, 1.0f };
                r.context->RSSetViewports(1, &ldrViewport);
                UploadDynamic(r, r.tonemapCB, &tonemap, sizeof(tonemap));
                BindFullscreenTriangle(r);
                r.context->VSSetShader(r.tonemapVS, nullptr, 0);
                r.context->PSSetShader(r.tonemapPS, nullptr, 0);
                r.context->PSSetConstantBuffers(0, 1, &r.tonemapCB);
                r.context->PSSetShaderResources(0, 3, tonemapInputs);
                r.context->PSSetSamplers(0, 2, tonemapSamplers);
                r.context->RSSetState(r.solidNoCullRS);
                r.context->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
                r.context->OMSetDepthStencilState(nullptr, 0);
                r.context->Draw(3, 0);
                r.context->PSSetShaderResources(0, 3, nullSRVs);
                r.context->OMSetRenderTargets(0, nullptr, nullptr);
            }
            if (r.postAA == PostAntiAliasing::CMAA2)
            {
                KES_D3D11_GPU_ZONE(r, "CMAA2");
                RunCmaa2(r);
            }
        }

        KES_D3D11_GPU_ZONE(r, "Present");
        const float black[4] = { 0, 0, 0, 1 };
        r.context->OMSetRenderTargets(1, &r.rtv, nullptr);
        r.context->ClearRenderTargetView(r.rtv, black);
        if (!r.sceneColorSRV)
            return;

        D3D11_VIEWPORT vp = BuildPresentationViewport(r);
        r.context->RSSetViewports(1, &vp);

        BindFullscreenTriangle(r);
        if (postAA)
        {
            render::BlitCBData present = {};
            present.params[0] = 1.0f / static_cast<float>(r.renderWidth);
            present.params[1] = 1.0f / static_cast<float>(r.renderHeight);
            present.params[2] = r.postAA == PostAntiAliasing::FXAA ? 1.0f : 0.0f;
            UploadDynamic(r, r.tonemapCB, &present, sizeof(present));
            r.context->VSSetShader(r.presentVS, nullptr, 0);
            r.context->PSSetShader(r.presentPS, nullptr, 0);
            r.context->PSSetShaderResources(0, 1, &r.ldrColorSRV);
        }
        else
        {
            UploadDynamic(r, r.tonemapCB, &tonemap, sizeof(tonemap));
            r.context->VSSetShader(r.tonemapVS, nullptr, 0);
            r.context->PSSetShader(r.tonemapPS, nullptr, 0);
            r.context->PSSetShaderResources(0, 3, tonemapInputs);
        }
        r.context->PSSetConstantBuffers(0, 1, &r.tonemapCB);
        r.context->PSSetSamplers(0, 2, tonemapSamplers);
        r.context->RSSetState(r.solidNoCullRS);
        r.context->OMSetBlendState(r.opaqueBlendState, blendFactor, 0xFFFFFFFF);
        r.context->OMSetDepthStencilState(nullptr, 0);
        r.context->Draw(3, 0);

        r.context->PSSetShaderResources(0, 3, nullSRVs);
    }

    // UI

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
        if (!CreateTexture2D(r, levels, DXGI_FORMAT_R8G8B8A8_UNORM, texture))
            return 0;

        const UiTextureHandle handle = r.nextUiTextureHandle++;
        r.uiTextures.emplace(handle, texture);
        return handle;
    }

    void RendererDestroyUiTexture(Renderer& r, UiTextureHandle handle)
    {
        // The driver keeps resources alive while queued GPU work still uses them.
        auto it = r.uiTextures.find(handle);
        if (it == r.uiTextures.end())
            return;
        DestroyGPUTexture(it->second);
        r.uiTextures.erase(it);
    }

    void RendererRenderUi(Renderer& r, const UiDrawList& drawList)
    {
        if (!r.rtv || drawList.Empty() || drawList.vertices.empty() || drawList.indices.empty())
            return;

        KES_ZONE_FN(RENDER);
        KES_D3D11_GPU_ZONE(r, "UI");

        if (!EnsureUiBuffer(r, r.uiVertexBuffer, r.uiVertexCapacity, drawList.vertices.size(), sizeof(UiVertex), D3D11_BIND_VERTEX_BUFFER) ||
            !EnsureUiBuffer(r, r.uiIndexBuffer, r.uiIndexCapacity, drawList.indices.size(), sizeof(uint32_t), D3D11_BIND_INDEX_BUFFER))
            return;
        if (!UploadDynamic(r, r.uiVertexBuffer, drawList.vertices.data(), drawList.vertices.size() * sizeof(UiVertex)) ||
            !UploadDynamic(r, r.uiIndexBuffer, drawList.indices.data(), drawList.indices.size() * sizeof(uint32_t)))
            return;

        // Pixels -> clip space; D3D clip Y points up, UI coordinates point down.
        const float width = static_cast<float>(r.windowWidth);
        const float height = static_cast<float>(r.windowHeight);
        const float scaleOffset[4] = { 2.0f / width, -2.0f / height, -1.0f, 1.0f };
        if (!UploadDynamic(r, r.uiCB, scaleOffset, sizeof(scaleOffset)))
            return;

        r.context->OMSetRenderTargets(1, &r.rtv, nullptr);
        D3D11_VIEWPORT vp = {};
        vp.Width = width;
        vp.Height = height;
        vp.MaxDepth = 1.0f;
        r.context->RSSetViewports(1, &vp);
        r.context->RSSetState(r.uiRS);
        const float blendFactor[4] = { 0, 0, 0, 0 };
        r.context->OMSetBlendState(r.uiBlendState, blendFactor, 0xFFFFFFFF);
        r.context->OMSetDepthStencilState(nullptr, 0);

        const UINT stride = sizeof(UiVertex);
        const UINT offset = 0;
        r.context->IASetInputLayout(r.uiLayout);
        r.context->IASetVertexBuffers(0, 1, &r.uiVertexBuffer, &stride, &offset);
        r.context->IASetIndexBuffer(r.uiIndexBuffer, DXGI_FORMAT_R32_UINT, 0);
        r.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        r.context->VSSetShader(r.uiVS, nullptr, 0);
        r.context->VSSetConstantBuffers(0, 1, &r.uiCB);
        r.context->PSSetShader(r.uiPS, nullptr, 0);
        r.context->PSSetSamplers(0, 1, &r.linearClampSampler);

        const LONG maxX = static_cast<LONG>(r.windowWidth);
        const LONG maxY = static_cast<LONG>(r.windowHeight);
        ID3D11ShaderResourceView* boundSRV = nullptr;
        for (const UiDrawCommand& command : drawList.commands)
        {
            if (command.indexCount == 0)
                continue;

            D3D11_RECT scissor = { 0, 0, maxX, maxY };
            if (command.scissorEnabled)
            {
                scissor.left = std::clamp<LONG>(command.scissor.x, 0, maxX);
                scissor.top = std::clamp<LONG>(command.scissor.y, 0, maxY);
                scissor.right = std::clamp<LONG>(command.scissor.x + command.scissor.width, scissor.left, maxX);
                scissor.bottom = std::clamp<LONG>(command.scissor.y + command.scissor.height, scissor.top, maxY);
                if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
                    continue;
            }
            r.context->RSSetScissorRects(1, &scissor);

            ID3D11ShaderResourceView* srv = r.whiteTexture.srv;
            if (command.texture != 0)
            {
                auto it = r.uiTextures.find(command.texture);
                if (it != r.uiTextures.end())
                    srv = it->second.srv;
            }
            if (srv != boundSRV)
            {
                r.context->PSSetShaderResources(0, 1, &srv);
                boundSRV = srv;
            }

            r.context->DrawIndexed(command.indexCount, command.firstIndex, 0);
        }

        ID3D11ShaderResourceView* nullSRV = nullptr;
        r.context->PSSetShaderResources(0, 1, &nullSRV);
    }

    void RendererRenderDebug(Renderer& r, const DebugDrawList& drawList)
    {
        if (!r.rtv || drawList.Empty() || drawList.vertices.empty() || !r.debugVS || !r.debugCB)
            return;

        KES_ZONE_FN(RENDER);
        KES_D3D11_GPU_ZONE(r, "Debug draw");

        if (!EnsureUiBuffer(r, r.debugVertexBuffer, r.debugVertexCapacity, drawList.vertices.size(), sizeof(DebugVertex), D3D11_BIND_VERTEX_BUFFER) ||
            !UploadDynamic(r, r.debugVertexBuffer, drawList.vertices.data(), drawList.vertices.size() * sizeof(DebugVertex)))
            return;

        const D3D11_VIEWPORT vp = BuildPresentationViewport(r);
        const bool haveDepth = r.prepassThisFrame && r.prepassDepthSRV;
        render::DebugDrawCBData constants = render::BuildDebugDrawConstants(r.debugViewProj, r.debugNearPlane, r.debugFarPlane, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height,
            r.renderWidth, r.renderHeight, haveDepth);

        r.context->OMSetRenderTargets(1, &r.rtv, nullptr);
        r.context->RSSetViewports(1, &vp);
        const D3D11_RECT scissor = { 0, 0, static_cast<LONG>(r.windowWidth), static_cast<LONG>(r.windowHeight) };
        r.context->RSSetScissorRects(1, &scissor);
        r.context->RSSetState(r.uiRS);
        const float blendFactor[4] = { 0, 0, 0, 0 };
        r.context->OMSetBlendState(r.uiBlendState, blendFactor, 0xFFFFFFFF);
        r.context->OMSetDepthStencilState(nullptr, 0);

        const UINT stride = sizeof(DebugVertex);
        const UINT offset = 0;
        r.context->IASetInputLayout(r.debugLayout);
        r.context->IASetVertexBuffers(0, 1, &r.debugVertexBuffer, &stride, &offset);
        r.context->VSSetShader(r.debugVS, nullptr, 0);
        r.context->VSSetConstantBuffers(0, 1, &r.debugCB);
        r.context->PSSetShader(r.debugPS, nullptr, 0);
        r.context->PSSetConstantBuffers(0, 1, &r.debugCB);
        ID3D11ShaderResourceView* depth = haveDepth ? r.prepassDepthSRV : r.whiteTexture.srv;
        r.context->PSSetShaderResources(0, 1, &depth);

        const uint32_t vertexCount = static_cast<uint32_t>(drawList.vertices.size());
        for (const DebugDrawBatch& batch : drawList.batches)
        {
            if (batch.vertexCount == 0 || batch.firstVertex >= vertexCount)
                continue;
            constants.depthParams[3] = std::clamp(batch.occludedAlpha, 0.0f, 1.0f);
            if (!UploadDynamic(r, r.debugCB, &constants, sizeof(constants)))
                break;
            r.context->IASetPrimitiveTopology(batch.topology == DebugTopology::Lines ? D3D11_PRIMITIVE_TOPOLOGY_LINELIST
                                                                                    : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            r.context->Draw(std::min(batch.vertexCount, vertexCount - batch.firstVertex), batch.firstVertex);
        }

        ID3D11ShaderResourceView* nullSRV = nullptr;
        r.context->PSSetShaderResources(0, 1, &nullSRV);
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

    // Copies the backbuffer (before Present: flip-model buffer 0 is the one drawn this frame).
    static void CaptureBackbuffer(Renderer& r)
    {
        ID3D11Texture2D* backbuffer = nullptr;
        if (FAILED(r.swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuffer))) || !backbuffer)
            return;
        D3D11_TEXTURE2D_DESC desc = {};
        backbuffer->GetDesc(&desc);
        if (!r.captureStaging || r.captureStagingWidth != desc.Width || r.captureStagingHeight != desc.Height)
        {
            SafeRelease(r.captureStaging);
            D3D11_TEXTURE2D_DESC staging = desc;
            staging.Usage = D3D11_USAGE_STAGING;
            staging.BindFlags = 0;
            staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            staging.MiscFlags = 0;
            staging.SampleDesc.Count = 1;
            staging.SampleDesc.Quality = 0;
            if (FAILED(r.device->CreateTexture2D(&staging, nullptr, &r.captureStaging)))
            {
                r.captureStaging = nullptr;
                SafeRelease(backbuffer);
                return;
            }
            r.captureStagingWidth = desc.Width;
            r.captureStagingHeight = desc.Height;
        }
        r.context->CopyResource(r.captureStaging, backbuffer);
        SafeRelease(backbuffer);

        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(r.context->Map(r.captureStaging, 0, D3D11_MAP_READ, 0, &mapped)))
            return;
        const bool bgra = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        r.capturePixels.resize(static_cast<size_t>(desc.Width) * desc.Height * 4u);
        for (UINT y = 0; y < desc.Height; ++y)
        {
            const uint8_t* in = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
            uint8_t* out = r.capturePixels.data() + static_cast<size_t>(y) * desc.Width * 4u;
            for (UINT x = 0; x < desc.Width; ++x, in += 4, out += 4)
            {
                out[0] = bgra ? in[2] : in[0];
                out[1] = in[1];
                out[2] = bgra ? in[0] : in[2];
                out[3] = 255;
            }
        }
        r.context->Unmap(r.captureStaging, 0);
        r.captureWidth = static_cast<int>(desc.Width);
        r.captureHeight = static_cast<int>(desc.Height);
        r.captureReady = true;
    }

    static const char* DeviceRemovedReasonName(HRESULT reason)
    {
        switch (reason)
        {
        case S_OK:                             return "none";
        case DXGI_ERROR_DEVICE_HUNG:           return "DEVICE_HUNG (GPU timeout)";
        case DXGI_ERROR_DEVICE_REMOVED:        return "DEVICE_REMOVED (GPU removed or driver updated)";
        case DXGI_ERROR_DEVICE_RESET:          return "DEVICE_RESET (bad commands)";
        case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return "DRIVER_INTERNAL_ERROR";
        case DXGI_ERROR_INVALID_CALL:          return "INVALID_CALL";
        default:                               return "unknown";
        }
    }

    static void SetFatalError(Renderer& r, const char* call, HRESULT result)
    {
        if (!r.fatalError.empty())
            return;
        char message[160];
        std::snprintf(message, sizeof(message), "%s failed: 0x%08lX, device removed reason %s", call, static_cast<unsigned long>(result),
            DeviceRemovedReasonName(r.device->GetDeviceRemovedReason()));
        r.fatalError = message;
    }

    void RendererPresent(Renderer& r)
    {
        if (!r.fatalError.empty())
            return;

        // Vsync off: present immediately; ALLOW_TEARING lets flip-model swapchains
        // in windowed/borderless mode skip the compositor's vblank wait.
        if (r.captureRequested)
        {
            r.captureRequested = false;
            KES_ZONE(RENDER, "Frame capture");
            CaptureBackbuffer(r);
        }

        const UINT syncInterval = r.vsync ? 1u : 0u;
        const UINT presentFlags = (!r.vsync && r.tearingSupported) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        {
            KES_ZONE(RENDER, "IDXGISwapChain::Present");
            const HRESULT result = r.swapChain->Present(syncInterval, presentFlags);
            if (FAILED(result))
                SetFatalError(r, "IDXGISwapChain::Present", result);
        }

#if KES_PROFILE_GPU
        {
            KES_ZONE(GPU, "Collect GPU timestamps");
            TracyD3D11Collect(r.gpuProfiler);
        }
#endif
    }

    void RendererRender(Renderer& r, const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets)
    {
        RendererRenderScene(r, scene, camera, sceneObj, assets);
        RendererBeginBackbufferOverlay(r);
        RendererPresent(r);
    }

    void RendererShutdown(Renderer& r)
    {
        if (r.context)
            r.context->ClearState();

#if KES_PROFILE_GPU
        if (r.gpuProfiler)
        {
            TracyD3D11Destroy(r.gpuProfiler);
            r.gpuProfiler = nullptr;
        }
#endif

        for (auto& [handle, texture] : r.uiTextures)
            DestroyGPUTexture(texture);
        r.uiTextures.clear();
        SafeRelease(r.uiRS);
        SafeRelease(r.uiBlendState);
        SafeRelease(r.uiIndexBuffer);
        SafeRelease(r.uiVertexBuffer);
        r.uiIndexCapacity = 0;
        r.uiVertexCapacity = 0;
        SafeRelease(r.uiCB);
        SafeRelease(r.uiLayout);
        SafeRelease(r.uiPS);
        SafeRelease(r.uiVS);
        SafeRelease(r.debugVS);
        SafeRelease(r.debugPS);
        SafeRelease(r.debugLayout);
        SafeRelease(r.debugCB);
        SafeRelease(r.debugVertexBuffer);
        r.debugVertexCapacity = 0;
        SafeRelease(r.captureStaging);

        DestroyGPUTexture(r.whiteTexture);
        DestroyGPUTexture(r.environmentMap);
        r.environment.key = 0;
        DestroyGPUTexture(r.skyCube);
        r.skyCubeKey = 0;
        DestroyShadowArray(r.cascadeShadows);
        DestroyShadowArray(r.localShadows);
        DestroyRendererAssetCaches(r);
        r.assetGeneration = 0;

        DestroyTextureSamplers(r);
        SafeRelease(r.materialSampler);
        SafeRelease(r.linearClampSampler);
        SafeRelease(r.shadowSampler);
        SafeRelease(r.depthReadState);
        SafeRelease(r.depthWriteState);
        SafeRelease(r.depthAlwaysState);
        SafeRelease(r.alphaBlendState);
        SafeRelease(r.opaqueBlendState);
        SafeRelease(r.shadowRS);
        SafeRelease(r.wireNoCullRS);
        SafeRelease(r.wireRS);
        SafeRelease(r.solidNoCullRS);
        SafeRelease(r.solidRS);

        SafeRelease(r.sceneCB);
        SafeRelease(r.skyCB);
        SafeRelease(r.modelCB);
        SafeRelease(r.materialCB);
        SafeRelease(r.tonemapCB);

        DestroyPostAAShaders(r);
        DestroyPostProcessResources(r);
        SafeRelease(r.tonemapPS);
        SafeRelease(r.tonemapVS);
        SafeRelease(r.skyPS);
        SafeRelease(r.skyVS);
        SafeRelease(r.shadowPS);
        SafeRelease(r.shadowVS);
        SafeRelease(r.meshLayout);
        SafeRelease(r.meshPS);
        SafeRelease(r.meshVS);
        SafeRelease(r.particleVS);
        SafeRelease(r.particlePS);
        SafeRelease(r.particleLayout);
        for (ID3D11BlendState*& state : r.particleBlendStates)
            SafeRelease(state);
        SafeRelease(r.particleVertexBuffer);
        SafeRelease(r.particleIndexBuffer);
        r.particleVertexCapacity = r.particleIndexCapacity = 0;
        SafeRelease(r.clusterLightSRV);
        SafeRelease(r.clusterLightBuffer);
        SafeRelease(r.decalSRV);
        SafeRelease(r.decalBuffer);
        for (GPUTexture& atlas : r.decalAtlas)
            DestroyGPUTexture(atlas);
        SafeRelease(r.clusterGridSRV);
        SafeRelease(r.clusterGridBuffer);

        DestroySceneTargets(r);
        DestroySwapchainTargets(r);

        SafeRelease(r.swapChain);
        SafeRelease(r.context);
        SafeRelease(r.device);
    }

} // namespace kes::d3d11

namespace
{
    class D3D11Renderer final : public IRenderer
    {
    public:
        ~D3D11Renderer() override { Shutdown(); }

        RendererBackend GetBackend() const override { return RendererBackend::D3D11; }

        bool Init(SDL_Window* window, const AppConfig& config) override
        {
            // RendererInit releases everything it created on failure.
            m_initialized = kes::d3d11::RendererInit(m_state, window, nullptr, config);
            if (!m_initialized)
                m_state = {};
            return m_initialized;
        }

        bool InitEmbedded(const NativeRenderSurface& surface, const AppConfig& config) override
        {
            m_initialized = surface.window && kes::d3d11::RendererInit(m_state, nullptr, &surface, config);
            if (!m_initialized)
                m_state = {};
            return m_initialized;
        }

        void Shutdown() override
        {
            if (!m_initialized)
                return;
            kes::d3d11::RendererShutdown(m_state);
            m_state = {};
            m_initialized = false;
        }

        bool Resize(int width, int height) override { return kes::d3d11::RendererResize(m_state, width, height); }
        bool SetRenderResolution(int width, int height) override { return kes::d3d11::RendererSetRenderResolution(m_state, width, height); }
        void SetVSync(bool enabled) override { kes::d3d11::RendererSetVSync(m_state, enabled); }
        bool IsVSyncEnabled() const override { return m_state.vsync; }
        void SetGraphicsOptions(const GraphicsOptions& options) override { kes::d3d11::RendererSetGraphicsOptions(m_state, options); }
        GraphicsOptions GetGraphicsOptions() const override { return m_state.options; }

        void PreloadAssets(const AssetSystem& assets) override { kes::d3d11::RendererPreloadAssets(m_state, assets); }

        void RenderScene(const SceneState& scene, const Camera& camera, const Scene& sceneObj, const AssetSystem& assets) override
        {
            kes::d3d11::RendererRenderScene(m_state, scene, camera, sceneObj, assets);
        }

        void BeginBackbufferOverlay() override { kes::d3d11::RendererBeginBackbufferOverlay(m_state); }
        void RenderDebug(const DebugDrawList& drawList) override { kes::d3d11::RendererRenderDebug(m_state, drawList); }
        void RequestCapture() override { kes::d3d11::RendererRequestCapture(m_state); }
        bool TakeCapture(std::vector<uint8_t>& outRgba, int& outWidth, int& outHeight) override
        {
            return kes::d3d11::RendererTakeCapture(m_state, outRgba, outWidth, outHeight);
        }

        UiTextureHandle CreateUiTexture(int width, int height, const uint8_t* rgbaPixels) override
        {
            return kes::d3d11::RendererCreateUiTexture(m_state, width, height, rgbaPixels);
        }
        void DestroyUiTexture(UiTextureHandle texture) override { kes::d3d11::RendererDestroyUiTexture(m_state, texture); }
        void RenderUi(const UiDrawList& drawList) override { kes::d3d11::RendererRenderUi(m_state, drawList); }

        void Present() override { kes::d3d11::RendererPresent(m_state); }
        const std::string& GetFatalError() const override { return m_state.fatalError; }

    private:
        kes::d3d11::Renderer m_state = {};
        bool m_initialized = false;
    };
}

std::unique_ptr<IRenderer> CreateD3D11Renderer()
{
    return std::make_unique<D3D11Renderer>();
}
