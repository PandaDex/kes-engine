#include "environment_file.h"
#include <algorithm>
#include <cmp_core.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "asset_file_io.h"
#include "binary_reader.h"
#include "profiler.h"

namespace
{
    constexpr uint32_t kKEnvMagic = 0x564E454Bu; // KENV
    constexpr uint32_t kKEnvVersion = 1;

    bool Fail(std::string* outError, const char* message)
    {
        if (outError)
            *outError = message;
        return false;
    }

    template<typename T>
    void Append(std::vector<uint8_t>& out, const T& value)
    {
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&value);
        out.insert(out.end(), bytes, bytes + sizeof(T));
    }

    void AppendBytes(std::vector<uint8_t>& out, const void* data, size_t size)
    {
        Append(out, static_cast<uint64_t>(size));
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        out.insert(out.end(), bytes, bytes + size);
    }

    uint64_t SkyFaceBytes(const EnvironmentFileData& env)
    {
        uint64_t total = 0;
        for (uint32_t mip = 0; mip < env.skyMipCount; ++mip)
            total += EnvironmentSkyMipBytes(env.skyFormat, std::max(env.skyFaceSize >> mip, 1u));
        return total;
    }

    uint64_t SpecularFaceTexels(const EnvironmentFileData& env)
    {
        uint64_t total = 0;
        for (uint32_t mip = 0; mip < env.specularMipCount; ++mip)
        {
            const uint64_t size = std::max(env.specularFaceSize >> mip, 1u);
            total += size * size * 4u;
        }
        return total;
    }
}

uint16_t EnvironmentFloatToHalf(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = (bits >> 16) & 0x8000u;
    if ((bits & 0x7F800000u) == 0x7F800000u)
        return static_cast<uint16_t>(sign | 0x7BFFu); // inf / nan: largest finite half
    int32_t exponent = static_cast<int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent <= 0)
    {
        if (exponent < -10)
            return static_cast<uint16_t>(sign);
        mantissa |= 0x800000u;
        const uint32_t shift = static_cast<uint32_t>(14 - exponent);
        return static_cast<uint16_t>(sign | ((mantissa + (1u << (shift - 1))) >> shift));
    }
    if (exponent >= 31)
        return static_cast<uint16_t>(sign | 0x7BFFu);
    const uint32_t half = sign | ((static_cast<uint32_t>(exponent) << 10) + ((mantissa + 0x1000u) >> 13)); // + lets the rounding carry into the exponent
    return static_cast<uint16_t>(std::min(half & 0x7FFFu, 0x7BFFu) | sign);
}

float EnvironmentHalfToFloat(uint16_t value)
{
    const uint32_t sign = (value & 0x8000u) << 16;
    uint32_t exponent = (value >> 10) & 0x1Fu;
    uint32_t mantissa = value & 0x3FFu;
    uint32_t bits;
    if (exponent == 0)
    {
        if (mantissa == 0)
            bits = sign;
        else
        {
            exponent = 127 - 15 + 1;
            while (!(mantissa & 0x400u))
            {
                mantissa <<= 1;
                --exponent;
            }
            bits = sign | (exponent << 23) | ((mantissa & 0x3FFu) << 13);
        }
    }
    else if (exponent == 31)
        bits = sign | 0x7F800000u | (mantissa << 13);
    else
        bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
    float out;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

uint64_t EnvironmentSkyMipBytes(EnvironmentSkyFormat format, uint32_t size)
{
    if (format == EnvironmentSkyFormat::BC6H)
    {
        const uint64_t blocks = (size + 3u) / 4u;
        return blocks * blocks * 16u;
    }
    return static_cast<uint64_t>(size) * size * 8u;
}

uint64_t EnvironmentSkyOffset(const EnvironmentFileData& env, uint32_t face, uint32_t mip)
{
    uint64_t offset = SkyFaceBytes(env) * face;
    for (uint32_t i = 0; i < mip; ++i)
        offset += EnvironmentSkyMipBytes(env.skyFormat, std::max(env.skyFaceSize >> i, 1u));
    return offset;
}

uint64_t EnvironmentSpecularOffset(const EnvironmentFileData& env, uint32_t face, uint32_t mip)
{
    uint64_t offset = SpecularFaceTexels(env) * face;
    for (uint32_t i = 0; i < mip; ++i)
    {
        const uint64_t size = std::max(env.specularFaceSize >> i, 1u);
        offset += size * size * 4u;
    }
    return offset;
}

bool ValidateEnvironmentData(const EnvironmentFileData& env, std::string* outError)
{
    if (env.skyFormat != EnvironmentSkyFormat::RGBA16F && env.skyFormat != EnvironmentSkyFormat::BC6H)
        return Fail(outError, "Unsupported environment sky format");
    if (env.skyFaceSize == 0 || env.skyFaceSize > 16384 || env.skyMipCount == 0 || env.skyMipCount > 15 ||
        (env.skyFaceSize >> (env.skyMipCount - 1)) == 0)
        return Fail(outError, "Invalid environment sky size");
    if (env.specularFaceSize == 0 || env.specularFaceSize > 4096 || env.specularMipCount == 0 || env.specularMipCount > 13 ||
        (env.specularFaceSize >> (env.specularMipCount - 1)) == 0)
        return Fail(outError, "Invalid environment reflection size");
    if (env.sky.size() != SkyFaceBytes(env) * 6u)
        return Fail(outError, "Environment sky payload has the wrong size");
    if (env.specular.size() != SpecularFaceTexels(env) * 6u)
        return Fail(outError, "Environment reflection payload has the wrong size");
    return true;
}

void DecodeEnvironmentSkyMip(const EnvironmentFileData& env, uint32_t face, uint32_t mip, std::vector<uint16_t>& outTexels)
{
    const uint32_t size = std::max(env.skyFaceSize >> mip, 1u);
    outTexels.assign(static_cast<size_t>(size) * size * 4u, 0);
    const uint8_t* src = env.sky.data() + EnvironmentSkyOffset(env, face, mip);
    if (env.skyFormat == EnvironmentSkyFormat::RGBA16F)
    {
        std::memcpy(outTexels.data(), src, outTexels.size() * sizeof(uint16_t));
        return;
    }

    const uint32_t blocks = (size + 3u) / 4u;
    unsigned short decoded[48];
    for (uint32_t by = 0; by < blocks; ++by)
    {
        for (uint32_t bx = 0; bx < blocks; ++bx)
        {
            DecompressBlockBC6(src + (static_cast<size_t>(by) * blocks + bx) * 16u, decoded, nullptr);
            for (uint32_t y = 0; y < 4; ++y)
            {
                for (uint32_t x = 0; x < 4; ++x)
                {
                    const uint32_t px = bx * 4 + x;
                    const uint32_t py = by * 4 + y;
                    if (px >= size || py >= size)
                        continue;
                    uint16_t* dst = &outTexels[(static_cast<size_t>(py) * size + px) * 4u];
                    const unsigned short* texel = &decoded[(y * 4 + x) * 3];
                    dst[0] = texel[0];
                    dst[1] = texel[1];
                    dst[2] = texel[2];
                    dst[3] = 0x3C00u; // 1.0
                }
            }
        }
    }
}

bool ReadKEnv(const uint8_t* data, size_t size, EnvironmentFileData& outEnv, std::string* outError, bool keepSource)
{
    outEnv = {};
    BinaryReader file(data, size);
    const uint32_t magic = file.u32();
    const uint32_t version = file.u32();
    if (!file.ok())
        return Fail(outError, "Failed to read environment header");
    if (magic != kKEnvMagic)
        return Fail(outError, "Invalid environment magic");
    if (version < 1 || version > kKEnvVersion)
        return Fail(outError, "Unsupported environment version");

    EnvironmentFileData env;
    env.version = version;
    env.sourcePath = file.string();
    env.skyFormat = static_cast<EnvironmentSkyFormat>(file.u32());
    env.skyFaceSize = file.u32();
    env.skyMipCount = file.u32();
    env.specularFaceSize = file.u32();
    env.specularMipCount = file.u32();
    for (auto& coefficient : env.sh)
        for (float& value : coefficient)
            value = file.f32();

    const uint64_t skyBytes = file.read<uint64_t>();
    if (!file.ok() || !file.count(skyBytes, 1))
        return Fail(outError, "Failed to read environment sky");
    env.sky.resize(static_cast<size_t>(skyBytes));
    file.bytes(env.sky.data(), env.sky.size());

    const uint64_t specularBytes = file.read<uint64_t>();
    if (!file.ok() || !file.count(specularBytes, 1) || specularBytes % sizeof(uint16_t) != 0)
        return Fail(outError, "Failed to read environment reflections");
    env.specular.resize(static_cast<size_t>(specularBytes / sizeof(uint16_t)));
    file.bytes(env.specular.data(), static_cast<size_t>(specularBytes));

    const uint64_t sourceBytes = file.read<uint64_t>();
    if (!file.ok() || !file.count(sourceBytes, 1))
        return Fail(outError, "Failed to read environment source payload");
    if (keepSource)
    {
        env.sourceData.resize(static_cast<size_t>(sourceBytes));
        file.bytes(env.sourceData.data(), env.sourceData.size());
    }

    if (!ValidateEnvironmentData(env, outError))
        return false;
    outEnv = std::move(env);
    return true;
}

bool WriteKEnv(const EnvironmentFileData& env, std::vector<uint8_t>& outBytes, std::string* outError, bool stripSource)
{
    outBytes.clear();
    if (!ValidateEnvironmentData(env, outError))
        return false;

    outBytes.reserve(128 + env.sourcePath.size() + env.sky.size() + env.specular.size() * 2 + (stripSource ? 0 : env.sourceData.size()));
    Append(outBytes, kKEnvMagic);
    Append(outBytes, kKEnvVersion);
    Append(outBytes, static_cast<uint32_t>(env.sourcePath.size()));
    outBytes.insert(outBytes.end(), env.sourcePath.begin(), env.sourcePath.end());
    Append(outBytes, static_cast<uint32_t>(env.skyFormat));
    Append(outBytes, env.skyFaceSize);
    Append(outBytes, env.skyMipCount);
    Append(outBytes, env.specularFaceSize);
    Append(outBytes, env.specularMipCount);
    for (const auto& coefficient : env.sh)
        for (float value : coefficient)
            Append(outBytes, value);
    AppendBytes(outBytes, env.sky.data(), env.sky.size());
    AppendBytes(outBytes, env.specular.data(), env.specular.size() * sizeof(uint16_t));
    if (stripSource)
        AppendBytes(outBytes, nullptr, 0);
    else
        AppendBytes(outBytes, env.sourceData.data(), env.sourceData.size());
    return true;
}

bool LoadKEnvFile(const char* path, EnvironmentFileData& outEnv, std::string* outError, bool keepSource)
{
    KES_ZONE_FN(ASSETS);
    KES_ZONE_TEXTF(ASSETS, "%s", path ? path : "<null>");
    outEnv = {};
    std::vector<uint8_t> fileBytes;
    if (!LoadAssetFileBytes(path, fileBytes, outError))
        return false;
    return ReadKEnv(fileBytes.data(), fileBytes.size(), outEnv, outError, keepSource);
}

bool SaveKEnvFile(const char* path, const EnvironmentFileData& env, std::string* outError)
{
    if (!path || !path[0])
        return Fail(outError, "Missing environment output path");

    std::vector<uint8_t> bytes;
    if (!WriteKEnv(env, bytes, outError))
        return false;

    const std::filesystem::path outputPath(path);
    if (!outputPath.parent_path().empty())
        std::filesystem::create_directories(outputPath.parent_path());
    std::ofstream file(outputPath, std::ios::binary);
    if (!file.is_open())
        return Fail(outError, "Failed to open environment output file");
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file.good())
        return Fail(outError, "Failed to write environment output file");
    return true;
}
