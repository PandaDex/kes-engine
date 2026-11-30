#include "test_framework.h"
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include "environment_bake.h"
#include "environment_file.h"

namespace
{
    struct Rgb
    {
        float r, g, b;
    };

    void ToRgbe(const Rgb& c, uint8_t out[4])
    {
        const float maxValue = std::max(c.r, std::max(c.g, c.b));
        if (maxValue < 1e-32f)
        {
            out[0] = out[1] = out[2] = out[3] = 0;
            return;
        }
        int exponent = 0;
        const float scale = std::frexp(maxValue, &exponent) * 256.0f / maxValue;
        out[0] = static_cast<uint8_t>(c.r * scale);
        out[1] = static_cast<uint8_t>(c.g * scale);
        out[2] = static_cast<uint8_t>(c.b * scale);
        out[3] = static_cast<uint8_t>(exponent + 128);
    }

    // rle: new-style per-channel run-length scanlines (width must be 8..32767).
    std::vector<uint8_t> MakeHdr(uint32_t width, uint32_t height, const std::vector<Rgb>& pixels, bool rle, bool bottomUp = false)
    {
        std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\nEXPOSURE=1.0\n\n";
        header += (bottomUp ? "+Y " : "-Y ") + std::to_string(height) + " +X " + std::to_string(width) + "\n";
        std::vector<uint8_t> out(header.begin(), header.end());
        for (uint32_t row = 0; row < height; ++row)
        {
            const uint32_t y = bottomUp ? height - 1 - row : row;
            std::vector<uint8_t> scanline(width * 4);
            for (uint32_t x = 0; x < width; ++x)
                ToRgbe(pixels[y * width + x], &scanline[x * 4]);
            if (!rle)
            {
                out.insert(out.end(), scanline.begin(), scanline.end());
                continue;
            }
            out.insert(out.end(), { 2, 2, static_cast<uint8_t>(width >> 8), static_cast<uint8_t>(width & 0xFF) });
            for (int c = 0; c < 4; ++c)
            {
                uint32_t x = 0;
                while (x < width)
                {
                    uint32_t run = 1;
                    while (x + run < width && run < 127 && scanline[(x + run) * 4 + c] == scanline[x * 4 + c])
                        ++run;
                    if (run >= 3)
                    {
                        out.push_back(static_cast<uint8_t>(128 + run));
                        out.push_back(scanline[x * 4 + c]);
                        x += run;
                        continue;
                    }
                    uint32_t literal = 0;
                    while (x + literal < width && literal < 128)
                    {
                        const uint32_t i = x + literal;
                        if (i + 2 < width && scanline[i * 4 + c] == scanline[(i + 1) * 4 + c] && scanline[i * 4 + c] == scanline[(i + 2) * 4 + c])
                            break;
                        ++literal;
                    }
                    out.push_back(static_cast<uint8_t>(literal));
                    for (uint32_t i = 0; i < literal; ++i)
                        out.push_back(scanline[(x + i) * 4 + c]);
                    x += literal;
                }
            }
        }
        return out;
    }

    bool Near(float a, float b, float relative)
    {
        return std::fabs(a - b) <= relative * std::max(std::fabs(b), 1e-3f);
    }

    Rgb SkyTexel(const EnvironmentFileData& env, uint32_t face, uint32_t mip, uint32_t x, uint32_t y)
    {
        std::vector<uint16_t> texels;
        DecodeEnvironmentSkyMip(env, face, mip, texels);
        const uint32_t size = std::max(env.skyFaceSize >> mip, 1u);
        const uint16_t* t = &texels[(y * size + x) * 4];
        return { EnvironmentHalfToFloat(t[0]), EnvironmentHalfToFloat(t[1]), EnvironmentHalfToFloat(t[2]) };
    }

    Rgb SpecularTexel(const EnvironmentFileData& env, uint32_t face, uint32_t mip, uint32_t x, uint32_t y)
    {
        const uint32_t size = std::max(env.specularFaceSize >> mip, 1u);
        const uint16_t* t = env.specular.data() + EnvironmentSpecularOffset(env, face, mip) + (y * size + x) * 4;
        return { EnvironmentHalfToFloat(t[0]), EnvironmentHalfToFloat(t[1]), EnvironmentHalfToFloat(t[2]) };
    }

    float Luminance(const Rgb& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

    // Irradiance / pi from the SH9, as KesAmbientIrradiance evaluates it.
    float IrradianceRed(const EnvironmentFileData& env, float x, float y, float z)
    {
        const float basis[9] = { 0.282095f, 0.488603f * y, 0.488603f * z, 0.488603f * x, 1.092548f * x * y, 1.092548f * y * z,
            0.315392f * (3.0f * z * z - 1.0f), 1.092548f * x * z, 0.546274f * (x * x - y * y) };
        float sum = 0.0f;
        for (int i = 0; i < 9; ++i)
            sum += env.sh[i][0] * basis[i];
        return sum;
    }

    std::vector<Rgb> Equirect(uint32_t width, uint32_t height, Rgb (*fn)(float u, float v))
    {
        std::vector<Rgb> pixels(width * height);
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
                pixels[y * width + x] = fn((x + 0.5f) / width, (y + 0.5f) / height);
        return pixels;
    }
}

TEST_CASE("hdr: flat, RLE and bottom-up scanlines decode to the same pixels")
{
    const uint32_t width = 37, height = 5;
    std::vector<Rgb> pixels(width * height);
    for (uint32_t i = 0; i < pixels.size(); ++i)
        pixels[i] = i % 7 < 3 ? Rgb{ 4.0f, 2.0f, 0.5f } : Rgb{ 0.01f * i, 0.5f + i, 100.0f / (i + 1) };

    for (int variant = 0; variant < 3; ++variant)
    {
        const std::vector<uint8_t> file = MakeHdr(width, height, pixels, variant != 0, variant == 2);
        HdrImage image;
        std::string error;
        REQUIRE(DecodeRadianceHdr(file.data(), file.size(), image, &error));
        REQUIRE(image.width == width);
        REQUIRE(image.height == height);
        // RGBE shares one exponent per pixel: precision is relative to the brightest channel.
        bool same = true;
        for (uint32_t i = 0; i < pixels.size(); ++i)
        {
            const float tolerance = 0.01f * std::max(pixels[i].r, std::max(pixels[i].g, pixels[i].b));
            same = same && std::fabs(image.rgb[i * 3] - pixels[i].r) <= tolerance && std::fabs(image.rgb[i * 3 + 1] - pixels[i].g) <= tolerance &&
                std::fabs(image.rgb[i * 3 + 2] - pixels[i].b) <= tolerance;
        }
        CHECK(same);
    }
}

TEST_CASE("hdr: bad headers and truncated pixels are rejected")
{
    std::vector<Rgb> pixels(16 * 2, Rgb{ 1, 1, 1 });
    const std::vector<uint8_t> valid = MakeHdr(16, 2, pixels, true);
    HdrImage image;
    for (size_t size = 0; size < valid.size(); ++size)
    {
        if (DecodeRadianceHdr(valid.data(), size, image))
            kestest::ReportFailure(__FILE__, __LINE__, "accepted a file truncated to " + std::to_string(size) + " bytes");
    }

    const std::string xyze = "#?RADIANCE\nFORMAT=32-bit_rle_xyze\n\n-Y 1 +X 1\n\x80\x80\x80\x80";
    CHECK(!DecodeRadianceHdr(reinterpret_cast<const uint8_t*>(xyze.data()), xyze.size(), image));
    const std::string png = "\x89PNG\r\n";
    CHECK(!DecodeRadianceHdr(reinterpret_cast<const uint8_t*>(png.data()), png.size(), image));
}

TEST_CASE("kenv: a uniform sky bakes to the same radiance everywhere")
{
    const Rgb color = { 0.5f, 1.0f, 2.0f };
    HdrImage image;
    image.width = 64;
    image.height = 32;
    for (uint32_t i = 0; i < image.width * image.height; ++i)
        image.rgb.insert(image.rgb.end(), { color.r, color.g, color.b });

    EnvironmentFileData env;
    std::string error;
    REQUIRE(BakeEnvironment(image, {}, env, &error));
    CHECK(env.skyFormat == EnvironmentSkyFormat::BC6H);
    CHECK(env.skyFaceSize == 16);
    CHECK(env.skyMipCount == 5);
    CHECK(env.specularFaceSize == 128);
    CHECK(env.specularMipCount == 6);

    bool uniform = true;
    for (uint32_t face = 0; face < 6; ++face)
    {
        const Rgb sky = SkyTexel(env, face, 0, 3, 11);
        uniform = uniform && Near(sky.r, color.r, 0.03f) && Near(sky.g, color.g, 0.03f) && Near(sky.b, color.b, 0.03f);
        for (uint32_t mip = 0; mip < env.specularMipCount; ++mip)
        {
            const Rgb specular = SpecularTexel(env, face, mip, 0, 0);
            uniform = uniform && Near(specular.r, color.r, 0.01f) && Near(specular.g, color.g, 0.01f) && Near(specular.b, color.b, 0.01f);
        }
    }
    CHECK(uniform);
    CHECK_NEAR(IrradianceRed(env, 0, 1, 0), color.r, 0.01);
    CHECK_NEAR(IrradianceRed(env, 0.6f, -0.8f, 0), color.r, 0.01);
}

TEST_CASE("kenv: image directions land on the matching cube faces")
{
    // Bright band around u = 0.75 (+X) in the upper half: +Z is the middle, +X right of it.
    HdrImage image;
    image.width = 128;
    image.height = 64;
    const std::vector<Rgb> pixels = Equirect(image.width, image.height, [](float u, float v)
    {
        return std::fabs(u - 0.75f) < 0.1f && v < 0.5f ? Rgb{ 20, 20, 20 } : Rgb{ 0.1f, 0.1f, 0.1f };
    });
    for (const Rgb& p : pixels)
        image.rgb.insert(image.rgb.end(), { p.r, p.g, p.b });

    EnvironmentFileData env;
    REQUIRE(BakeEnvironment(image, {}, env));
    const uint32_t c = env.skyFaceSize / 2;
    // Face order +X -X +Y -Y +Z -Z; a texel just above each side face's centre.
    CHECK(Luminance(SkyTexel(env, 0, 0, c, c - 2)) > 10.0f);
    CHECK(Luminance(SkyTexel(env, 1, 0, c, c - 2)) < 1.0f);
    CHECK(Luminance(SkyTexel(env, 4, 0, c, c - 2)) < 1.0f);
    CHECK(Luminance(SkyTexel(env, 0, 0, c, c + 2)) < 1.0f); // below the horizon

    const uint32_t s = env.specularFaceSize / 2;
    CHECK(Luminance(SpecularTexel(env, 0, 0, s, s - 4)) > 10.0f);
    CHECK(Luminance(SpecularTexel(env, 0, 3, s >> 3, (s >> 3) - 1)) > Luminance(SpecularTexel(env, 1, 3, s >> 3, (s >> 3) - 1)));
    CHECK(IrradianceRed(env, 1, 0, 0) > 4.0f * IrradianceRed(env, -1, 0, 0));
    CHECK(IrradianceRed(env, 0, 1, 0) > IrradianceRed(env, 0, -1, 0));
}

TEST_CASE("kenv: round trip, strip source and reject damage")
{
    HdrImage image;
    image.width = 64;
    image.height = 32;
    image.rgb.assign(image.width * image.height * 3, 0.25f);
    EnvironmentFileData env;
    EnvironmentBakeOptions options;
    options.compressSky = false;
    REQUIRE(BakeEnvironment(image, options, env));
    env.sourcePath = "sky.hdr";
    env.sourceData = { 1, 2, 3, 4 };

    std::vector<uint8_t> bytes;
    REQUIRE(WriteKEnv(env, bytes, nullptr));
    EnvironmentFileData loaded;
    std::string error;
    REQUIRE(ReadKEnv(bytes.data(), bytes.size(), loaded, &error));
    CHECK(loaded.sourcePath == "sky.hdr");
    CHECK(loaded.skyFormat == EnvironmentSkyFormat::RGBA16F);
    CHECK(loaded.sky == env.sky);
    CHECK(loaded.specular == env.specular);
    CHECK(loaded.sourceData == env.sourceData);
    CHECK(std::memcmp(loaded.sh, env.sh, sizeof(env.sh)) == 0);

    std::vector<uint8_t> stripped;
    REQUIRE(WriteKEnv(env, stripped, nullptr, true));
    CHECK(stripped.size() == bytes.size() - env.sourceData.size());
    REQUIRE(ReadKEnv(stripped.data(), stripped.size(), loaded, nullptr));
    CHECK(loaded.sourceData.empty());

    for (size_t size : { size_t(0), size_t(7), size_t(40), bytes.size() / 2, bytes.size() - 1 })
        CHECK(!ReadKEnv(bytes.data(), size, loaded, nullptr));
    std::vector<uint8_t> badMagic = bytes;
    badMagic[0] ^= 0xFF;
    CHECK(!ReadKEnv(badMagic.data(), badMagic.size(), loaded, nullptr));
    std::vector<uint8_t> badSize = bytes;
    const size_t faceSizeOffset = 8 + 4 + env.sourcePath.size() + 4;
    badSize[faceSizeOffset] ^= 0x40;
    CHECK(!ReadKEnv(badSize.data(), badSize.size(), loaded, nullptr));
}
