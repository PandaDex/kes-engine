#include "environment_bake.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cmp_core.h>
#include <cstring>
#include <sstream>
#include <thread>

namespace
{
    constexpr float kPi = 3.14159265358979f;
    // Must match render::kEnvironmentFaceSize / kEnvironmentMipCount.
    constexpr uint32_t kSpecularFaceSize = 128;
    constexpr uint32_t kSpecularMipCount = 6;
    constexpr uint32_t kSpecularSamples = 512;

    bool Fail(std::string* outError, const std::string& message)
    {
        if (outError)
            *outError = message;
        return false;
    }

    template<typename Fn>
    void ParallelFor(uint32_t count, Fn fn)
    {
        const uint32_t threads = std::clamp(std::thread::hardware_concurrency(), 1u, std::max(count, 1u));
        if (threads <= 1)
        {
            for (uint32_t i = 0; i < count; ++i)
                fn(i);
            return;
        }
        std::atomic<uint32_t> next{ 0 };
        std::vector<std::thread> workers;
        workers.reserve(threads);
        for (uint32_t t = 0; t < threads; ++t)
        {
            workers.emplace_back([&]
            {
                for (uint32_t i = next++; i < count; i = next++)
                    fn(i);
            });
        }
        for (std::thread& worker : workers)
            worker.join();
    }

    struct Vec3
    {
        float x, y, z;
    };

    Vec3 operator*(const Vec3& v, float s) { return { v.x * s, v.y * s, v.z * s }; }
    Vec3 operator+(const Vec3& a, const Vec3& b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    Vec3 operator-(const Vec3& a, const Vec3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    Vec3 Cross(const Vec3& a, const Vec3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
    Vec3 Normalize(const Vec3& v)
    {
        const float length = std::sqrt(Dot(v, v));
        return length > 0.0f ? v * (1.0f / length) : Vec3{ 0, 1, 0 };
    }

    // Same mapping as render_common.cpp and the GPU cube lookup.
    Vec3 CubeDirection(int face, float u, float v)
    {
        switch (face)
        {
        case 0:  return Normalize({ 1.0f, -v, -u });
        case 1:  return Normalize({ -1.0f, -v, u });
        case 2:  return Normalize({ u, 1.0f, v });
        case 3:  return Normalize({ u, -1.0f, -v });
        case 4:  return Normalize({ u, -v, 1.0f });
        default: return Normalize({ -u, -v, -1.0f });
        }
    }

    void CubeFaceUV(const Vec3& d, int& face, float& u, float& v)
    {
        const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
        if (ax >= ay && ax >= az)
        {
            face = d.x >= 0.0f ? 0 : 1;
            u = (d.x >= 0.0f ? -d.z : d.z) / ax;
            v = -d.y / ax;
        }
        else if (ay >= az)
        {
            face = d.y >= 0.0f ? 2 : 3;
            u = d.x / ay;
            v = (d.y >= 0.0f ? d.z : -d.z) / ay;
        }
        else
        {
            face = d.z >= 0.0f ? 4 : 5;
            u = (d.z >= 0.0f ? d.x : -d.x) / az;
            v = -d.y / az;
        }
    }

    Vec3 SampleEquirect(const HdrImage& image, const Vec3& d)
    {
        const float u = 0.5f + std::atan2(d.x, d.z) / (2.0f * kPi);
        const float v = std::acos(std::clamp(d.y, -1.0f, 1.0f)) / kPi;
        const float fx = u * image.width - 0.5f;
        const float fy = std::clamp(v * image.height - 0.5f, 0.0f, static_cast<float>(image.height - 1));
        const int x0 = static_cast<int>(std::floor(fx));
        const int y0 = static_cast<int>(fy);
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        const int w = static_cast<int>(image.width);
        const int y1 = std::min(y0 + 1, static_cast<int>(image.height) - 1);
        auto texel = [&](int x, int y)
        {
            x = ((x % w) + w) % w;
            const float* p = &image.rgb[(static_cast<size_t>(y) * image.width + x) * 3];
            return Vec3{ p[0], p[1], p[2] };
        };
        const Vec3 top = texel(x0, y0) * (1.0f - tx) + texel(x0 + 1, y0) * tx;
        const Vec3 bottom = texel(x0, y1) * (1.0f - tx) + texel(x0 + 1, y1) * tx;
        return top * (1.0f - ty) + bottom * ty;
    }

    // Float RGB cube with a full mip chain, faces[face][mip].
    struct Cube
    {
        uint32_t size = 0;
        uint32_t mipCount = 0;
        std::vector<std::vector<float>> faces[6];

        uint32_t MipSize(uint32_t mip) const { return std::max(size >> mip, 1u); }

        Vec3 Bilinear(int face, uint32_t mip, float u, float v) const
        {
            const uint32_t s = MipSize(mip);
            const float limit = static_cast<float>(s - 1);
            const float fx = std::clamp((u + 1.0f) * 0.5f * s - 0.5f, 0.0f, limit);
            const float fy = std::clamp((v + 1.0f) * 0.5f * s - 0.5f, 0.0f, limit);
            const uint32_t x0 = static_cast<uint32_t>(fx), y0 = static_cast<uint32_t>(fy);
            const uint32_t x1 = std::min(x0 + 1, s - 1), y1 = std::min(y0 + 1, s - 1);
            const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
            const std::vector<float>& texels = faces[face][mip];
            auto at = [&](uint32_t x, uint32_t y)
            {
                const float* p = &texels[(static_cast<size_t>(y) * s + x) * 3];
                return Vec3{ p[0], p[1], p[2] };
            };
            return (at(x0, y0) * (1.0f - tx) + at(x1, y0) * tx) * (1.0f - ty) + (at(x0, y1) * (1.0f - tx) + at(x1, y1) * tx) * ty;
        }

        Vec3 Sample(const Vec3& d, float lod) const
        {
            int face;
            float u, v;
            CubeFaceUV(d, face, u, v);
            lod = std::clamp(lod, 0.0f, static_cast<float>(mipCount - 1));
            const uint32_t m0 = static_cast<uint32_t>(lod);
            const uint32_t m1 = std::min(m0 + 1, mipCount - 1);
            const float t = lod - static_cast<float>(m0);
            const Vec3 a = Bilinear(face, m0, u, v);
            return t > 0.0f ? a * (1.0f - t) + Bilinear(face, m1, u, v) * t : a;
        }
    };

    // Mip 0 from the equirect; cube.faces[*][0] must already be sized.
    void BuildSourceCube(const HdrImage& image, Cube& cube)
    {
        const uint32_t size = cube.size;
        // 2x2 samples per texel: near the poles one texel covers many source pixels.
        ParallelFor(6 * size, [&](uint32_t job)
        {
            const int face = static_cast<int>(job / size);
            const uint32_t y = job % size;
            std::vector<float>& texels = cube.faces[face][0];
            for (uint32_t x = 0; x < size; ++x)
            {
                Vec3 sum = { 0, 0, 0 };
                for (int sy = 0; sy < 2; ++sy)
                {
                    for (int sx = 0; sx < 2; ++sx)
                    {
                        const float u = 2.0f * (static_cast<float>(x) + 0.25f + 0.5f * sx) / size - 1.0f;
                        const float v = 2.0f * (static_cast<float>(y) + 0.25f + 0.5f * sy) / size - 1.0f;
                        sum = sum + SampleEquirect(image, CubeDirection(face, u, v));
                    }
                }
                float* dst = &texels[(static_cast<size_t>(y) * size + x) * 3];
                dst[0] = sum.x * 0.25f;
                dst[1] = sum.y * 0.25f;
                dst[2] = sum.z * 0.25f;
            }
        });
    }

    void BuildCubeMips(Cube& cube)
    {
        for (uint32_t mip = 1; mip < cube.mipCount; ++mip)
        {
            const uint32_t s = cube.MipSize(mip);
            const uint32_t parent = cube.MipSize(mip - 1);
            for (int face = 0; face < 6; ++face)
            {
                const std::vector<float>& src = cube.faces[face][mip - 1];
                std::vector<float>& dst = cube.faces[face][mip];
                dst.resize(static_cast<size_t>(s) * s * 3);
                for (uint32_t y = 0; y < s; ++y)
                {
                    for (uint32_t x = 0; x < s; ++x)
                    {
                        for (int c = 0; c < 3; ++c)
                        {
                            const uint32_t x0 = std::min(x * 2, parent - 1), x1 = std::min(x * 2 + 1, parent - 1);
                            const uint32_t y0 = std::min(y * 2, parent - 1), y1 = std::min(y * 2 + 1, parent - 1);
                            const float sum = src[(static_cast<size_t>(y0) * parent + x0) * 3 + c] + src[(static_cast<size_t>(y0) * parent + x1) * 3 + c] +
                                src[(static_cast<size_t>(y1) * parent + x0) * 3 + c] + src[(static_cast<size_t>(y1) * parent + x1) * 3 + c];
                            dst[(static_cast<size_t>(y) * s + x) * 3 + c] = sum * 0.25f;
                        }
                    }
                }
            }
        }
    }

    bool EncodeSky(const Cube& cube, bool compress, EnvironmentFileData& env, std::string* outError)
    {
        env.skyFormat = compress ? EnvironmentSkyFormat::BC6H : EnvironmentSkyFormat::RGBA16F;
        env.skyFaceSize = cube.size;
        env.skyMipCount = cube.mipCount;
        env.sky.assign(static_cast<size_t>(EnvironmentSkyOffset(env, 6, 0)), 0);

        if (!compress)
        {
            for (uint32_t face = 0; face < 6; ++face)
            {
                for (uint32_t mip = 0; mip < cube.mipCount; ++mip)
                {
                    const std::vector<float>& src = cube.faces[face][mip];
                    uint16_t* dst = reinterpret_cast<uint16_t*>(env.sky.data() + EnvironmentSkyOffset(env, face, mip));
                    for (size_t i = 0; i < src.size() / 3; ++i)
                    {
                        uint16_t texel[4] = { EnvironmentFloatToHalf(src[i * 3]), EnvironmentFloatToHalf(src[i * 3 + 1]),
                            EnvironmentFloatToHalf(src[i * 3 + 2]), 0x3C00u };
                        std::memcpy(dst + i * 4, texel, sizeof(texel));
                    }
                }
            }
            return true;
        }

        void* options = nullptr;
        if (CreateOptionsBC6(&options) != 0 || !options)
            return Fail(outError, "BC6H encoder setup failed");
        SetQualityBC6(options, 0.05f);
        SetSignedBC6(options, false);

        struct Job
        {
            uint32_t face, mip, firstBlockRow;
        };
        std::vector<Job> jobs;
        for (uint32_t face = 0; face < 6; ++face)
            for (uint32_t mip = 0; mip < cube.mipCount; ++mip)
            {
                const uint32_t blocks = (cube.MipSize(mip) + 3) / 4;
                for (uint32_t row = 0; row < blocks; ++row)
                    jobs.push_back({ face, mip, row });
            }

        ParallelFor(static_cast<uint32_t>(jobs.size()), [&](uint32_t index)
        {
            const Job& job = jobs[index];
            const uint32_t s = cube.MipSize(job.mip);
            const uint32_t blocks = (s + 3) / 4;
            const std::vector<float>& src = cube.faces[job.face][job.mip];
            uint8_t* dst = env.sky.data() + EnvironmentSkyOffset(env, job.face, job.mip) + static_cast<size_t>(job.firstBlockRow) * blocks * 16u;
            uint16_t block[48];
            for (uint32_t bx = 0; bx < blocks; ++bx)
            {
                for (uint32_t y = 0; y < 4; ++y)
                {
                    for (uint32_t x = 0; x < 4; ++x)
                    {
                        const uint32_t px = std::min(bx * 4 + x, s - 1);
                        const uint32_t py = std::min(job.firstBlockRow * 4 + y, s - 1);
                        for (int c = 0; c < 3; ++c)
                            block[(y * 4 + x) * 3 + c] = EnvironmentFloatToHalf(std::max(src[(static_cast<size_t>(py) * s + px) * 3 + c], 0.0f));
                    }
                }
                CompressBlockBC6(block, 12, dst + bx * 16u, options);
            }
        });
        DestroyOptionsBC6(options);
        return true;
    }

    float RadicalInverse(uint32_t bits)
    {
        bits = (bits << 16u) | (bits >> 16u);
        bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
        bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
        bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
        bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
        return static_cast<float>(bits) * 2.3283064365386963e-10f;
    }

    // GGX prefilter with filtered importance sampling: each sample reads the
    // source mip whose texel matches the sample's solid angle, which keeps a
    // bright sun from turning into fireflies at low sample counts.
    void BuildSpecular(const Cube& source, EnvironmentFileData& env)
    {
        env.specularFaceSize = kSpecularFaceSize;
        env.specularMipCount = kSpecularMipCount;
        env.specular.assign(static_cast<size_t>(EnvironmentSpecularOffset(env, 6, 0)), 0);

        const float sourceTexelAngle = 4.0f * kPi / (6.0f * static_cast<float>(source.size) * static_cast<float>(source.size));
        struct Job
        {
            uint32_t face, mip;
        };
        std::vector<Job> jobs;
        for (uint32_t face = 0; face < 6; ++face)
            for (uint32_t mip = 0; mip < kSpecularMipCount; ++mip)
                jobs.push_back({ face, mip });

        ParallelFor(static_cast<uint32_t>(jobs.size()), [&](uint32_t index)
        {
            const Job& job = jobs[index];
            const uint32_t s = std::max(kSpecularFaceSize >> job.mip, 1u);
            const float roughness = static_cast<float>(job.mip) / static_cast<float>(kSpecularMipCount - 1);
            const float a = roughness * roughness;
            const float a2 = a * a;
            const float baseLod = std::log2(static_cast<float>(source.size) / static_cast<float>(s));
            uint16_t* dst = env.specular.data() + EnvironmentSpecularOffset(env, job.face, job.mip);
            for (uint32_t py = 0; py < s; ++py)
            {
                for (uint32_t px = 0; px < s; ++px)
                {
                    const float u = 2.0f * (static_cast<float>(px) + 0.5f) / s - 1.0f;
                    const float v = 2.0f * (static_cast<float>(py) + 0.5f) / s - 1.0f;
                    const Vec3 n = CubeDirection(static_cast<int>(job.face), u, v);
                    Vec3 color = { 0, 0, 0 };
                    if (job.mip == 0)
                    {
                        color = source.Sample(n, baseLod);
                    }
                    else
                    {
                        const Vec3 up = std::fabs(n.z) < 0.999f ? Vec3{ 0, 0, 1 } : Vec3{ 1, 0, 0 };
                        const Vec3 tx = Normalize(Cross(up, n));
                        const Vec3 ty = Cross(n, tx);
                        float weight = 0.0f;
                        for (uint32_t i = 0; i < kSpecularSamples; ++i)
                        {
                            const float xi0 = (static_cast<float>(i) + 0.5f) / kSpecularSamples;
                            const float xi1 = RadicalInverse(i);
                            const float phi = 2.0f * kPi * xi0;
                            const float cosTheta = std::sqrt((1.0f - xi1) / (1.0f + (a2 - 1.0f) * xi1));
                            const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
                            const Vec3 h = Normalize(tx * (sinTheta * std::cos(phi)) + ty * (sinTheta * std::sin(phi)) + n * cosTheta);
                            const float ndoth = Dot(n, h);
                            const Vec3 l = h * (2.0f * ndoth) - n;
                            const float ndotl = Dot(n, l);
                            if (ndotl <= 0.0f)
                                continue;
                            const float denom = ndoth * ndoth * (a2 - 1.0f) + 1.0f;
                            const float d = a2 / (kPi * denom * denom);
                            const float pdf = d * 0.25f; // D * NoH / (4 VoH) with N = V
                            const float sampleAngle = 1.0f / (static_cast<float>(kSpecularSamples) * std::max(pdf, 1e-6f));
                            const float lod = std::max(0.5f * std::log2(sampleAngle / sourceTexelAngle) + 1.0f, baseLod);
                            color = color + source.Sample(Normalize(l), lod) * ndotl;
                            weight += ndotl;
                        }
                        color = color * (1.0f / std::max(weight, 1e-6f));
                    }
                    uint16_t* texel = dst + (static_cast<size_t>(py) * s + px) * 4;
                    texel[0] = EnvironmentFloatToHalf(color.x);
                    texel[1] = EnvironmentFloatToHalf(color.y);
                    texel[2] = EnvironmentFloatToHalf(color.z);
                    texel[3] = 0x3C00u;
                }
            }
        });
    }

    // Same projection as render::BuildEnvironment: SH9, cosine-convolved, / pi.
    void BuildIrradiance(const Cube& source, EnvironmentFileData& env)
    {
        constexpr int kShSize = 32;
        const float lod = std::max(std::log2(static_cast<float>(source.size) / kShSize), 0.0f);
        double coefficients[9][3] = {};
        double totalWeight = 0.0;
        for (int face = 0; face < 6; ++face)
        {
            for (int py = 0; py < kShSize; ++py)
            {
                for (int px = 0; px < kShSize; ++px)
                {
                    const float u = 2.0f * (static_cast<float>(px) + 0.5f) / kShSize - 1.0f;
                    const float v = 2.0f * (static_cast<float>(py) + 0.5f) / kShSize - 1.0f;
                    const Vec3 d = CubeDirection(face, u, v);
                    const double weight = 1.0 / std::pow(1.0 + u * u + v * v, 1.5);
                    const Vec3 radiance = source.Sample(d, lod);
                    const double basis[9] = {
                        0.282095,
                        0.488603 * d.y, 0.488603 * d.z, 0.488603 * d.x,
                        1.092548 * d.x * d.y, 1.092548 * d.y * d.z, 0.315392 * (3.0 * d.z * d.z - 1.0),
                        1.092548 * d.x * d.z, 0.546274 * (d.x * d.x - d.y * d.y)
                    };
                    const float rgb[3] = { radiance.x, radiance.y, radiance.z };
                    for (int i = 0; i < 9; ++i)
                        for (int c = 0; c < 3; ++c)
                            coefficients[i][c] += rgb[c] * basis[i] * weight;
                    totalWeight += weight;
                }
            }
        }
        const double normalize = 4.0 * kPi / totalWeight;
        const double band[9] = { 1.0, 2.0 / 3.0, 2.0 / 3.0, 2.0 / 3.0, 0.25, 0.25, 0.25, 0.25, 0.25 };
        for (int i = 0; i < 9; ++i)
            for (int c = 0; c < 3; ++c)
                env.sh[i][c] = static_cast<float>(coefficients[i][c] * normalize * band[i]);
    }

    // RGBE

    float RgbeComponent(uint8_t mantissa, uint8_t exponent)
    {
        return exponent == 0 ? 0.0f : std::ldexp(static_cast<float>(mantissa) + 0.5f, static_cast<int>(exponent) - 136);
    }

    bool ReadLine(const uint8_t* data, size_t size, size_t& pos, std::string& line)
    {
        line.clear();
        while (pos < size && data[pos] != '\n')
            line.push_back(static_cast<char>(data[pos++]));
        if (pos >= size)
            return false;
        ++pos;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        return true;
    }

    bool ReadScanline(const uint8_t* data, size_t size, size_t& pos, uint32_t width, uint8_t* out)
    {
        auto flat = [&](uint32_t start) -> bool
        {
            // Flat pixels, with the old run-length scheme (1,1,1,count) repeating the previous one.
            uint32_t x = start;
            int shift = 0;
            while (x < width)
            {
                if (pos + 4 > size)
                    return false;
                const uint8_t* p = data + pos;
                pos += 4;
                if (p[0] == 1 && p[1] == 1 && p[2] == 1)
                {
                    if (x == 0)
                        return false;
                    const uint32_t count = static_cast<uint32_t>(p[3]) << shift;
                    if (count > width - x)
                        return false;
                    for (uint32_t i = 0; i < count; ++i, ++x)
                        std::memcpy(out + x * 4, out + (x - 1) * 4, 4);
                    shift += 8;
                }
                else
                {
                    std::memcpy(out + x * 4, p, 4);
                    ++x;
                    shift = 0;
                }
            }
            return true;
        };

        if (width < 8 || width > 0x7FFF || pos + 4 > size)
            return flat(0);
        const uint8_t* head = data + pos;
        if (head[0] != 2 || head[1] != 2 || (head[2] & 0x80))
            return flat(0);
        if ((static_cast<uint32_t>(head[2]) << 8 | head[3]) != width)
            return false;
        pos += 4;

        // New RLE: each of the four channels separately.
        for (int c = 0; c < 4; ++c)
        {
            uint32_t x = 0;
            while (x < width)
            {
                if (pos >= size)
                    return false;
                uint32_t count = data[pos++];
                if (count > 128)
                {
                    count -= 128;
                    if (count > width - x || pos >= size)
                        return false;
                    const uint8_t value = data[pos++];
                    for (uint32_t i = 0; i < count; ++i)
                        out[(x++) * 4 + c] = value;
                }
                else
                {
                    if (count == 0 || count > width - x || pos + count > size)
                        return false;
                    for (uint32_t i = 0; i < count; ++i)
                        out[(x++) * 4 + c] = data[pos++];
                }
            }
        }
        return true;
    }
}

bool DecodeRadianceHdr(const uint8_t* data, size_t size, HdrImage& outImage, std::string* outError)
{
    outImage = {};
    size_t pos = 0;
    std::string line;
    if (!ReadLine(data, size, pos, line) || (line.rfind("#?RADIANCE", 0) != 0 && line.rfind("#?RGBE", 0) != 0))
        return Fail(outError, "Not a Radiance .hdr file");
    while (true)
    {
        if (!ReadLine(data, size, pos, line))
            return Fail(outError, "Truncated .hdr header");
        if (line.empty())
            break;
        if (line.rfind("FORMAT=", 0) == 0 && line != "FORMAT=32-bit_rle_rgbe")
            return Fail(outError, "Unsupported .hdr pixel format: " + line.substr(7));
    }

    if (!ReadLine(data, size, pos, line))
        return Fail(outError, "Missing .hdr resolution");
    std::istringstream resolution(line);
    std::string yAxis, xAxis;
    int height = 0, width = 0;
    if (!(resolution >> yAxis >> height >> xAxis >> width) || width <= 0 || height <= 0 || xAxis != "+X" || (yAxis != "-Y" && yAxis != "+Y"))
        return Fail(outError, "Unsupported .hdr orientation: " + line);
    if (width > 65536 || height > 65536)
        return Fail(outError, ".hdr image is too large");

    const bool flipped = yAxis == "+Y"; // rows stored bottom to top
    outImage.width = static_cast<uint32_t>(width);
    outImage.height = static_cast<uint32_t>(height);
    outImage.rgb.resize(static_cast<size_t>(width) * height * 3);
    std::vector<uint8_t> scanline(static_cast<size_t>(width) * 4);
    for (int y = 0; y < height; ++y)
    {
        if (!ReadScanline(data, size, pos, outImage.width, scanline.data()))
        {
            outImage = {};
            return Fail(outError, "Corrupt .hdr pixel data");
        }
        const int row = flipped ? height - 1 - y : y;
        float* dst = &outImage.rgb[static_cast<size_t>(row) * width * 3];
        for (int x = 0; x < width; ++x)
        {
            const uint8_t* p = &scanline[static_cast<size_t>(x) * 4];
            dst[x * 3 + 0] = RgbeComponent(p[0], p[3]);
            dst[x * 3 + 1] = RgbeComponent(p[1], p[3]);
            dst[x * 3 + 2] = RgbeComponent(p[2], p[3]);
        }
    }
    return true;
}

bool BakeEnvironment(const HdrImage& equirect, const EnvironmentBakeOptions& options, EnvironmentFileData& outEnv, std::string* outError)
{
    if (equirect.width < 4 || equirect.height < 2 || equirect.rgb.size() != static_cast<size_t>(equirect.width) * equirect.height * 3)
        return Fail(outError, "Invalid source image");

    uint32_t faceSize = 16;
    const uint32_t limit = std::max(std::min(equirect.width / 4, options.maxSkyFaceSize), 16u);
    while (faceSize * 2 <= limit)
        faceSize *= 2;

    Cube source;
    source.size = faceSize;
    source.mipCount = 1;
    while ((faceSize >> source.mipCount) > 0)
        ++source.mipCount;
    for (auto& face : source.faces)
    {
        face.resize(source.mipCount);
        face[0].resize(static_cast<size_t>(faceSize) * faceSize * 3);
    }
    BuildSourceCube(equirect, source);
    BuildCubeMips(source);

    EnvironmentFileData env;
    if (!EncodeSky(source, options.compressSky, env, outError))
        return false;
    BuildSpecular(source, env);
    BuildIrradiance(source, env);
    if (!ValidateEnvironmentData(env, outError))
        return false;
    outEnv = std::move(env);
    return true;
}
