#include "test_framework.h"
#include <cmath>
#include <string>
#include <utility>
#include <vector>
#include "audio_system.h"
#include "physics_material.h"
#include "sound_file.h"
#include "spatial_audio.h"

// Steam Audio runs headless: the simulator and effects need no audio device.
namespace
{
    constexpr int kRate = 48000;
    constexpr int kFrames = 512;
    constexpr float kPi = 3.14159265f;

    // A square of side 2 * halfSize facing Z, at depth z, centred on (cx, cy).
    AcousticMesh Wall(float z, float halfSize, const PhysicsMaterialData& material, float cx = 0.0f, float cy = 0.0f)
    {
        AcousticMesh mesh;
        mesh.vertices = { { cx - halfSize, cy - halfSize, z }, { cx - halfSize, cy + halfSize, z },
            { cx + halfSize, cy + halfSize, z }, { cx + halfSize, cy - halfSize, z } };
        mesh.indices = { 0, 1, 2, 0, 2, 3 };
        mesh.material = material;
        return mesh;
    }

    SpatialAudioSettings DirectOnly()
    {
        SpatialAudioSettings settings;
        settings.reflections = false;
        settings.occlusionRadius = 0.0f; // one ray: occlusion is exactly 0 or 1
        return settings;
    }

    struct Rig
    {
        SpatialAudio spatial;
        SpatialSourceId source = 0;
        AudioListener listener; // origin, facing +Z

        explicit Rig(const SpatialAudioSettings& settings = DirectOnly())
        {
            REQUIRE(spatial.Init(kRate, kFrames, settings));
            source = spatial.AcquireSource({});
            REQUIRE(source != 0);
        }

        DirectPathState Simulate(const Vector3& position)
        {
            spatial.Simulate(listener, { { source, position, 0.05f } }, 1.0f / 60.0f);
            return spatial.GetDirectPath(source);
        }
    };

    PhysicsMaterialData Concrete()
    {
        for (const PhysicsMaterialPreset& preset : PhysicsMaterialPresets())
        {
            if (std::string(preset.name) == "Concrete")
                return preset.data;
        }
        REQUIRE(false); // no Concrete preset
        return {};
    }
}

TEST_CASE("spatial audio: a wall blocks the direct path and transmits by its material")
{
    if (!SpatialAudio::IsCompiledIn())
        return;
    Rig rig;
    const Vector3 behind = { 0.0f, 0.0f, 5.0f };

    DirectPathState clear = rig.Simulate(behind);
    REQUIRE(clear.simulated);
    CHECK_NEAR(clear.occlusion, 1.0, 1e-4);

    const PhysicsMaterialData concrete = Concrete();
    rig.spatial.SetStaticGeometry({ Wall(2.5f, 10.0f, concrete) });
    CHECK(rig.spatial.GetTriangleCount() == 2);
    const DirectPathState blocked = rig.Simulate(behind);
    REQUIRE(blocked.simulated);
    CHECK_NEAR(blocked.occlusion, 0.0, 1e-4);
    for (int band = 0; band < 3; ++band)
        CHECK_NEAR(blocked.transmission[band], concrete.transmission[band], 1e-3);

    // To the side the wall is not in the way.
    CHECK_NEAR(rig.Simulate({ 30.0f, 0.0f, 0.0f }).occlusion, 1.0, 1e-4);

    rig.spatial.ClearGeometry();
    CHECK(rig.spatial.GetTriangleCount() == 0);
    CHECK_NEAR(rig.Simulate(behind).occlusion, 1.0, 1e-4);
}

TEST_CASE("spatial audio: a thicker material lets less sound through")
{
    if (!SpatialAudio::IsCompiledIn())
        return;
    Rig rig;
    PhysicsMaterialData thin;
    thin.transmission[0] = thin.transmission[1] = thin.transmission[2] = 0.5f;
    PhysicsMaterialData thick;
    thick.transmission[0] = thick.transmission[1] = thick.transmission[2] = 0.05f;

    rig.spatial.SetStaticGeometry({ Wall(2.5f, 10.0f, thin) });
    const float throughThin = rig.Simulate({ 0.0f, 0.0f, 5.0f }).transmission[1];
    rig.spatial.SetStaticGeometry({ Wall(2.5f, 10.0f, thick) });
    const float throughThick = rig.Simulate({ 0.0f, 0.0f, 5.0f }).transmission[1];
    CHECK_NEAR(throughThin, 0.5, 1e-3);
    CHECK_NEAR(throughThick, 0.05, 1e-3);

    // A second wall in the way lets less through again.
    rig.spatial.SetStaticGeometry({ Wall(2.0f, 10.0f, thin), Wall(3.0f, 10.0f, thin) });
    const float throughTwo = rig.Simulate({ 0.0f, 0.0f, 5.0f }).transmission[1];
    CHECK(throughTwo < throughThin - 0.05f);
    CHECK(throughTwo > 0.0f);
}

TEST_CASE("spatial audio: instanced geometry follows its transform")
{
    if (!SpatialAudio::IsCompiledIn())
        return;
    Rig rig;
    const Vector3 right = { 5.0f, 0.0f, 0.0f };
    // Local wall 2.5 m in front of the pivot; the pivot sits on the listener.
    const AcousticInstanceId wall = rig.spatial.AddInstance({ Wall(2.5f, 1.0f, {}) }, {}, {});
    REQUIRE(wall != 0);
    CHECK_NEAR(rig.Simulate({ 0.0f, 0.0f, 5.0f }).occlusion, 0.0, 1e-4);
    CHECK_NEAR(rig.Simulate(right).occlusion, 1.0, 1e-4);

    // Same yaw convention as the renderer: +90 degrees turns +Z towards +X.
    rig.spatial.SetInstanceTransform(wall, {}, { 0.0f, kPi * 0.5f, 0.0f });
    CHECK_NEAR(rig.Simulate(right).occlusion, 0.0, 1e-4);
    CHECK_NEAR(rig.Simulate({ 0.0f, 0.0f, 5.0f }).occlusion, 1.0, 1e-4);
    rig.spatial.SetInstanceTransform(wall, {}, { 0.0f, -kPi * 0.5f, 0.0f });
    CHECK_NEAR(rig.Simulate(right).occlusion, 1.0, 1e-4);
    CHECK_NEAR(rig.Simulate({ -5.0f, 0.0f, 0.0f }).occlusion, 0.0, 1e-4);

    // Moved up out of the way, then disabled in place.
    rig.spatial.SetInstanceTransform(wall, { 0.0f, 50.0f, 0.0f }, {});
    CHECK_NEAR(rig.Simulate({ 0.0f, 0.0f, 5.0f }).occlusion, 1.0, 1e-4);
    rig.spatial.SetInstanceTransform(wall, {}, {});
    CHECK_NEAR(rig.Simulate({ 0.0f, 0.0f, 5.0f }).occlusion, 0.0, 1e-4);
    rig.spatial.SetInstanceEnabled(wall, false);
    CHECK(rig.spatial.GetTriangleCount() == 0);
    CHECK_NEAR(rig.Simulate({ 0.0f, 0.0f, 5.0f }).occlusion, 1.0, 1e-4);

    rig.spatial.SetInstanceEnabled(wall, true);
    rig.spatial.RemoveInstance(wall);
    CHECK_NEAR(rig.Simulate({ 0.0f, 0.0f, 5.0f }).occlusion, 1.0, 1e-4);
}

TEST_CASE("spatial audio: occlusion can be turned off per source")
{
    if (!SpatialAudio::IsCompiledIn())
        return;
    SpatialAudio spatial;
    REQUIRE(spatial.Init(kRate, kFrames, DirectOnly()));
    spatial.SetStaticGeometry({ Wall(2.5f, 10.0f, {}) });
    SpatialSourceOptions options;
    options.occlusion = false;
    const SpatialSourceId source = spatial.AcquireSource(options);
    REQUIRE(source != 0);
    spatial.Simulate({}, { { source, { 0.0f, 0.0f, 5.0f }, 1.0f } }, 0.016f);
    CHECK_NEAR(spatial.GetDirectPath(source).occlusion, 1.0, 1e-4);
}

TEST_CASE("spatial audio: sources are recycled and capped")
{
    if (!SpatialAudio::IsCompiledIn())
        return;
    SpatialAudio spatial;
    REQUIRE(spatial.Init(kRate, kFrames, DirectOnly()));
    std::vector<SpatialSourceId> sources;
    for (size_t i = 0; i < SpatialAudio::kMaxSources; ++i)
    {
        sources.push_back(spatial.AcquireSource({}));
        REQUIRE(sources.back() != 0);
    }
    CHECK(spatial.AcquireSource({}) == 0);
    spatial.Simulate({}, {}, 0.016f);
    spatial.ReleaseSource(sources[7]);
    CHECK(spatial.AcquireSource({}) == 0); // still leaving the simulator
    spatial.Simulate({}, {}, 0.016f);
    CHECK(spatial.AcquireSource({}) == sources[7]);
}

TEST_CASE("spatial audio: the HRTF puts a sound on the right in the right ear")
{
    if (!SpatialAudio::IsCompiledIn())
        return;
    const auto energy = [](const Vector3& position, bool hrtf)
    {
        SpatialAudioSettings settings = DirectOnly();
        settings.hrtf = hrtf;
        SpatialAudio spatial;
        REQUIRE(spatial.Init(kRate, kFrames, settings));
        const SpatialSourceId source = spatial.AcquireSource({});
        AudioListener listener;
        std::vector<float> mono(kFrames);
        std::vector<float> stereo(static_cast<size_t>(kFrames) * 2);
        double ears[2] = {};
        uint32_t seed = 1;
        const float gain[2] = { 1.0f, 1.0f };
        for (int block = 0; block < 16; ++block)
        {
            for (float& sample : mono)
            {
                seed = seed * 1664525u + 1013904223u;
                sample = static_cast<float>(seed >> 8) / static_cast<float>(1u << 24) - 0.5f;
            }
            std::fill(stereo.begin(), stereo.end(), 0.0f);
            spatial.Process(source, mono.data(), kFrames, gain, gain, position, listener, stereo.data());
            for (int frame = 0; frame < kFrames; ++frame)
            {
                ears[0] += stereo[static_cast<size_t>(frame) * 2] * stereo[static_cast<size_t>(frame) * 2];
                ears[1] += stereo[static_cast<size_t>(frame) * 2 + 1] * stereo[static_cast<size_t>(frame) * 2 + 1];
            }
        }
        return std::pair<double, double>(ears[0], ears[1]);
    };

    for (bool hrtf : { true, false })
    {
        const auto right = energy({ 4.0f, 0.0f, 0.0f }, hrtf);
        CHECK(right.second > 1.0);
        CHECK(right.second > right.first * 4.0);
        const auto left = energy({ -4.0f, 0.0f, 0.0f }, hrtf);
        CHECK(left.first > 1.0);
        CHECK(left.first > left.second * 4.0);
        const auto front = energy({ 0.0f, 0.0f, 4.0f }, hrtf);
        // The measured HRTF isn't perfectly symmetric (about 2 dB ahead); the sides differ by far more.
        CHECK(front.first / front.second > 0.5);
        CHECK(front.first / front.second < 2.0);
    }
}

TEST_CASE("spatial audio: reflections add reverb from nearby walls")
{
    if (!SpatialAudio::IsCompiledIn())
        return;
    SpatialAudioSettings settings;
    settings.reflectionRays = 1024;
    settings.reflectionBounces = 4;
    settings.reflectionDuration = 0.5f;
    settings.reflectionInterval = 0.0f;
    SpatialAudio spatial;
    REQUIRE(spatial.Init(kRate, kFrames, settings));
    REQUIRE(spatial.HasReflections());

    // A closed 10 m box of hard walls around the listener.
    PhysicsMaterialData hard;
    hard.absorption[0] = hard.absorption[1] = hard.absorption[2] = 0.05f;
    std::vector<AcousticMesh> room;
    for (int axis = 0; axis < 3; ++axis)
    {
        for (float side : { -5.0f, 5.0f })
        {
            AcousticMesh wall = Wall(side, 5.0f, hard);
            for (Vector3& v : wall.vertices)
            {
                const Vector3 p = v;
                v = axis == 0 ? p : axis == 1 ? Vector3{ p.z, p.x, p.y } : Vector3{ p.y, p.z, p.x };
            }
            room.push_back(wall);
        }
    }
    spatial.SetStaticGeometry(room);

    SpatialSourceOptions options;
    options.occlusion = false;
    const SpatialSourceId source = spatial.AcquireSource(options);
    REQUIRE(source != 0);
    const Vector3 position = { 2.0f, 0.0f, 0.0f };
    AudioListener listener;
    for (int run = 0; run < 3; ++run)
    {
        spatial.Simulate(listener, { { source, position, 0.1f } }, 0.1f);
        spatial.WaitForReflections();
    }

    // An impulse, then silence: anything after the direct sound is reverb.
    std::vector<float> mono(kFrames, 0.0f);
    std::vector<float> stereo(static_cast<size_t>(kFrames) * 2);
    const float directGain[2] = { 0.0f, 0.0f }; // reverb only
    const float dryGain[2] = { 1.0f, 1.0f };
    double tail = 0.0;
    for (int block = 0; block < 24; ++block)
    {
        mono[0] = block == 0 ? 1.0f : 0.0f;
        std::fill(stereo.begin(), stereo.end(), 0.0f);
        spatial.Process(source, mono.data(), kFrames, directGain, dryGain, position, listener, stereo.data());
        spatial.EndBlock(listener, stereo.data(), kFrames);
        for (float sample : stereo)
            tail += static_cast<double>(sample) * sample;
    }
    CHECK(tail > 1e-6);

    // Turned off live: nothing reflected.
    settings.reflections = false;
    spatial.SetSettings(settings);
    double off = 0.0;
    for (int block = 0; block < 4; ++block)
    {
        mono[0] = block == 0 ? 1.0f : 0.0f;
        std::fill(stereo.begin(), stereo.end(), 0.0f);
        spatial.Process(source, mono.data(), kFrames, directGain, dryGain, position, listener, stereo.data());
        spatial.EndBlock(listener, stereo.data(), kFrames);
        for (float sample : stereo)
            off += static_cast<double>(sample) * sample;
    }
    CHECK(off < tail * 1e-9); // FFT round-off only
}

TEST_CASE("spatial audio: acoustic meshes take the material's physics")
{
    MeshData mesh;
    mesh.vertices.push_back({ 1.0f, 2.0f, 3.0f, 0, 1, 0, 0, 0, 1, 1, 1, 1 });
    mesh.indices = { 0, 0, 0 };
    PhysicsMaterialData material;
    material.transmission[2] = 0.42f;
    const AcousticMesh acoustic = MakeAcousticMesh(mesh, material);
    REQUIRE(acoustic.vertices.size() == 1);
    CHECK(acoustic.vertices[0].z == 3.0f);
    CHECK(acoustic.indices.size() == 3);
    CHECK(acoustic.material.transmission[2] == 0.42f);
}
