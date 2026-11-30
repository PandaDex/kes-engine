#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "engine_types.h"
#include "mesh.h"
#include "physics_material.h"

// Steam Audio behind the mixer: HRTF (or speaker panning), occlusion and
// transmission through physics materials, air absorption and real-time
// reflections. Without KES_STEAM_AUDIO, Init fails and AudioSystem keeps its
// stereo panner. Steam Audio types stay inside spatial_audio.cpp.

struct AudioListener;

struct SpatialAudioSettings
{
    // Applied live.
    bool hrtf = true; // binaural for headphones; off = stereo speaker panning
    bool occlusion = true;
    bool transmission = true;
    bool airAbsorption = true;
    bool reflections = true;
    float reflectionGain = 1.0f;

    // Fixed once the spatializer starts (maximums; reflections off at start can't be turned on).
    bool enabled = true; // false keeps the built-in stereo panner
    int reflectionRays = 2048;
    int reflectionBounces = 8;
    float reflectionDuration = 1.0f; // seconds of reverb tail
    int reflectionOrder = 1; // ambisonic order of reflected sound
    float reflectionInterval = 0.1f; // seconds between reflection simulations
    int occlusionSamples = 16;
    float occlusionRadius = 0.25f; // meters; sound sources as spheres for gradual occlusion, 0 = one ray
    int simulationThreads = 2;
};

// Triangles in engine space with the physics material of their surface.
struct AcousticMesh
{
    std::vector<Vector3> vertices;
    std::vector<uint32_t> indices;
    PhysicsMaterialData material;
};

AcousticMesh MakeAcousticMesh(const MeshData& mesh, const PhysicsMaterialData& material);

struct SpatialSourceOptions
{
    bool occlusion = true;
    bool reflections = true;
};

struct DirectPathState
{
    float occlusion = 1.0f; // 1 = clear line of sight
    float transmission[3] = { 1.0f, 1.0f, 1.0f };
    float airAbsorption[3] = { 1.0f, 1.0f, 1.0f };
    bool simulated = false;
};

using AcousticInstanceId = uint32_t;
using SpatialSourceId = uint32_t;

class SpatialAudio
{
public:
    SpatialAudio();
    ~SpatialAudio();
    SpatialAudio(const SpatialAudio&) = delete;
    SpatialAudio& operator=(const SpatialAudio&) = delete;

    static bool IsCompiledIn();
    static constexpr size_t kMaxSources = 256;
    static constexpr size_t kMaxReflectionSources = 32;

    bool Init(int sampleRate, int frameSize, const SpatialAudioSettings& settings);
    void Shutdown();
    bool IsActive() const;
    bool HasReflections() const; // created with reflections
    int GetFrameSize() const;
    // Must not run while the audio thread is inside Process/EndBlock (AudioSystem holds its mixer lock).
    void SetSettings(const SpatialAudioSettings& settings);
    const SpatialAudioSettings& GetSettings() const;

    // Game thread. Geometry edits wait for a running reflection simulation to finish.
    void SetStaticGeometry(const std::vector<AcousticMesh>& meshes);
    // Meshes local to the instance; position and rotation as on entities.
    AcousticInstanceId AddInstance(const std::vector<AcousticMesh>& meshes, const Vector3& position, const Vector3& rotation);
    void SetInstanceTransform(AcousticInstanceId id, const Vector3& position, const Vector3& rotation);
    void SetInstanceEnabled(AcousticInstanceId id, bool enabled);
    void RemoveInstance(AcousticInstanceId id);
    void ClearGeometry();
    size_t GetTriangleCount() const;

    // Game thread. 0 when every source is in use.
    SpatialSourceId AcquireSource(const SpatialSourceOptions& options);
    // Only after the audio thread can no longer reach the source.
    void ReleaseSource(SpatialSourceId id);

    struct SourceUpdate
    {
        SpatialSourceId id = 0;
        Vector3 position = {};
        float attenuation = 1.0f;
    };
    // Game thread, once per frame: applies geometry and source changes, runs
    // the direct simulation and starts reflections on the simulation thread.
    void Simulate(const AudioListener& listener, const std::vector<SourceUpdate>& sources, float dt);
    void WaitForReflections();
    DirectPathState GetDirectPath(SpatialSourceId id) const;

    // Audio thread, frameCount == GetFrameSize(). `mono` is the dry signal at
    // unity gain; the direct path ramps between the direct gains (volume and
    // distance), reflections between the dry gains (volume only). Adds to the
    // interleaved stereo output.
    void Process(SpatialSourceId id, const float* mono, int frameCount, const float directGain[2], const float dryGain[2],
        const Vector3& position, const AudioListener& listener, float* stereoOut);
    // Audio thread, after every source of the block: adds the reflected sound.
    void EndBlock(const AudioListener& listener, float* stereoOut, int frameCount);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
