#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "environment_file.h"

struct HdrImage
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<float> rgb; // linear, rows top to bottom
};

// Radiance .hdr (RGBE, flat or RLE scanlines).
bool DecodeRadianceHdr(const uint8_t* data, size_t size, HdrImage& outImage, std::string* outError = nullptr);

struct EnvironmentBakeOptions
{
    uint32_t maxSkyFaceSize = 2048; // the sky face is the source width / 4, rounded down to a power of two
    bool compressSky = true; // BC6H, else RGBA16F
};

// Bakes an equirectangular image (+Z in the middle, +X to its right, up at the top).
bool BakeEnvironment(const HdrImage& equirect, const EnvironmentBakeOptions& options, EnvironmentFileData& outEnv, std::string* outError = nullptr);
