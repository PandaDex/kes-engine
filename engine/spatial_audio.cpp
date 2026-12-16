#include "spatial_audio.h"
#include "audio_system.h"
#include "logger.h"
#include "profiler.h"

AcousticMesh MakeAcousticMesh(const MeshData& mesh, const PhysicsMaterialData& material)
{
    AcousticMesh out;
    out.vertices.reserve(mesh.vertices.size());
    for (const MeshVertex& vertex : mesh.vertices)
        out.vertices.push_back({ vertex.px, vertex.py, vertex.pz });
    out.indices = mesh.indices;
    out.material = material;
    return out;
}

#if KES_HAS_STEAM_AUDIO
#include <phonon.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace
{
    // Engine: left-handed, Z forward. Steam Audio: right-handed, -Z ahead.
    IPLVector3 ToIpl(const Vector3& v)
    {
        return { v.x, v.y, -v.z };
    }

    IPLVector3 IplCross(const IPLVector3& a, const IPLVector3& b)
    {
        return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
    }

    IPLCoordinateSpace3 ListenerSpace(const AudioListener& listener)
    {
        IPLCoordinateSpace3 space = {};
        space.origin = ToIpl(listener.position);
        space.ahead = ToIpl(Vector3Normalize(listener.forward));
        space.up = ToIpl(Vector3Normalize(listener.up));
        space.right = IplCross(space.ahead, space.up);
        return space;
    }

    IPLMaterial ToIplMaterial(const PhysicsMaterialData& material)
    {
        IPLMaterial out = {};
        for (int band = 0; band < 3; ++band)
        {
            out.absorption[band] = ClampFloat(material.absorption[band], 0.0f, 1.0f);
            out.transmission[band] = ClampFloat(material.transmission[band], 0.0f, 1.0f);
        }
        out.scattering = ClampFloat(material.scattering, 0.0f, 1.0f);
        return out;
    }

    // Engine transforms are row vectors through Rx * Ry * Rz, then the
    // translation. Steam Audio wants column vectors in its mirrored space: F * M^T * F.
    IPLMatrix4x4 InstanceMatrix(const Vector3& position, const Vector3& rotation)
    {
        const float cx = std::cos(rotation.x), sx = std::sin(rotation.x);
        const float cy = std::cos(rotation.y), sy = std::sin(rotation.y);
        const float cz = std::cos(rotation.z), sz = std::sin(rotation.z);
        const float rx[3][3] = { { 1, 0, 0 }, { 0, cx, sx }, { 0, -sx, cx } };
        const float ry[3][3] = { { cy, 0, -sy }, { 0, 1, 0 }, { sy, 0, cy } };
        const float rz[3][3] = { { cz, sz, 0 }, { -sz, cz, 0 }, { 0, 0, 1 } };
        float xy[3][3] = {};
        float r[3][3] = {};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                for (int k = 0; k < 3; ++k)
                    xy[i][j] += rx[i][k] * ry[k][j];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                for (int k = 0; k < 3; ++k)
                    r[i][j] += xy[i][k] * rz[k][j];

        const float flip[3] = { 1.0f, 1.0f, -1.0f };
        const float translation[3] = { position.x, position.y, position.z };
        IPLMatrix4x4 m = {};
        for (int i = 0; i < 3; ++i)
        {
            for (int j = 0; j < 3; ++j)
                m.elements[i][j] = flip[i] * flip[j] * r[j][i];
            m.elements[i][3] = flip[i] * translation[i];
        }
        m.elements[3][3] = 1.0f;
        return m;
    }

    void IPLCALL SteamAudioLog(IPLLogLevel level, const char* message)
    {
        if (level == IPL_LOGLEVEL_DEBUG || !message)
            return;
        std::string text = message;
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        EngineLogf("Steam Audio: %s", text.c_str());
    }

    struct MeshBuild
    {
        std::vector<IPLVector3> vertices;
        std::vector<IPLTriangle> triangles;
        std::vector<IPLint32> materialIndices;
        std::vector<IPLMaterial> materials;
    };

    MeshBuild BuildMesh(const std::vector<AcousticMesh>& meshes)
    {
        MeshBuild build;
        for (const AcousticMesh& mesh : meshes)
        {
            if (mesh.indices.size() < 3 || mesh.vertices.empty())
                continue;
            const IPLMaterial material = ToIplMaterial(mesh.material);
            IPLint32 materialIndex = -1;
            for (size_t i = 0; i < build.materials.size(); ++i)
            {
                if (std::memcmp(&build.materials[i], &material, sizeof(IPLMaterial)) == 0)
                    materialIndex = static_cast<IPLint32>(i);
            }
            if (materialIndex < 0)
            {
                materialIndex = static_cast<IPLint32>(build.materials.size());
                build.materials.push_back(material);
            }

            const IPLint32 base = static_cast<IPLint32>(build.vertices.size());
            for (const Vector3& vertex : mesh.vertices)
                build.vertices.push_back(ToIpl(vertex));
            // Mirroring Z turns the engine's clockwise front faces into Steam Audio's counter-clockwise ones.
            for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
            {
                if (mesh.indices[i] >= mesh.vertices.size() || mesh.indices[i + 1] >= mesh.vertices.size() ||
                    mesh.indices[i + 2] >= mesh.vertices.size())
                    continue;
                IPLTriangle triangle = {};
                for (int corner = 0; corner < 3; ++corner)
                    triangle.indices[corner] = base + static_cast<IPLint32>(mesh.indices[i + corner]);
                build.triangles.push_back(triangle);
                build.materialIndices.push_back(materialIndex);
            }
        }
        return build;
    }

    IPLStaticMesh CreateStaticMesh(IPLScene scene, MeshBuild& build)
    {
        if (build.triangles.empty())
            return nullptr;
        IPLStaticMeshSettings settings = {};
        settings.numVertices = static_cast<IPLint32>(build.vertices.size());
        settings.numTriangles = static_cast<IPLint32>(build.triangles.size());
        settings.numMaterials = static_cast<IPLint32>(build.materials.size());
        settings.vertices = build.vertices.data();
        settings.triangles = build.triangles.data();
        settings.materialIndices = build.materialIndices.data();
        settings.materials = build.materials.data();
        IPLStaticMesh mesh = nullptr;
        if (iplStaticMeshCreate(scene, &settings, &mesh) != IPL_STATUS_SUCCESS)
        {
            EngineLog("Steam Audio: iplStaticMeshCreate failed.");
            return nullptr;
        }
        return mesh;
    }

    void AddInterleaved(const IPLAudioBuffer& buffer, float* stereoOut, int frameCount)
    {
        for (int frame = 0; frame < frameCount; ++frame)
        {
            stereoOut[frame * 2 + 0] += buffer.data[0][frame];
            stereoOut[frame * 2 + 1] += buffer.data[1][frame];
        }
    }

    void RampInto(const float* input, float* output, int frameCount, const float gain[2])
    {
        const float inverse = 1.0f / static_cast<float>(frameCount);
        for (int frame = 0; frame < frameCount; ++frame)
        {
            const float t = static_cast<float>(frame + 1) * inverse;
            output[frame] = input[frame] * (gain[0] + (gain[1] - gain[0]) * t);
        }
    }
}

struct SpatialAudio::Impl
{
    enum class SlotState
    {
        Free,
        Active,
        Releasing
    };

    struct Slot
    {
        IPLSource source = nullptr;
        IPLDirectEffect direct = nullptr;
        IPLBinauralEffect binaural = nullptr;
        IPLPanningEffect panning = nullptr;
        IPLReflectionEffect reflection = nullptr;
        bool reflectionSlot = false;
        SlotState state = SlotState::Free;
        bool inSimulator = false;
        bool pendingAdd = false;
        SpatialSourceOptions options;
        Vector3 position = {};
        std::atomic<float> attenuation{ 1.0f };
        std::atomic<bool> attenuationDirty{ true };
        std::atomic<bool> directReady{ false };
        std::atomic<bool> reflectionReady{ false };
    };

    struct Instance
    {
        IPLScene subScene = nullptr;
        IPLStaticMesh mesh = nullptr;
        IPLInstancedMesh instanced = nullptr;
        bool enabled = true;
        bool added = false;
        bool transformDirty = false;
        Vector3 position = {};
        Vector3 rotation = {};
        size_t triangles = 0;
    };

    SpatialAudioSettings settings;
    int sampleRate = 48000;
    int frameSize = 512;
    bool reflectionsCreated = false;
    int ambisonicChannels = 4;
    int irSize = 0;

    IPLContext context = nullptr;
    IPLHRTF hrtf = nullptr;
    IPLScene scene = nullptr;
    IPLSimulator simulator = nullptr;
    IPLReflectionMixer reflectionMixer = nullptr;
    IPLAmbisonicsDecodeEffect decode = nullptr;
    IPLStaticMesh staticMesh = nullptr;
    size_t staticTriangles = 0;
    std::unordered_map<AcousticInstanceId, Instance> instances;
    AcousticInstanceId nextInstanceId = 1;
    bool sceneDirty = false;
    bool simulatorDirty = false;

    std::unique_ptr<Slot[]> slots;
    std::vector<size_t> pendingRemovals;

    IPLAudioBuffer monoIn = {};
    IPLAudioBuffer monoDirect = {};
    IPLAudioBuffer stereo = {};
    IPLAudioBuffer ambisonics = {};
    IPLAudioBuffer decoded = {};

    std::thread reflectionThread;
    std::mutex reflectionMutex;
    std::condition_variable reflectionWake;
    std::condition_variable reflectionDone;
    bool reflectionRequested = false;
    bool reflectionQuit = false;
    std::atomic<bool> reflectionBusy{ false };
    std::vector<size_t> reflectionRunSlots;
    float reflectionTimer = 0.0f;

    static float IPLCALL ReflectionDistanceAttenuation(IPLfloat32 distance, void* userData)
    {
        const Slot* slot = static_cast<const Slot*>(userData);
        return ComputeDistanceGain(distance, slot ? slot->attenuation.load(std::memory_order_relaxed) : 1.0f);
    }

    IPLAudioSettings AudioSettings() const
    {
        return { sampleRate, frameSize };
    }

    bool CreateSlotObjects(Slot& slot)
    {
        if (slot.direct)
            return true;
        IPLAudioSettings audio = AudioSettings();
        IPLDirectEffectSettings directSettings = { 1 };
        IPLBinauralEffectSettings binauralSettings = { hrtf };
        IPLPanningEffectSettings panningSettings = {};
        panningSettings.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
        IPLSourceSettings sourceSettings = {};
        sourceSettings.flags = static_cast<IPLSimulationFlags>(IPL_SIMULATIONFLAGS_DIRECT |
            (slot.reflectionSlot ? IPL_SIMULATIONFLAGS_REFLECTIONS : 0));

        bool ok = iplDirectEffectCreate(context, &audio, &directSettings, &slot.direct) == IPL_STATUS_SUCCESS &&
            iplBinauralEffectCreate(context, &audio, &binauralSettings, &slot.binaural) == IPL_STATUS_SUCCESS &&
            iplPanningEffectCreate(context, &audio, &panningSettings, &slot.panning) == IPL_STATUS_SUCCESS &&
            iplSourceCreate(simulator, &sourceSettings, &slot.source) == IPL_STATUS_SUCCESS;
        if (ok && slot.reflectionSlot)
        {
            IPLReflectionEffectSettings reflectionSettings = { IPL_REFLECTIONEFFECTTYPE_CONVOLUTION, irSize, ambisonicChannels };
            ok = iplReflectionEffectCreate(context, &audio, &reflectionSettings, &slot.reflection) == IPL_STATUS_SUCCESS;
        }
        if (!ok)
        {
            EngineLog("Steam Audio: creating a sound source failed.");
            ReleaseSlotObjects(slot);
        }
        return ok;
    }

    void ReleaseSlotObjects(Slot& slot)
    {
        if (slot.source && slot.inSimulator)
            iplSourceRemove(slot.source, simulator);
        slot.inSimulator = false;
        if (slot.source)
            iplSourceRelease(&slot.source);
        if (slot.direct)
            iplDirectEffectRelease(&slot.direct);
        if (slot.binaural)
            iplBinauralEffectRelease(&slot.binaural);
        if (slot.panning)
            iplPanningEffectRelease(&slot.panning);
        if (slot.reflection)
            iplReflectionEffectRelease(&slot.reflection);
    }

    void ReleaseInstance(Instance& instance)
    {
        if (instance.instanced && instance.added)
            iplInstancedMeshRemove(instance.instanced, scene);
        instance.added = false;
        if (instance.instanced)
            iplInstancedMeshRelease(&instance.instanced);
        if (instance.mesh && instance.subScene)
            iplStaticMeshRemove(instance.mesh, instance.subScene);
        if (instance.mesh)
            iplStaticMeshRelease(&instance.mesh);
        if (instance.subScene)
            iplSceneRelease(&instance.subScene);
    }

    void ReleaseStaticMesh()
    {
        if (!staticMesh)
            return;
        iplStaticMeshRemove(staticMesh, scene);
        iplStaticMeshRelease(&staticMesh);
        staticTriangles = 0;
        sceneDirty = true;
    }

    // Only while the reflection thread is idle.
    void ApplyPendingChanges()
    {
        for (auto& [id, instance] : instances)
        {
            (void)id;
            if (instance.transformDirty && instance.instanced)
            {
                iplInstancedMeshUpdateTransform(instance.instanced, scene, InstanceMatrix(instance.position, instance.rotation));
                instance.transformDirty = false;
                sceneDirty = true;
            }
        }
        if (sceneDirty)
        {
            iplSceneCommit(scene);
            sceneDirty = false;
            simulatorDirty = true;
        }

        for (size_t index : pendingRemovals)
        {
            Slot& slot = slots[index];
            if (slot.inSimulator)
                iplSourceRemove(slot.source, simulator);
            slot.inSimulator = false;
            slot.state = SlotState::Free;
            simulatorDirty = true;
        }
        pendingRemovals.clear();

        for (size_t index = 0; index < kMaxSources; ++index)
        {
            Slot& slot = slots[index];
            if (slot.pendingAdd && slot.state == SlotState::Active)
            {
                iplSourceAdd(slot.source, simulator);
                slot.inSimulator = true;
                simulatorDirty = true;
            }
            slot.pendingAdd = false;
        }

        if (simulatorDirty)
        {
            iplSimulatorCommit(simulator);
            simulatorDirty = false;
        }
    }

    IPLSimulationInputs SourceInputs(Slot& slot)
    {
        IPLSimulationInputs inputs = {};
        inputs.flags = static_cast<IPLSimulationFlags>(IPL_SIMULATIONFLAGS_DIRECT |
            (slot.reflectionSlot ? IPL_SIMULATIONFLAGS_REFLECTIONS : 0));
        int directFlags = 0;
        if (settings.airAbsorption)
            directFlags |= IPL_DIRECTSIMULATIONFLAGS_AIRABSORPTION;
        if (slot.options.occlusion && (settings.occlusion || settings.transmission))
            directFlags |= IPL_DIRECTSIMULATIONFLAGS_OCCLUSION | IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION;
        inputs.directFlags = static_cast<IPLDirectSimulationFlags>(directFlags);
        inputs.source.origin = ToIpl(slot.position);
        inputs.source.ahead = { 0.0f, 0.0f, -1.0f };
        inputs.source.up = { 0.0f, 1.0f, 0.0f };
        inputs.source.right = { 1.0f, 0.0f, 0.0f };
        inputs.distanceAttenuationModel.type = IPL_DISTANCEATTENUATIONTYPE_CALLBACK;
        inputs.distanceAttenuationModel.callback = &Impl::ReflectionDistanceAttenuation;
        inputs.distanceAttenuationModel.userData = &slot;
        inputs.distanceAttenuationModel.dirty = slot.attenuationDirty.exchange(false) ? IPL_TRUE : IPL_FALSE;
        inputs.airAbsorptionModel.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
        inputs.directivity.dipoleWeight = 0.0f;
        inputs.directivity.dipolePower = 0.0f;
        const bool volumetric = settings.occlusionRadius > 0.0f && settings.occlusionSamples > 1;
        inputs.occlusionType = volumetric ? IPL_OCCLUSIONTYPE_VOLUMETRIC : IPL_OCCLUSIONTYPE_RAYCAST;
        inputs.occlusionRadius = settings.occlusionRadius;
        inputs.numOcclusionSamples = (std::max)(settings.occlusionSamples, 1);
        inputs.numTransmissionRays = 3;
        for (int band = 0; band < 3; ++band)
            inputs.reverbScale[band] = 1.0f;
        return inputs;
    }

    void ReflectionLoop()
    {
        for (;;)
        {
            {
                std::unique_lock<std::mutex> lock(reflectionMutex);
                reflectionWake.wait(lock, [this]
                    { return reflectionRequested || reflectionQuit; });
                if (reflectionQuit)
                    return;
                reflectionRequested = false;
            }
            {
                KES_ZONE(AUDIO, "Steam Audio reflections");
                iplSimulatorRunReflections(simulator);
            }
            for (size_t index : reflectionRunSlots)
                slots[index].reflectionReady.store(true, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lock(reflectionMutex);
                reflectionBusy.store(false, std::memory_order_release);
            }
            reflectionDone.notify_all();
        }
    }

    void WaitForReflections()
    {
        std::unique_lock<std::mutex> lock(reflectionMutex);
        reflectionDone.wait(lock, [this]
            { return !reflectionBusy.load(std::memory_order_acquire); });
    }
};

SpatialAudio::SpatialAudio() = default;

SpatialAudio::~SpatialAudio()
{
    Shutdown();
}

bool SpatialAudio::IsCompiledIn()
{
    return true;
}

bool SpatialAudio::Init(int sampleRate, int frameSize, const SpatialAudioSettings& settings)
{
    KES_ZONE_FN(AUDIO);
    Shutdown();
    auto state = std::make_unique<Impl>();
    Impl& s = *state;
    s.settings = settings;
    s.sampleRate = sampleRate;
    s.frameSize = frameSize;
    s.reflectionsCreated = settings.reflections;
    const int order = std::clamp(settings.reflectionOrder, 0, 3);
    s.settings.reflectionOrder = order;
    s.ambisonicChannels = (order + 1) * (order + 1);
    s.irSize = (std::max)(1, static_cast<int>((std::max)(settings.reflectionDuration, 0.1f) * static_cast<float>(sampleRate)));

    IPLContextSettings contextSettings = {};
    contextSettings.version = STEAMAUDIO_VERSION;
    contextSettings.logCallback = &SteamAudioLog;
    // AVX-512 can lower the clock speed enough to cost more than it gains.
    contextSettings.simdLevel = IPL_SIMDLEVEL_AVX2;
    if (iplContextCreate(&contextSettings, &s.context) != IPL_STATUS_SUCCESS)
    {
        EngineLog("Steam Audio: iplContextCreate failed; 3D sounds use stereo panning.");
        return false;
    }

    IPLAudioSettings audio = s.AudioSettings();
    IPLHRTFSettings hrtfSettings = {};
    hrtfSettings.type = IPL_HRTFTYPE_DEFAULT;
    hrtfSettings.volume = 1.0f;
    hrtfSettings.normType = IPL_HRTFNORMTYPE_NONE;
    IPLSceneSettings sceneSettings = {};
    sceneSettings.type = IPL_SCENETYPE_DEFAULT;

    IPLSimulationSettings simulation = {};
    simulation.flags = static_cast<IPLSimulationFlags>(IPL_SIMULATIONFLAGS_DIRECT |
        (s.reflectionsCreated ? IPL_SIMULATIONFLAGS_REFLECTIONS : 0));
    simulation.sceneType = IPL_SCENETYPE_DEFAULT;
    simulation.reflectionType = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
    simulation.maxNumOcclusionSamples = (std::max)(settings.occlusionSamples, 1);
    simulation.maxNumRays = (std::max)(settings.reflectionRays, 1);
    simulation.numDiffuseSamples = 32;
    simulation.maxDuration = static_cast<float>(s.irSize) / static_cast<float>(sampleRate);
    simulation.maxOrder = order;
    simulation.maxNumSources = static_cast<IPLint32>(kMaxReflectionSources);
    simulation.numThreads = (std::max)(settings.simulationThreads, 1);
    simulation.rayBatchSize = 1;
    simulation.samplingRate = sampleRate;
    simulation.frameSize = frameSize;

    bool ok = iplHRTFCreate(s.context, &audio, &hrtfSettings, &s.hrtf) == IPL_STATUS_SUCCESS &&
        iplSceneCreate(s.context, &sceneSettings, &s.scene) == IPL_STATUS_SUCCESS &&
        iplSimulatorCreate(s.context, &simulation, &s.simulator) == IPL_STATUS_SUCCESS &&
        iplAudioBufferAllocate(s.context, 1, frameSize, &s.monoIn) == IPL_STATUS_SUCCESS &&
        iplAudioBufferAllocate(s.context, 1, frameSize, &s.monoDirect) == IPL_STATUS_SUCCESS &&
        iplAudioBufferAllocate(s.context, 2, frameSize, &s.stereo) == IPL_STATUS_SUCCESS;
    if (ok && s.reflectionsCreated)
    {
        IPLReflectionEffectSettings reflectionSettings = { IPL_REFLECTIONEFFECTTYPE_CONVOLUTION, s.irSize, s.ambisonicChannels };
        IPLAmbisonicsDecodeEffectSettings decodeSettings = {};
        decodeSettings.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
        decodeSettings.hrtf = s.hrtf;
        decodeSettings.maxOrder = order;
        ok = iplReflectionMixerCreate(s.context, &audio, &reflectionSettings, &s.reflectionMixer) == IPL_STATUS_SUCCESS &&
            iplAmbisonicsDecodeEffectCreate(s.context, &audio, &decodeSettings, &s.decode) == IPL_STATUS_SUCCESS &&
            iplAudioBufferAllocate(s.context, s.ambisonicChannels, frameSize, &s.ambisonics) == IPL_STATUS_SUCCESS &&
            iplAudioBufferAllocate(s.context, 2, frameSize, &s.decoded) == IPL_STATUS_SUCCESS;
    }

    s.slots = std::make_unique<Impl::Slot[]>(kMaxSources);
    for (size_t index = 0; index < kMaxReflectionSources && s.reflectionsCreated; ++index)
        s.slots[index].reflectionSlot = true;

    impl = std::move(state);
    if (!ok)
    {
        EngineLog("Steam Audio: initialization failed; 3D sounds use stereo panning.");
        Shutdown();
        return false;
    }

    iplSimulatorSetScene(impl->simulator, impl->scene);
    iplSceneCommit(impl->scene);
    iplSimulatorCommit(impl->simulator);
    if (impl->reflectionsCreated)
    {
        Impl* running = impl.get();
        impl->reflectionThread = std::thread([running]
            { running->ReflectionLoop(); });
    }

    EngineLogf("Steam Audio %d.%d.%d initialized (%d Hz, %d-frame blocks, reflections %s).", STEAMAUDIO_VERSION_MAJOR,
        STEAMAUDIO_VERSION_MINOR, STEAMAUDIO_VERSION_PATCH, sampleRate, frameSize, impl->reflectionsCreated ? "on" : "off");
    return true;
}

void SpatialAudio::Shutdown()
{
    if (!impl)
        return;
    Impl& s = *impl;
    if (s.reflectionThread.joinable())
    {
        s.WaitForReflections();
        {
            std::lock_guard<std::mutex> lock(s.reflectionMutex);
            s.reflectionQuit = true;
        }
        s.reflectionWake.notify_all();
        s.reflectionThread.join();
    }

    if (s.slots)
    {
        for (size_t index = 0; index < kMaxSources; ++index)
            s.ReleaseSlotObjects(s.slots[index]);
    }
    for (auto& [id, instance] : s.instances)
    {
        (void)id;
        s.ReleaseInstance(instance);
    }
    s.instances.clear();
    if (s.staticMesh)
        s.ReleaseStaticMesh();

    IPLAudioBuffer* buffers[] = { &s.monoIn, &s.monoDirect, &s.stereo, &s.ambisonics, &s.decoded };
    for (IPLAudioBuffer* buffer : buffers)
    {
        if (buffer->data)
            iplAudioBufferFree(s.context, buffer);
    }
    if (s.decode)
        iplAmbisonicsDecodeEffectRelease(&s.decode);
    if (s.reflectionMixer)
        iplReflectionMixerRelease(&s.reflectionMixer);
    if (s.simulator)
        iplSimulatorRelease(&s.simulator);
    if (s.scene)
        iplSceneRelease(&s.scene);
    if (s.hrtf)
        iplHRTFRelease(&s.hrtf);
    if (s.context)
        iplContextRelease(&s.context);
    impl.reset();
}

bool SpatialAudio::IsActive() const
{
    return impl != nullptr;
}

bool SpatialAudio::HasReflections() const
{
    return impl && impl->reflectionsCreated;
}

int SpatialAudio::GetFrameSize() const
{
    return impl ? impl->frameSize : 0;
}

void SpatialAudio::SetSettings(const SpatialAudioSettings& settings)
{
    if (!impl)
        return;
    SpatialAudioSettings& live = impl->settings;
    live.hrtf = settings.hrtf;
    live.occlusion = settings.occlusion;
    live.transmission = settings.transmission;
    live.airAbsorption = settings.airAbsorption;
    live.reflections = settings.reflections && impl->reflectionsCreated;
    live.reflectionGain = (std::max)(settings.reflectionGain, 0.0f);
    live.reflectionRays = std::clamp(settings.reflectionRays, 1, live.reflectionRays);
    live.reflectionBounces = (std::max)(settings.reflectionBounces, 1);
    live.reflectionInterval = (std::max)(settings.reflectionInterval, 0.0f);
    live.occlusionRadius = (std::max)(settings.occlusionRadius, 0.0f);
}

const SpatialAudioSettings& SpatialAudio::GetSettings() const
{
    static const SpatialAudioSettings defaults;
    return impl ? impl->settings : defaults;
}

void SpatialAudio::SetStaticGeometry(const std::vector<AcousticMesh>& meshes)
{
    if (!impl)
        return;
    KES_ZONE_FN(AUDIO);
    Impl& s = *impl;
    s.WaitForReflections();
    s.ReleaseStaticMesh();
    MeshBuild build = BuildMesh(meshes);
    s.staticMesh = CreateStaticMesh(s.scene, build);
    if (s.staticMesh)
    {
        iplStaticMeshAdd(s.staticMesh, s.scene);
        s.staticTriangles = build.triangles.size();
        EngineLogf("Steam Audio: static geometry %zu triangles, %zu materials.", build.triangles.size(), build.materials.size());
    }
    s.sceneDirty = true;
}

AcousticInstanceId SpatialAudio::AddInstance(const std::vector<AcousticMesh>& meshes, const Vector3& position, const Vector3& rotation)
{
    if (!impl)
        return 0;
    Impl& s = *impl;
    MeshBuild build = BuildMesh(meshes);
    if (build.triangles.empty())
        return 0;

    Impl::Instance instance;
    IPLSceneSettings sceneSettings = {};
    sceneSettings.type = IPL_SCENETYPE_DEFAULT;
    if (iplSceneCreate(s.context, &sceneSettings, &instance.subScene) != IPL_STATUS_SUCCESS)
        return 0;
    instance.mesh = CreateStaticMesh(instance.subScene, build);
    if (!instance.mesh)
    {
        s.ReleaseInstance(instance);
        return 0;
    }
    iplStaticMeshAdd(instance.mesh, instance.subScene);
    iplSceneCommit(instance.subScene);

    IPLInstancedMeshSettings settings = {};
    settings.subScene = instance.subScene;
    settings.transform = InstanceMatrix(position, rotation);
    if (iplInstancedMeshCreate(s.scene, &settings, &instance.instanced) != IPL_STATUS_SUCCESS)
    {
        s.ReleaseInstance(instance);
        return 0;
    }
    instance.position = position;
    instance.rotation = rotation;
    instance.triangles = build.triangles.size();

    s.WaitForReflections();
    iplInstancedMeshAdd(instance.instanced, s.scene);
    instance.added = true;
    s.sceneDirty = true;
    const AcousticInstanceId id = s.nextInstanceId++;
    s.instances.emplace(id, instance);
    return id;
}

void SpatialAudio::SetInstanceTransform(AcousticInstanceId id, const Vector3& position, const Vector3& rotation)
{
    if (!impl)
        return;
    auto it = impl->instances.find(id);
    if (it == impl->instances.end())
        return;
    Impl::Instance& instance = it->second;
    if (Vector3Length(instance.position - position) < 0.0005f && Vector3Length(instance.rotation - rotation) < 0.0005f)
        return;
    instance.position = position;
    instance.rotation = rotation;
    instance.transformDirty = true;
}

void SpatialAudio::SetInstanceEnabled(AcousticInstanceId id, bool enabled)
{
    if (!impl)
        return;
    auto it = impl->instances.find(id);
    if (it == impl->instances.end() || it->second.enabled == enabled)
        return;
    Impl::Instance& instance = it->second;
    impl->WaitForReflections();
    instance.enabled = enabled;
    if (enabled && !instance.added)
        iplInstancedMeshAdd(instance.instanced, impl->scene);
    else if (!enabled && instance.added)
        iplInstancedMeshRemove(instance.instanced, impl->scene);
    instance.added = enabled;
    impl->sceneDirty = true;
}

void SpatialAudio::RemoveInstance(AcousticInstanceId id)
{
    if (!impl)
        return;
    auto it = impl->instances.find(id);
    if (it == impl->instances.end())
        return;
    impl->WaitForReflections();
    impl->ReleaseInstance(it->second);
    impl->instances.erase(it);
    impl->sceneDirty = true;
}

void SpatialAudio::ClearGeometry()
{
    if (!impl)
        return;
    impl->WaitForReflections();
    for (auto& [id, instance] : impl->instances)
    {
        (void)id;
        impl->ReleaseInstance(instance);
    }
    impl->instances.clear();
    impl->ReleaseStaticMesh();
    impl->sceneDirty = true;
}

size_t SpatialAudio::GetTriangleCount() const
{
    if (!impl)
        return 0;
    size_t count = impl->staticTriangles;
    for (const auto& [id, instance] : impl->instances)
    {
        (void)id;
        if (instance.enabled)
            count += instance.triangles;
    }
    return count;
}

SpatialSourceId SpatialAudio::AcquireSource(const SpatialSourceOptions& options)
{
    if (!impl)
        return 0;
    Impl& s = *impl;
    const bool wantsReflections = options.reflections && s.reflectionsCreated;
    auto findFree = [&](size_t begin, size_t end) -> size_t
    {
        for (size_t index = begin; index < end; ++index)
        {
            if (s.slots[index].state == Impl::SlotState::Free)
                return index;
        }
        return kMaxSources;
    };
    const size_t reflectionEnd = s.reflectionsCreated ? kMaxReflectionSources : 0;
    size_t index = wantsReflections ? findFree(0, reflectionEnd) : kMaxSources;
    if (index == kMaxSources)
        index = findFree(reflectionEnd, kMaxSources);
    if (index == kMaxSources)
        index = findFree(0, reflectionEnd);
    if (index == kMaxSources)
        return 0;

    Impl::Slot& slot = s.slots[index];
    if (!s.CreateSlotObjects(slot))
        return 0;
    iplDirectEffectReset(slot.direct);
    iplBinauralEffectReset(slot.binaural);
    iplPanningEffectReset(slot.panning);
    if (slot.reflection)
        iplReflectionEffectReset(slot.reflection);
    slot.options = options;
    slot.options.reflections = wantsReflections && slot.reflectionSlot;
    slot.state = Impl::SlotState::Active;
    slot.pendingAdd = true;
    slot.directReady.store(false);
    slot.reflectionReady.store(false);
    slot.attenuationDirty.store(true);
    return static_cast<SpatialSourceId>(index + 1);
}

void SpatialAudio::ReleaseSource(SpatialSourceId id)
{
    if (!impl || id == 0 || id > kMaxSources)
        return;
    Impl::Slot& slot = impl->slots[id - 1];
    if (slot.state != Impl::SlotState::Active)
        return;
    slot.pendingAdd = false;
    slot.directReady.store(false);
    slot.reflectionReady.store(false);
    if (slot.inSimulator)
    {
        slot.state = Impl::SlotState::Releasing;
        impl->pendingRemovals.push_back(id - 1);
    }
    else
    {
        slot.state = Impl::SlotState::Free;
    }
}

void SpatialAudio::Simulate(const AudioListener& listener, const std::vector<SourceUpdate>& sources, float dt)
{
    if (!impl)
        return;
    KES_ZONE_FN(AUDIO);
    Impl& s = *impl;
    const bool idle = !s.reflectionBusy.load(std::memory_order_acquire);
    if (idle)
        s.ApplyPendingChanges();

    for (const SourceUpdate& update : sources)
    {
        if (update.id == 0 || update.id > kMaxSources)
            continue;
        Impl::Slot& slot = s.slots[update.id - 1];
        slot.position = update.position;
        if (slot.attenuation.load(std::memory_order_relaxed) != update.attenuation)
        {
            slot.attenuation.store(update.attenuation, std::memory_order_relaxed);
            slot.attenuationDirty.store(true);
        }
    }

    IPLSimulationSharedInputs shared = {};
    shared.listener = ListenerSpace(listener);
    iplSimulatorSetSharedInputs(s.simulator, IPL_SIMULATIONFLAGS_DIRECT, &shared);
    bool anySource = false;
    for (size_t index = 0; index < kMaxSources; ++index)
    {
        Impl::Slot& slot = s.slots[index];
        if (slot.state != Impl::SlotState::Active || !slot.inSimulator)
            continue;
        IPLSimulationInputs inputs = s.SourceInputs(slot);
        iplSourceSetInputs(slot.source, IPL_SIMULATIONFLAGS_DIRECT, &inputs);
        anySource = true;
    }
    if (anySource)
    {
        KES_ZONE(AUDIO, "Steam Audio direct");
        iplSimulatorRunDirect(s.simulator);
        for (size_t index = 0; index < kMaxSources; ++index)
        {
            Impl::Slot& slot = s.slots[index];
            if (slot.state == Impl::SlotState::Active && slot.inSimulator)
                slot.directReady.store(true, std::memory_order_release);
        }
    }

    s.reflectionTimer += dt;
    if (!s.reflectionsCreated || !s.settings.reflections || !idle || s.reflectionTimer < s.settings.reflectionInterval)
        return;
    s.reflectionRunSlots.clear();
    for (size_t index = 0; index < kMaxReflectionSources; ++index)
    {
        Impl::Slot& slot = s.slots[index];
        if (slot.state == Impl::SlotState::Active && slot.inSimulator && slot.reflectionSlot)
        {
            IPLSimulationInputs inputs = s.SourceInputs(slot);
            iplSourceSetInputs(slot.source, IPL_SIMULATIONFLAGS_REFLECTIONS, &inputs);
            s.reflectionRunSlots.push_back(index);
        }
    }
    if (s.reflectionRunSlots.empty())
        return;

    s.reflectionTimer = 0.0f;
    shared.numRays = (std::max)(s.settings.reflectionRays, 1);
    shared.numBounces = (std::max)(s.settings.reflectionBounces, 1);
    shared.duration = static_cast<float>(s.irSize) / static_cast<float>(s.sampleRate);
    shared.order = s.settings.reflectionOrder;
    shared.irradianceMinDistance = 1.0f;
    iplSimulatorSetSharedInputs(s.simulator, IPL_SIMULATIONFLAGS_REFLECTIONS, &shared);
    {
        std::lock_guard<std::mutex> lock(s.reflectionMutex);
        s.reflectionBusy.store(true, std::memory_order_release);
        s.reflectionRequested = true;
    }
    s.reflectionWake.notify_one();
}

void SpatialAudio::WaitForReflections()
{
    if (impl)
        impl->WaitForReflections();
}

DirectPathState SpatialAudio::GetDirectPath(SpatialSourceId id) const
{
    DirectPathState state;
    if (!impl || id == 0 || id > kMaxSources)
        return state;
    const Impl::Slot& slot = impl->slots[id - 1];
    if (!slot.directReady.load(std::memory_order_acquire) || !slot.source)
        return state;
    IPLSimulationOutputs outputs = {};
    iplSourceGetOutputs(slot.source, IPL_SIMULATIONFLAGS_DIRECT, &outputs);
    state.occlusion = outputs.direct.occlusion;
    for (int band = 0; band < 3; ++band)
    {
        state.transmission[band] = outputs.direct.transmission[band];
        state.airAbsorption[band] = outputs.direct.airAbsorption[band];
    }
    state.simulated = true;
    return state;
}

void SpatialAudio::Process(SpatialSourceId id, const float* mono, int frameCount, const float directGain[2], const float dryGain[2],
    const Vector3& position, const AudioListener& listener, float* stereoOut)
{
    if (!impl || id == 0 || id > kMaxSources || frameCount != impl->frameSize)
        return;
    Impl& s = *impl;
    Impl::Slot& slot = s.slots[id - 1];
    if (!slot.direct)
        return;

    RampInto(mono, s.monoIn.data[0], frameCount, directGain);
    if (slot.directReady.load(std::memory_order_acquire))
    {
        IPLSimulationOutputs outputs = {};
        iplSourceGetOutputs(slot.source, IPL_SIMULATIONFLAGS_DIRECT, &outputs);
        IPLDirectEffectParams params = outputs.direct;
        int flags = 0;
        if (s.settings.airAbsorption)
            flags |= IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION;
        if (slot.options.occlusion && s.settings.occlusion)
        {
            flags |= IPL_DIRECTEFFECTFLAGS_APPLYOCCLUSION;
            if (s.settings.transmission)
                flags |= IPL_DIRECTEFFECTFLAGS_APPLYTRANSMISSION;
        }
        params.flags = static_cast<IPLDirectEffectFlags>(flags);
        params.transmissionType = IPL_TRANSMISSIONTYPE_FREQDEPENDENT;
        params.distanceAttenuation = 1.0f;
        params.directivity = 1.0f;
        iplDirectEffectApply(slot.direct, &params, &s.monoIn, &s.monoDirect);
    }
    else
    {
        std::memcpy(s.monoDirect.data[0], s.monoIn.data[0], sizeof(float) * static_cast<size_t>(frameCount));
    }

    const IPLVector3 sourcePosition = ToIpl(position);
    const IPLCoordinateSpace3 space = ListenerSpace(listener);
    const float distance = Vector3Length(position - listener.position);
    IPLVector3 direction = { 0.0f, 0.0f, -1.0f };
    if (distance > 0.0001f)
        direction = iplCalculateRelativeDirection(s.context, sourcePosition, space.origin, space.ahead, space.up);
    if (s.settings.hrtf)
    {
        IPLBinauralEffectParams params = {};
        params.direction = direction;
        params.interpolation = IPL_HRTFINTERPOLATION_NEAREST;
        // A sound at the listener's head has no direction to come from.
        params.spatialBlend = ClampFloat(distance / 0.25f, 0.0f, 1.0f);
        params.hrtf = s.hrtf;
        iplBinauralEffectApply(slot.binaural, &params, &s.monoDirect, &s.stereo);
    }
    else
    {
        IPLPanningEffectParams params = {};
        params.direction = direction;
        iplPanningEffectApply(slot.panning, &params, &s.monoDirect, &s.stereo);
    }
    AddInterleaved(s.stereo, stereoOut, frameCount);

    if (!slot.reflection || !slot.options.reflections || !s.settings.reflections ||
        !slot.reflectionReady.load(std::memory_order_acquire))
        return;
    IPLSimulationOutputs outputs = {};
    iplSourceGetOutputs(slot.source, IPL_SIMULATIONFLAGS_REFLECTIONS, &outputs);
    if (!outputs.reflections.ir)
        return;
    const float reflectionGain[2] = { dryGain[0] * s.settings.reflectionGain, dryGain[1] * s.settings.reflectionGain };
    RampInto(mono, s.monoIn.data[0], frameCount, reflectionGain);
    IPLReflectionEffectParams params = outputs.reflections;
    params.type = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
    params.numChannels = s.ambisonicChannels;
    params.irSize = s.irSize;
    iplReflectionEffectApply(slot.reflection, &params, &s.monoIn, &s.ambisonics, s.reflectionMixer);
}

void SpatialAudio::EndBlock(const AudioListener& listener, float* stereoOut, int frameCount)
{
    if (!impl || !impl->reflectionsCreated || !impl->settings.reflections || frameCount != impl->frameSize)
        return;
    Impl& s = *impl;
    IPLReflectionEffectParams params = {};
    params.type = IPL_REFLECTIONEFFECTTYPE_CONVOLUTION;
    params.numChannels = s.ambisonicChannels;
    params.irSize = s.irSize;
    iplReflectionMixerApply(s.reflectionMixer, &params, &s.ambisonics);

    IPLAmbisonicsDecodeEffectParams decodeParams = {};
    decodeParams.order = s.settings.reflectionOrder;
    decodeParams.hrtf = s.hrtf;
    decodeParams.orientation = ListenerSpace(listener);
    decodeParams.binaural = s.settings.hrtf ? IPL_TRUE : IPL_FALSE;
    iplAmbisonicsDecodeEffectApply(s.decode, &decodeParams, &s.ambisonics, &s.decoded);
    AddInterleaved(s.decoded, stereoOut, frameCount);
}

#else // !KES_HAS_STEAM_AUDIO

struct SpatialAudio::Impl
{
};

SpatialAudio::SpatialAudio() = default;
SpatialAudio::~SpatialAudio() = default;
bool SpatialAudio::IsCompiledIn()
{
    return false;
}
bool SpatialAudio::Init(int, int, const SpatialAudioSettings&)
{
    return false;
}
void SpatialAudio::Shutdown() {}
bool SpatialAudio::IsActive() const
{
    return false;
}
bool SpatialAudio::HasReflections() const
{
    return false;
}
int SpatialAudio::GetFrameSize() const
{
    return 0;
}
void SpatialAudio::SetSettings(const SpatialAudioSettings&) {}
const SpatialAudioSettings& SpatialAudio::GetSettings() const
{
    static const SpatialAudioSettings defaults;
    return defaults;
}
void SpatialAudio::SetStaticGeometry(const std::vector<AcousticMesh>&) {}
AcousticInstanceId SpatialAudio::AddInstance(const std::vector<AcousticMesh>&, const Vector3&, const Vector3&)
{
    return 0;
}
void SpatialAudio::SetInstanceTransform(AcousticInstanceId, const Vector3&, const Vector3&) {}
void SpatialAudio::SetInstanceEnabled(AcousticInstanceId, bool) {}
void SpatialAudio::RemoveInstance(AcousticInstanceId) {}
void SpatialAudio::ClearGeometry() {}
size_t SpatialAudio::GetTriangleCount() const
{
    return 0;
}
SpatialSourceId SpatialAudio::AcquireSource(const SpatialSourceOptions&)
{
    return 0;
}
void SpatialAudio::ReleaseSource(SpatialSourceId) {}
void SpatialAudio::Simulate(const AudioListener&, const std::vector<SourceUpdate>&, float) {}
void SpatialAudio::WaitForReflections() {}
DirectPathState SpatialAudio::GetDirectPath(SpatialSourceId) const
{
    return {};
}
void SpatialAudio::Process(SpatialSourceId, const float*, int, const float[2], const float[2], const Vector3&, const AudioListener&, float*) {}
void SpatialAudio::EndBlock(const AudioListener&, float*, int) {}

#endif
