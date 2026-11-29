// Decal atlases: tile allocation, texture loading into tiles, and the
// per-frame material values of the decals (render_common.h).
#include "render_common.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include "asset_system.h"
#include "logger.h"
#include "profiler.h"
#include "scene.h"
#include "texture_cook.h"
#include "texture_file.h"

namespace render
{
    namespace
    {
        constexpr int kDecalCells = kDecalAtlasSize / kMinDecalTile;
        constexpr uint64_t kDecalFullRetryFrames = 120;

        bool IsPowerOfTwo(uint32_t v)
        {
            return v != 0 && (v & (v - 1)) == 0;
        }

        int FloorPowerOfTwo(uint32_t v)
        {
            int p = 1;
            while (static_cast<uint32_t>(p) * 2 <= v)
                p *= 2;
            return p;
        }

        void MarkCells(DecalAtlas& atlas, int layer, int x, int y, int size, uint8_t value)
        {
            const int k = size / kMinDecalTile;
            for (int cy = y / kMinDecalTile; cy < y / kMinDecalTile + k; ++cy)
                for (int cx = x / kMinDecalTile; cx < x / kMinDecalTile + k; ++cx)
                    atlas.cells[layer][static_cast<size_t>(cy * kDecalCells + cx)] = value;
        }

        // First free block aligned to its own size.
        bool AllocateCells(DecalAtlas& atlas, int layer, int size, int& outX, int& outY)
        {
            const int k = size / kMinDecalTile;
            const std::vector<uint8_t>& cells = atlas.cells[layer];
            for (int cy = 0; cy + k <= kDecalCells; cy += k)
            {
                for (int cx = 0; cx + k <= kDecalCells; cx += k)
                {
                    bool free = true;
                    for (int y = cy; y < cy + k && free; ++y)
                        for (int x = cx; x < cx + k && free; ++x)
                            free = cells[static_cast<size_t>(y * kDecalCells + x)] == 0;
                    if (free)
                    {
                        outX = cx * kMinDecalTile;
                        outY = cy * kMinDecalTile;
                        MarkCells(atlas, layer, outX, outY, size, 1);
                        return true;
                    }
                }
            }
            return false;
        }

        // Frees tiles not used this frame, least recently used first, until one fits.
        bool AllocateTile(DecalAtlas& atlas, int layer, int size, int& outX, int& outY)
        {
            while (!AllocateCells(atlas, layer, size, outX, outY))
            {
                auto& entries = atlas.entries[layer];
                auto oldest = entries.end();
                for (auto it = entries.begin(); it != entries.end(); ++it)
                {
                    if (it->second.valid && it->second.lastUsedFrame < atlas.frame &&
                        (oldest == entries.end() || it->second.lastUsedFrame < oldest->second.lastUsedFrame))
                        oldest = it;
                }
                if (oldest == entries.end())
                    return false;
                MarkCells(atlas, layer, oldest->second.x, oldest->second.y, oldest->second.size, 0);
                entries.erase(oldest);
            }
            return true;
        }

        void ResampleBilinear(const uint8_t* src, uint32_t width, uint32_t height, uint32_t size, std::vector<uint8_t>& out)
        {
            out.resize(static_cast<size_t>(size) * size * 4);
            const float sx = static_cast<float>(width) / static_cast<float>(size);
            const float sy = static_cast<float>(height) / static_cast<float>(size);
            for (uint32_t y = 0; y < size; ++y)
            {
                const float fy = std::clamp((static_cast<float>(y) + 0.5f) * sy - 0.5f, 0.0f, static_cast<float>(height - 1));
                const uint32_t y0 = static_cast<uint32_t>(fy);
                const uint32_t y1 = std::min(y0 + 1, height - 1);
                const float ty = fy - static_cast<float>(y0);
                for (uint32_t x = 0; x < size; ++x)
                {
                    const float fx = std::clamp((static_cast<float>(x) + 0.5f) * sx - 0.5f, 0.0f, static_cast<float>(width - 1));
                    const uint32_t x0 = static_cast<uint32_t>(fx);
                    const uint32_t x1 = std::min(x0 + 1, width - 1);
                    const float tx = fx - static_cast<float>(x0);
                    const uint8_t* p00 = src + (static_cast<size_t>(y0) * width + x0) * 4;
                    const uint8_t* p10 = src + (static_cast<size_t>(y0) * width + x1) * 4;
                    const uint8_t* p01 = src + (static_cast<size_t>(y1) * width + x0) * 4;
                    const uint8_t* p11 = src + (static_cast<size_t>(y1) * width + x1) * 4;
                    uint8_t* dst = out.data() + (static_cast<size_t>(y) * size + x) * 4;
                    for (int c = 0; c < 4; ++c)
                    {
                        const float top = p00[c] + (p10[c] - p00[c]) * tx;
                        const float bottom = p01[c] + (p11[c] - p01[c]) * tx;
                        dst[c] = static_cast<uint8_t>(std::clamp(top + (bottom - top) * ty + 0.5f, 0.0f, 255.0f));
                    }
                }
            }
        }

        uint8_t LinearToSrgbByte(uint8_t value)
        {
            static const auto table = []
            {
                std::array<uint8_t, 256> t = {};
                for (int i = 0; i < 256; ++i)
                {
                    const float c = static_cast<float>(i) / 255.0f;
                    const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
                    t[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp(s * 255.0f + 0.5f, 0.0f, 255.0f));
                }
                return t;
            }();
            return table[value];
        }

        bool AtlasRect(DecalAtlas& atlas, int layer, const std::string& path, float outRect[4])
        {
            outRect[0] = outRect[1] = outRect[2] = outRect[3] = 0.0f;
            if (path.empty())
                return false;
            auto& entries = atlas.entries[layer];
            auto found = entries.find(path);
            if (found != entries.end())
            {
                DecalAtlas::Entry& entry = found->second;
                if (!entry.valid)
                {
                    // An atlas that was full may have room again.
                    if (entry.lastUsedFrame == 0 || atlas.frame < entry.lastUsedFrame)
                        return false;
                    entries.erase(found);
                    return AtlasRect(atlas, layer, path, outRect);
                }
                entry.lastUsedFrame = atlas.frame;
                const float scale = static_cast<float>(entry.size) / static_cast<float>(kDecalAtlasSize);
                outRect[0] = outRect[1] = scale;
                outRect[2] = static_cast<float>(entry.x) / static_cast<float>(kDecalAtlasSize);
                outRect[3] = static_cast<float>(entry.y) / static_cast<float>(kDecalAtlasSize);
                return true;
            }

            KES_ZONE(RENDER, "Load decal texture");
            entries[path] = {}; // failures are not retried
            TextureFileData file;
            std::string error;
            if (!LoadTextureFile(path.c_str(), file, &error))
            {
                EngineLogf("Decal texture %s failed to load: %s", path.c_str(), error.c_str());
                return false;
            }
            const int wanted = std::clamp(FloorPowerOfTwo(std::max(file.width, file.height)), kMinDecalTile, kMaxDecalTile);
            for (int size = wanted; size >= kMinDecalTile; size /= 2)
            {
                int x = 0, y = 0;
                if (!AllocateTile(atlas, layer, size, x, y))
                    continue;
                DecalTileUpload upload;
                if (!BuildDecalTile(file, layer, size, atlas.blockCompressed, upload.mips))
                {
                    MarkCells(atlas, layer, x, y, size, 0);
                    EngineLogf("Decal texture %s could not be converted for the decal atlas.", path.c_str());
                    return false;
                }
                if (size < wanted)
                    EngineLogf("Decal atlas is full: %s is stored at %dx%d.", path.c_str(), size, size);
                upload.layer = layer;
                upload.x = x;
                upload.y = y;
                upload.size = size;
                atlas.uploads.push_back(std::move(upload));
                DecalAtlas::Entry& placed = entries[path];
                placed.valid = true;
                placed.x = x;
                placed.y = y;
                placed.size = size;
                placed.lastUsedFrame = atlas.frame;
                return AtlasRect(atlas, layer, path, outRect);
            }
            EngineLogf("Decal atlas is full: %s is skipped.", path.c_str());
            entries[path].lastUsedFrame = atlas.frame + kDecalFullRetryFrames;
            return false;
        }
    }

    TexturePixelFormat DecalAtlasFormat(int layer, bool blockCompressed)
    {
        if (!blockCompressed)
            return TexturePixelFormat::RGBA8;
        return layer == DecalAtlas_Normal ? TexturePixelFormat::BC5 : TexturePixelFormat::BC7;
    }

    void InvalidateDecalAtlas(DecalAtlas& atlas)
    {
        for (int layer = 0; layer < DecalAtlas_Count; ++layer)
        {
            atlas.entries[layer].clear();
            std::fill(atlas.cells[layer].begin(), atlas.cells[layer].end(), uint8_t(0));
        }
        atlas.uploads.clear();
    }

    bool BuildDecalTile(const TextureFileData& texture, int layer, int size, bool blockCompressed, std::vector<MipLevel>& outMips)
    {
        outMips.clear();
        if (texture.width == 0 || texture.height == 0 || size < kMinDecalTile || !IsPowerOfTwo(static_cast<uint32_t>(size)))
            return false;
        const TexturePixelFormat format = DecalAtlasFormat(layer, blockCompressed);
        const bool srgb = DecalAtlasSrgb(layer);
        const bool fileSrgb = (texture.flags & TextureFileFlag_Srgb) != 0;

        // Same format and color space, square: copy the mips from the one that has the tile size.
        if (texture.version >= 2 && texture.format == format && fileSrgb == srgb && texture.width == texture.height &&
            IsPowerOfTwo(texture.width))
        {
            for (uint32_t mip = 0; mip < texture.mipCount; ++mip)
            {
                if (TextureMipWidth(texture.width, mip) != static_cast<uint32_t>(size))
                    continue;
                if (mip + kDecalAtlasMips > texture.mipCount)
                    break;
                outMips.resize(kDecalAtlasMips);
                for (int level = 0; level < kDecalAtlasMips; ++level)
                {
                    MipLevel& out = outMips[static_cast<size_t>(level)];
                    out.width = out.height = static_cast<uint32_t>(size >> level);
                    const uint8_t* begin = texture.pixels.data() + TextureMipOffset(texture, mip + static_cast<uint32_t>(level));
                    out.pixels.assign(begin, begin + TextureMipByteSize(format, out.width, out.height));
                }
                return true;
            }
        }

        // Decode the smallest mip that is still at least the tile size.
        std::vector<uint8_t> rgba;
        uint32_t width = texture.width;
        uint32_t height = texture.height;
        if (texture.version < 2)
        {
            if (texture.pixels.size() < static_cast<size_t>(width) * height * 4)
                return false;
            rgba.assign(texture.pixels.begin(), texture.pixels.begin() + static_cast<ptrdiff_t>(width) * height * 4);
        }
        else
        {
            uint32_t mip = 0;
            while (mip + 1 < texture.mipCount && TextureMipWidth(texture.width, mip + 1) >= static_cast<uint32_t>(size) &&
                TextureMipWidth(texture.height, mip + 1) >= static_cast<uint32_t>(size))
                ++mip;
            if (!DecodeTextureMipRaw(texture, mip, rgba))
                return false;
            width = TextureMipWidth(texture.width, mip);
            height = TextureMipWidth(texture.height, mip);
        }

        const size_t pixelCount = static_cast<size_t>(width) * height;
        if (layer == DecalAtlas_Normal)
        {
            // BC5 decodes with z = 0; rebuild it so the mips renormalize properly.
            for (size_t i = 0; i < pixelCount; ++i)
            {
                uint8_t* p = &rgba[i * 4];
                const float x = p[0] / 127.5f - 1.0f;
                const float y = p[1] / 127.5f - 1.0f;
                const float z = std::sqrt(std::max(0.0f, 1.0f - x * x - y * y));
                p[2] = static_cast<uint8_t>(std::clamp((z * 0.5f + 0.5f) * 255.0f + 0.5f, 0.0f, 255.0f));
                p[3] = 255;
            }
        }
        else if (layer == DecalAtlas_Base && texture.version >= 2 && !fileSrgb)
        {
            for (size_t i = 0; i < pixelCount; ++i)
                for (int c = 0; c < 3; ++c)
                    rgba[i * 4 + static_cast<size_t>(c)] = LinearToSrgbByte(rgba[i * 4 + static_cast<size_t>(c)]);
        }

        std::vector<uint8_t> resized;
        const uint8_t* tilePixels = rgba.data();
        if (width != static_cast<uint32_t>(size) || height != static_cast<uint32_t>(size))
        {
            ResampleBilinear(rgba.data(), width, height, static_cast<uint32_t>(size), resized);
            tilePixels = resized.data();
        }

        if (!blockCompressed)
        {
            const TextureUsage usage = layer == DecalAtlas_Base ? TextureUsage::Color : layer == DecalAtlas_Normal ? TextureUsage::Normal : TextureUsage::Linear;
            GenerateMips(tilePixels, static_cast<uint32_t>(size), static_cast<uint32_t>(size), usage, outMips);
            if (outMips.size() < static_cast<size_t>(kDecalAtlasMips))
                return false;
            outMips.resize(kDecalAtlasMips);
            return true;
        }

        TextureGroupSettings settings;
        settings.compression = layer == DecalAtlas_Normal ? TextureCompression::NormalMap
            : layer == DecalAtlas_Mask ? TextureCompression::Masks : TextureCompression::Default;
        settings.srgb = srgb;
        settings.mipGen = TextureMipGen::Box;
        TextureFileData cooked;
        if (!CookTexture(tilePixels, static_cast<uint32_t>(size), static_cast<uint32_t>(size), settings, cooked) ||
            cooked.format != format || cooked.mipCount < static_cast<uint32_t>(kDecalAtlasMips))
            return false;
        outMips.resize(kDecalAtlasMips);
        for (int level = 0; level < kDecalAtlasMips; ++level)
        {
            MipLevel& out = outMips[static_cast<size_t>(level)];
            out.width = out.height = static_cast<uint32_t>(size >> level);
            const uint8_t* begin = cooked.pixels.data() + TextureMipOffset(cooked, static_cast<uint32_t>(level));
            out.pixels.assign(begin, begin + TextureMipByteSize(format, out.width, out.height));
        }
        return true;
    }

    void UpdateDecals(FrameSetup& out, const AssetSystem& assets)
    {
        KES_ZONE_FN(RENDER);
        DecalAtlas& atlas = out.decalAtlas;
        ++atlas.frame;
        if (out.decals.empty())
            return;
        for (int layer = 0; layer < DecalAtlas_Count; ++layer)
        {
            if (atlas.cells[layer].empty())
                atlas.cells[layer].assign(static_cast<size_t>(kDecalCells) * kDecalCells, uint8_t(0));
        }

        for (size_t i = 0; i < out.decals.size(); ++i)
        {
            GPUDecal& gpu = out.decals[i];
            const MaterialData* material = assets.GetMaterial(out.decalMaterials[i]);
            if (!material)
            {
                gpu.color[3] = 0.0f;
                continue;
            }
            AtlasRect(atlas, DecalAtlas_Base, material->baseTexturePath, gpu.baseRect);
            AtlasRect(atlas, DecalAtlas_Normal, material->normalTexturePath, gpu.normalRect);
            AtlasRect(atlas, DecalAtlas_Mask, material->metallicRoughnessTexturePath, gpu.maskRect);
            for (int c = 0; c < 3; ++c)
            {
                gpu.color[c] *= material->baseColor[c];
                gpu.emissive[c] = material->emissiveColor[c] * material->emissiveIntensity;
            }
            gpu.color[3] *= material->baseColor[3];
            gpu.emissive[3] *= material->normalScale;
            gpu.params[0] = material->metallic;
            gpu.params[1] = material->roughness;
            uint32_t channels = static_cast<uint32_t>(gpu.params[2]);
            if (gpu.normalRect[0] <= 0.0f)
                channels &= ~static_cast<uint32_t>(DecalChannel_Normal);
            if (gpu.emissive[0] + gpu.emissive[1] + gpu.emissive[2] <= 0.0f)
                channels &= ~static_cast<uint32_t>(DecalChannel_Emissive);
            gpu.params[2] = static_cast<float>(channels);
        }
    }
}
