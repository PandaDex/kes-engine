#pragma once
#include <cstdint>
#include <string>
#include <vector>

using EnvironmentHandle = uint32_t;

// .kenv: an HDR sky baked at import time. Holds the sky as a cube for the
// background, the GGX-prefiltered reflection cube and the SH9 irradiance used
// for ambient light, so nothing is filtered at runtime.
//
// Cube faces are ordered +X -X +Y -Y +Z -Z, rows top to bottom, and stored
// face by face, each face with its mips largest first.

enum class EnvironmentSkyFormat : uint32_t
{
    RGBA16F = 1,
    BC6H = 2, // unsigned float
};

struct EnvironmentFileData
{
    uint32_t version = 0;
    std::string sourcePath;

    EnvironmentSkyFormat skyFormat = EnvironmentSkyFormat::BC6H;
    uint32_t skyFaceSize = 0;
    uint32_t skyMipCount = 0;
    std::vector<uint8_t> sky;

    uint32_t specularFaceSize = 0;
    uint32_t specularMipCount = 0;
    std::vector<uint16_t> specular; // RGBA16F

    float sh[9][3] = {}; // irradiance / pi, cosine-convolved

    std::vector<uint8_t> sourceData; // editor only, stripped from packaged builds
};

uint64_t EnvironmentSkyMipBytes(EnvironmentSkyFormat format, uint32_t size);
uint64_t EnvironmentSkyOffset(const EnvironmentFileData& env, uint32_t face, uint32_t mip);
uint64_t EnvironmentSpecularOffset(const EnvironmentFileData& env, uint32_t face, uint32_t mip); // in uint16_t
bool ValidateEnvironmentData(const EnvironmentFileData& env, std::string* outError);

// One sky mip as RGBA16F (BC6H decoded on the CPU, for GPUs without BC).
void DecodeEnvironmentSkyMip(const EnvironmentFileData& env, uint32_t face, uint32_t mip, std::vector<uint16_t>& outTexels);

bool ReadKEnv(const uint8_t* data, size_t size, EnvironmentFileData& outEnv, std::string* outError, bool keepSource = true);
bool WriteKEnv(const EnvironmentFileData& env, std::vector<uint8_t>& outBytes, std::string* outError, bool stripSource = false);
bool LoadKEnvFile(const char* path, EnvironmentFileData& outEnv, std::string* outError = nullptr, bool keepSource = false);
bool SaveKEnvFile(const char* path, const EnvironmentFileData& env, std::string* outError = nullptr);

uint16_t EnvironmentFloatToHalf(float value);
float EnvironmentHalfToFloat(uint16_t value);
