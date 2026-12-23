#include "audio_system.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "file_paths.h"
#include "logger.h"
#include "sound_file.h"
#include "profiler.h"

namespace
{
    constexpr float kSilentGain = 0.00001f;
    constexpr float kDistanceCutoff = 0.01f; // -40 dB
    constexpr int kMaxSoundClassDepth = 32;

    class MutexLock
    {
    public:
        explicit MutexLock(SDL_Mutex* m) : mutex(m) { if (mutex) SDL_LockMutex(mutex); }
        ~MutexLock() { if (mutex) SDL_UnlockMutex(mutex); }
        MutexLock(const MutexLock&) = delete;
        MutexLock& operator=(const MutexLock&) = delete;

    private:
        SDL_Mutex* mutex;
    };
}

const char* AudioBusName(AudioBus bus)
{
    switch (bus)
    {
    case AudioBus::Effects: return "Effects";
    case AudioBus::Music:   return "Music";
    case AudioBus::Ambient: return "Ambient";
    case AudioBus::Voice:   return "Voice";
    case AudioBus::Ui:      return "Ui";
    case AudioBus::Count:   break;
    }
    return "?";
}

float ComputeStereoPan(const AudioListener& listener, const Vector3& soundPosition)
{
    const Vector3 toSound = soundPosition - listener.position;
    const float distance = Vector3Length(toSound);
    if (distance <= 0.0001f)
        return 0.0f;
    // up x forward: the engine is left-handed.
    const Vector3 right = Vector3Normalize(Vector3Cross(listener.up, listener.forward));
    return ClampFloat(Vector3Dot(toSound / distance, right), -1.0f, 1.0f);
}

float ComputeDistanceGain(float distance, float attenuation)
{
    const float gain = 1.0f / (1.0f + (std::max)(distance, 0.0f) * (std::max)(attenuation, 0.001f));
    return gain <= kDistanceCutoff ? 0.0f : (gain - kDistanceCutoff) / (1.0f - kDistanceCutoff);
}

bool AudioSystem::Init()
{
    KES_ZONE_FN(AUDIO);
    EngineLog("Audio system initialization begin.");
    mutex = SDL_CreateMutex();
    if (!mutex)
    {
        EngineLogf("SDL_CreateMutex failed: %s", SDL_GetError());
        return false;
    }

    // Reserved up front so the audio thread never allocates.
    voices.reserve(kMaxVoices);
    mixOrder.reserve(kMaxVoices);
    mixGains.reserve(kMaxVoices * 2);
    mixBuffer.assign(static_cast<size_t>(kBlockFrames) * 2, 0.0f);
    mixBufferRead = kBlockFrames;
    monoScratch.assign(static_cast<size_t>(kBlockFrames), 0.0f);
    spatialUpdates.reserve(kMaxVoices);

    // One fixed mixer format; SDL converts to the hardware's. Resident clips are converted when loaded.
    deviceSpec = { SDL_AUDIO_F32, 2, 48000 };
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &deviceSpec, &AudioSystem::SDLAudioCallback, this);
    if (!stream)
    {
        // No audio device: run silent instead of failing startup.
        EngineLogf("No audio output (%s); continuing without sound.", SDL_GetError());
        return true;
    }

    if (spatialSettings.enabled && !spatial.Init(deviceSpec.freq, kBlockFrames, spatialSettings) && SpatialAudio::IsCompiledIn())
        EngineLog("Spatial audio unavailable; 3D sounds use stereo panning.");

    if (!SDL_ResumeAudioStreamDevice(stream))
        EngineLogf("SDL_ResumeAudioStreamDevice failed: %s", SDL_GetError());
    EngineLogf("Audio system initialized. freq=%d channels=%d.", deviceSpec.freq, deviceSpec.channels);
    return true;
}

void AudioSystem::Shutdown()
{
    KES_ZONE_FN(AUDIO);
    const bool running = stream || mutex;
    if (running)
        EngineLog("Audio system shutdown begin.");
    if (stream)
    {
        SDL_DestroyAudioStream(stream);
        stream = nullptr;
    }
    spatial.Shutdown();
    paused = false;
    musicVoice = 0;

    clipCache.clear();
    voices.clear();
    soundClasses.clear();

    if (mutex)
    {
        SDL_DestroyMutex(mutex);
        mutex = nullptr;
    }
    if (running)
        EngineLog("Audio system shutdown complete.");
}

void AudioSystem::Update(float dt)
{
    KES_ZONE_FN(AUDIO);
    (void)dt;
    if (!mutex)
        return;

    SDL_LockMutex(mutex);
    CleanupVoices();
    if (musicVoice != 0 && !FindVoice(musicVoice))
        musicVoice = 0;
    spatialUpdates.clear();
    for (const AudioVoice& voice : voices)
    {
        if (voice.spatialSource != 0)
            spatialUpdates.push_back({ voice.spatialSource, voice.position, EffectiveAttenuation(voice) });
    }
    const AudioListener currentListener = listener;
    SDL_UnlockMutex(mutex);

    spatial.Simulate(currentListener, spatialUpdates, dt);
}

void AudioSystem::SetSpatialAudioSettings(const SpatialAudioSettings& settings)
{
    if (mutex)
        SDL_LockMutex(mutex);
    spatialSettings = settings;
    spatial.SetSettings(settings);
    if (mutex)
        SDL_UnlockMutex(mutex);
}

void AudioSystem::SetAcousticGeometry(const std::vector<AcousticMesh>& meshes)
{
    spatial.SetStaticGeometry(meshes);
}

AcousticInstanceId AudioSystem::AddAcousticInstance(const std::vector<AcousticMesh>& meshes, const Vector3& position, const Vector3& rotation)
{
    return spatial.AddInstance(meshes, position, rotation);
}

void AudioSystem::SetAcousticInstanceTransform(AcousticInstanceId id, const Vector3& position, const Vector3& rotation)
{
    spatial.SetInstanceTransform(id, position, rotation);
}

void AudioSystem::SetAcousticInstanceEnabled(AcousticInstanceId id, bool enabled)
{
    spatial.SetInstanceEnabled(id, enabled);
}

void AudioSystem::RemoveAcousticInstance(AcousticInstanceId id)
{
    spatial.RemoveInstance(id);
}

void AudioSystem::ClearAcousticGeometry()
{
    spatial.ClearGeometry();
}

bool AudioSystem::UsesSpatializer(const AudioVoice& voice) const
{
    return voice.spatial && voice.spatialSource != 0;
}

float AudioSystem::VoiceLoudness(const AudioVoice& voice, const float gains[2]) const
{
    // Spatialized voices carry the direct-path gain in [0] and the dry gain (reflections) in [1].
    return UsesSpatializer(voice) ? gains[0] : (std::max)(gains[0], gains[1]);
}

void AudioSystem::ReleaseVoiceSpatial(AudioVoice& voice)
{
    if (voice.spatialSource != 0)
        spatial.ReleaseSource(voice.spatialSource);
    voice.spatialSource = 0;
}

void AudioSystem::SetListener(const AudioListener& newListener)
{
    if (!mutex)
    {
        listener = newListener;
        return;
    }

    SDL_LockMutex(mutex);
    listener = newListener;
    SDL_UnlockMutex(mutex);
}

void AudioSystem::SetPaused(bool pause)
{
    if (!mutex)
    {
        paused = pause;
        return;
    }
    SDL_LockMutex(mutex);
    paused = pause;
    SDL_UnlockMutex(mutex);
}

void AudioSystem::StopAll()
{
    if (!mutex)
        return;
    SDL_LockMutex(mutex);
    for (AudioVoice& voice : voices)
        ReleaseVoiceSpatial(voice);
    voices.clear();
    musicVoice = 0;
    SDL_UnlockMutex(mutex);
}

size_t AudioSystem::GetVoiceCount() const
{
    if (!mutex)
        return 0;
    SDL_LockMutex(mutex);
    const size_t count = static_cast<size_t>(std::count_if(voices.begin(), voices.end(), [](const AudioVoice& voice)
        { return voice.playing; }));
    SDL_UnlockMutex(mutex);
    return count;
}

void AudioSystem::SetMasterVolume(float volume)
{
    if (mutex)
        SDL_LockMutex(mutex);
    masterVolume = (std::max)(volume, 0.0f);
    if (mutex)
        SDL_UnlockMutex(mutex);
}

void AudioSystem::SetBusVolume(AudioBus bus, float volume)
{
    if (bus >= AudioBus::Count)
        return;
    if (mutex)
        SDL_LockMutex(mutex);
    busVolumes[static_cast<size_t>(bus)] = (std::max)(volume, 0.0f);
    if (mutex)
        SDL_UnlockMutex(mutex);
}

float AudioSystem::GetBusVolume(AudioBus bus) const
{
    return bus < AudioBus::Count ? busVolumes[static_cast<size_t>(bus)] : 0.0f;
}

AudioVoiceId AudioSystem::AddVoice(AudioVoice voice)
{
    const AudioVoiceId id = nextVoiceId++;
    if (nextVoiceId == 0)
        nextVoiceId = 1;
    voice.id = id;
    voice.playing = true;
    if (!voice.isStream && voice.clip && voice.clip->streamed)
    {
        for (std::vector<float>& block : voice.blocks)
            block.resize(static_cast<size_t>(kQoaFrameLength) * static_cast<size_t>(voice.clip->channels));
    }

    SDL_LockMutex(mutex);
    CleanupVoices();
    // Judged at full volume: a voice fading in shouldn't count as silent.
    const float fadeGain = voice.fadeGain;
    voice.fadeGain = (std::max)(voice.fadeGain, voice.fadeTarget);
    float gains[2] = {};
    ComputeVoiceGains(voice, gains);
    voice.fadeGain = fadeGain;
    voice.loudness = VoiceLoudness(voice, gains);
    bool added = true;
    if (voices.size() < kMaxVoices)
    {
        voices.push_back(std::move(voice));
    }
    else
    {
        // Never replace a looping voice (ambience, music would never come back).
        AudioVoice* quietest = nullptr;
        for (AudioVoice& existing : voices)
        {
            if (!existing.loop && !existing.alwaysPlay && (!quietest || existing.loudness < quietest->loudness))
                quietest = &existing;
        }
        added = quietest && (voice.alwaysPlay || quietest->loudness < voice.loudness);
        if (added)
        {
            ReleaseVoiceSpatial(*quietest);
            *quietest = std::move(voice);
        }
    }
    if (!added)
        ReleaseVoiceSpatial(voice);
    SDL_UnlockMutex(mutex);
    if (!added)
        EngineLogf("Audio voice limit (%zu) reached; sound skipped.", kMaxVoices);
    return added ? id : 0;
}

bool AudioSystem::LoadClip(const char* soundFile)
{
    return GetOrLoadClip(soundFile) != nullptr;
}

AudioVoiceId AudioSystem::Play2D(const char* soundFile, float volume, float pitch, bool loop, AudioBus bus)
{
    if (!stream || !mutex)
        return 0;
    const AudioClip* clip = GetOrLoadClip(soundFile);
    if (!clip)
        return 0;

    AudioVoice voice = {};
    voice.clip = clip;
    voice.volume = volume;
    voice.pitch = pitch;
    voice.loop = loop;
    voice.bus = bus;
    voice.ignoresPause = bus == AudioBus::Ui;
    ApplySoundClass(voice, clip->soundClass, nullptr);
    return AddVoice(std::move(voice));
}

AudioVoiceId AudioSystem::Play3D(const Vector3& location, float attenuation, const char* soundFile, float volume, float pitch,
    bool loop, AudioBus bus, const SpatialSourceOptions& spatialOptions)
{
    if (!stream || !mutex)
        return 0;
    const AudioClip* clip = GetOrLoadClip(soundFile);
    if (!clip)
        return 0;

    AudioVoice voice = {};
    voice.clip = clip;
    voice.volume = volume;
    voice.pitch = pitch;
    voice.loop = loop;
    voice.spatial = true;
    voice.attenuation = attenuation;
    voice.position = location;
    voice.bus = bus;
    voice.ignoresPause = bus == AudioBus::Ui;
    SpatialSourceOptions options = spatialOptions;
    ApplySoundClass(voice, clip->soundClass, &options);
    voice.spatialSource = spatial.AcquireSource(options);
    return AddVoice(std::move(voice));
}

AudioVoiceId AudioSystem::PlayStream(const AudioStreamDesc& desc)
{
    if (!stream || !mutex || desc.channels < 1 || desc.channels > 2 || desc.sampleRate <= 0)
        return 0;

    AudioVoice voice = {};
    voice.isStream = true;
    voice.loop = true; // never evicted for a louder one-shot
    voice.volume = desc.volume;
    voice.bus = desc.bus;
    voice.spatial = desc.spatial;
    voice.position = desc.position;
    voice.attenuation = desc.attenuation;
    SpatialSourceOptions options = desc.spatialOptions;
    if (!desc.soundClass.empty())
        ApplySoundClass(voice, FindOrLoadSoundClass(desc.soundClass), &options);
    if (desc.spatial)
        voice.spatialSource = spatial.AcquireSource(options);

    AudioPcmQueue& pcm = voice.pcm;
    const auto toFrames = [&](float seconds)
    { return static_cast<uint64_t>((std::max)(seconds, 0.0f) * static_cast<float>(desc.sampleRate)); };
    pcm.channels = desc.channels;
    pcm.sampleRate = desc.sampleRate;
    pcm.ringFrames = (std::max)(toFrames(desc.bufferSeconds), uint64_t(256));
    pcm.prebufferFrames = (std::min)(toFrames(desc.prebufferSeconds), pcm.ringFrames / 2);
    pcm.maxLatencyFrames = (std::clamp)(toFrames(desc.maxLatencySeconds), pcm.prebufferFrames + 2, pcm.ringFrames);
    pcm.ring.assign(static_cast<size_t>(pcm.ringFrames) * static_cast<size_t>(desc.channels), 0.0f);
    return AddVoice(std::move(voice));
}

namespace
{
    float SampleToFloat(int16_t sample)
    {
        return static_cast<float>(sample) * (1.0f / 32768.0f);
    }
    float SampleToFloat(float sample)
    {
        return sample;
    }
}

template<typename T>
int AudioSystem::QueueStream(AudioVoiceId id, const T* samples, int frameCount)
{
    if (!mutex || !samples || frameCount <= 0)
        return 0;

    SDL_LockMutex(mutex);
    AudioVoice* voice = FindVoice(id);
    if (!voice || !voice->isStream || !voice->playing)
    {
        SDL_UnlockMutex(mutex);
        return 0;
    }

    AudioPcmQueue& pcm = voice->pcm;
    const uint64_t count = (std::min)(static_cast<uint64_t>(frameCount), pcm.ringFrames);
    const size_t channels = static_cast<size_t>(pcm.channels);
    samples += static_cast<size_t>(static_cast<uint64_t>(frameCount) - count) * channels;
    // Full ring: the oldest audio makes room, the reader skips past it.
    if (pcm.writeFrame + count > pcm.ringFrames)
    {
        const double oldestKept = static_cast<double>(pcm.writeFrame + count - pcm.ringFrames);
        pcm.readFrame = (std::max)(pcm.readFrame, oldestKept);
    }

    for (uint64_t i = 0; i < count; ++i)
    {
        float* out = &pcm.ring[static_cast<size_t>((pcm.writeFrame + i) % pcm.ringFrames) * channels];
        for (size_t c = 0; c < channels; ++c)
            out[c] = SampleToFloat(samples[static_cast<size_t>(i) * channels + c]);
    }
    pcm.writeFrame += count;
    SDL_UnlockMutex(mutex);
    return static_cast<int>(count);
}

int AudioSystem::QueueStreamSamples(AudioVoiceId id, const int16_t* samples, int frameCount)
{
    return QueueStream(id, samples, frameCount);
}

int AudioSystem::QueueStreamSamples(AudioVoiceId id, const float* samples, int frameCount)
{
    return QueueStream(id, samples, frameCount);
}

int AudioSystem::GetStreamQueuedFrames(AudioVoiceId id) const
{
    if (!mutex)
        return 0;
    SDL_LockMutex(mutex);
    const AudioVoice* voice = FindVoice(id);
    int queued = 0;
    if (voice && voice->isStream)
    {
        const double available = static_cast<double>(voice->pcm.writeFrame) - voice->pcm.readFrame;
        queued = static_cast<int>((std::max)(available, 0.0));
    }
    SDL_UnlockMutex(mutex);
    return queued;
}

AudioVoiceId AudioSystem::PlayUi(const char* soundFile, float volume)
{
    return Play2D(soundFile, volume, 1.0f, false, AudioBus::Ui);
}

AudioVoiceId AudioSystem::PlayMusic(const char* soundFile, float volume, bool loop, float fadeSeconds)
{
    if (!stream || !mutex)
        return 0;
    const AudioClip* clip = GetOrLoadClip(soundFile, true);
    if (!clip)
        return 0;

    AudioVoice voice = {};
    voice.clip = clip;
    voice.volume = volume;
    voice.loop = loop;
    voice.bus = AudioBus::Music;
    voice.ignoresPause = true;
    ApplySoundClass(voice, clip->soundClass, nullptr);
    if (fadeSeconds > 0.0f)
    {
        voice.fadeGain = 0.0f;
        voice.fadeRate = 1.0f / fadeSeconds;
    }
    // The current track keeps playing if the new one isn't admitted.
    const AudioVoiceId id = AddVoice(std::move(voice));
    if (id == 0)
        return 0;
    StopMusic(fadeSeconds);
    SDL_LockMutex(mutex);
    musicVoice = id;
    SDL_UnlockMutex(mutex);
    return id;
}

void AudioSystem::StopMusic(float fadeSeconds)
{
    if (!mutex)
        return;
    SDL_LockMutex(mutex);
    const AudioVoiceId id = musicVoice;
    musicVoice = 0;
    SDL_UnlockMutex(mutex);
    if (id != 0)
        StopVoice(id, fadeSeconds);
}

void AudioSystem::StopVoice(AudioVoiceId id, float fadeSeconds)
{
    if (!mutex)
        return;

    SDL_LockMutex(mutex);
    if (AudioVoice* voice = FindVoice(id))
    {
        if (fadeSeconds <= 0.0f || voice->fadeGain <= 0.0f)
        {
            voice->playing = false;
        }
        else
        {
            voice->fadeTarget = 0.0f;
            voice->fadeRate = voice->fadeGain / fadeSeconds;
            voice->stopAfterFade = true;
        }
    }
    SDL_UnlockMutex(mutex);
}

void AudioSystem::FadeVoice(AudioVoiceId id, float gain, float seconds)
{
    if (!mutex)
        return;

    SDL_LockMutex(mutex);
    if (AudioVoice* voice = FindVoice(id))
    {
        voice->fadeTarget = (std::max)(gain, 0.0f);
        voice->stopAfterFade = false;
        if (seconds <= 0.0f)
            voice->fadeGain = voice->fadeTarget;
        else
            voice->fadeRate = std::fabs(voice->fadeTarget - voice->fadeGain) / seconds;
    }
    SDL_UnlockMutex(mutex);
}

bool AudioSystem::IsVoicePlaying(AudioVoiceId id) const
{
    if (!mutex)
        return false;

    SDL_LockMutex(mutex);
    const AudioVoice* voice = FindVoice(id);
    const bool isPlaying = voice ? voice->playing : false;
    SDL_UnlockMutex(mutex);
    return isPlaying;
}

void AudioSystem::UpdateVoice3D(AudioVoiceId id, const Vector3& location, float attenuation)
{
    if (!mutex)
        return;

    SDL_LockMutex(mutex);
    AudioVoice* voice = FindVoice(id);
    if (voice)
    {
        voice->position = location;
        voice->attenuation = attenuation;
        voice->spatial = true;
    }
    SDL_UnlockMutex(mutex);
}

void AudioSystem::SetVoicePitch(AudioVoiceId id, float pitch)
{
    if (!mutex)
        return;

    SDL_LockMutex(mutex);
    AudioVoice* voice = FindVoice(id);
    if (voice)
        voice->pitch = pitch;
    SDL_UnlockMutex(mutex);
}

void AudioSystem::SetVoiceVolume(AudioVoiceId id, float volume)
{
    if (!mutex)
        return;

    SDL_LockMutex(mutex);
    AudioVoice* voice = FindVoice(id);
    if (voice)
        voice->volume = volume;
    SDL_UnlockMutex(mutex);
}

// SDL's audio thread.
void AudioSystem::SDLAudioCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int totalAmount)
{
    (void)totalAmount;
    AudioSystem* self = static_cast<AudioSystem*>(userdata);
    if (!self || additionalAmount <= 0)
        return;

    const int frameBytes = static_cast<int>(sizeof(float)) * 2;
    int framesNeeded = (additionalAmount + frameBytes - 1) / frameBytes;
    std::vector<float>& block = self->mixBuffer; // only touched on this thread
    while (framesNeeded > 0)
    {
        if (self->mixBufferRead >= kBlockFrames)
        {
            std::fill(block.begin(), block.end(), 0.0f);
            SDL_LockMutex(self->mutex);
            self->MixAudio(block.data(), kBlockFrames);
            SDL_UnlockMutex(self->mutex);
            self->mixBufferRead = 0;
        }
        const int count = (std::min)(framesNeeded, kBlockFrames - self->mixBufferRead);
        SDL_PutAudioStreamData(stream, block.data() + static_cast<size_t>(self->mixBufferRead) * 2, count * frameBytes);
        self->mixBufferRead += count;
        framesNeeded -= count;
    }
}

void AudioSystem::ComputeVoiceGains(const AudioVoice& voice, float outGains[2]) const
{
    const float bus = voice.bus < AudioBus::Count ? busVolumes[static_cast<size_t>(voice.bus)] : 1.0f;
    const SoundClassProperties* soundClass = VoiceClass(voice);
    const float classVolume = soundClass ? soundClass->volume : 1.0f;
    const float base = (std::max)(voice.volume, 0.0f) * voice.fadeGain * masterVolume * bus * classVolume;
    outGains[0] = base;
    outGains[1] = base;
    if (!voice.spatial)
        return;

    const float distanceGain = ComputeDistanceGain(Vector3Length(voice.position - listener.position), EffectiveAttenuation(voice));
    if (UsesSpatializer(voice))
    {
        outGains[0] = base * distanceGain;
        return;
    }
    const float pan = ComputeStereoPan(listener, voice.position);
    outGains[0] *= distanceGain * (pan <= 0.0f ? 1.0f : 1.0f - pan);
    outGains[1] *= distanceGain * (pan >= 0.0f ? 1.0f : 1.0f + pan);
}

// Streamed clips decode QOA frames into two slots, so crossing a frame boundary doesn't decode twice.
bool AudioSystem::ReadFrame(AudioVoice& voice, int frame, float& left, float& right)
{
    const AudioClip& clip = *voice.clip;
    const float* samples = nullptr;
    if (!clip.streamed)
    {
        samples = clip.samples.data() + static_cast<size_t>(frame) * static_cast<size_t>(clip.channels);
    }
    else
    {
        const uint32_t block = static_cast<uint32_t>(frame) / kQoaFrameLength;
        const uint32_t offset = static_cast<uint32_t>(frame) % kQoaFrameLength;
        int slot = voice.blockIndex[0] == block ? 0 : voice.blockIndex[1] == block ? 1
                                                                                   : -1;
        if (slot < 0)
        {
            slot = 1 - voice.nextBlockSlot;
            voice.blockFrames[slot] = DecodeQoaFrame(clip.encoded, static_cast<uint32_t>(clip.channels), block, voice.blocks[slot].data());
            voice.blockIndex[slot] = voice.blockFrames[slot] > 0 ? block : UINT32_MAX;
        }
        voice.nextBlockSlot = slot;
        if (offset >= voice.blockFrames[slot])
            return false;
        samples = voice.blocks[slot].data() + static_cast<size_t>(offset) * static_cast<size_t>(clip.channels);
    }
    left = samples[0];
    right = clip.channels > 1 ? samples[1] : left;
    return true;
}

double AudioSystem::GetVoiceStep(const AudioVoice& voice) const
{
    const int rate = voice.isStream ? voice.pcm.sampleRate : voice.clip->sampleRate;
    const SoundClassProperties* soundClass = VoiceClass(voice);
    float pitch = voice.pitch * (soundClass ? soundClass->pitch : 1.0f);
    if (!std::isfinite(pitch))
        pitch = 1.0f;
    return (std::max)(pitch, 0.01f) * static_cast<double>(rate) / deviceSpec.freq;
}

// Consumes stream audio without mixing it (inaudible or culled), so it stays in sync.
void AudioSystem::AdvanceStream(AudioVoice& voice, double frames)
{
    AudioPcmQueue& pcm = voice.pcm;
    const double end = static_cast<double>(pcm.writeFrame);
    if (pcm.buffering)
    {
        if (end - pcm.readFrame < static_cast<double>(pcm.prebufferFrames) + 2.0)
            return;
        pcm.buffering = false;
    }
    pcm.readFrame += frames;
    if (pcm.readFrame + 1.0 >= end)
    {
        pcm.readFrame = (std::min)(pcm.readFrame, end);
        pcm.buffering = true;
    }
}

template<typename Sink>
void AudioSystem::RenderStream(AudioVoice& voice, int frameCount, Sink&& sink)
{
    AudioPcmQueue& pcm = voice.pcm;
    const double end = static_cast<double>(pcm.writeFrame);
    if (pcm.buffering && end - pcm.readFrame >= static_cast<double>(pcm.prebufferFrames) + 2.0)
        pcm.buffering = false;
    // Too far behind the writer (clock drift, a stall): jump forward so the delay never keeps growing.
    if (end - pcm.readFrame > static_cast<double>(pcm.maxLatencyFrames))
        pcm.readFrame = end - static_cast<double>(pcm.prebufferFrames);
    if (pcm.buffering)
        return;

    const double step = GetVoiceStep(voice);
    const size_t channels = static_cast<size_t>(pcm.channels);
    for (int frame = 0; frame < frameCount; ++frame)
    {
        if (pcm.readFrame + 1.0 >= end)
        {
            pcm.buffering = true; // starved: silence until the prebuffer is back
            break;
        }
        const uint64_t index = static_cast<uint64_t>(pcm.readFrame);
        const float* a = &pcm.ring[static_cast<size_t>(index % pcm.ringFrames) * channels];
        const float* b = &pcm.ring[static_cast<size_t>((index + 1) % pcm.ringFrames) * channels];
        const float t = static_cast<float>(pcm.readFrame - static_cast<double>(index));
        float left = a[0] + (b[0] - a[0]) * t;
        float right = channels > 1 ? a[1] + (b[1] - a[1]) * t : left;
        ApplyLowPass(voice, left, right);
        sink(frame, left, right);
        pcm.readFrame += step;
    }
}

void AudioSystem::MixStreamVoice(AudioVoice& voice, const float targetGains[2], float* outSamples, int frameCount)
{
    const float startLeft = voice.gainApplied ? voice.appliedGain[0] : targetGains[0];
    const float startRight = voice.gainApplied ? voice.appliedGain[1] : targetGains[1];
    voice.appliedGain[0] = targetGains[0];
    voice.appliedGain[1] = targetGains[1];
    voice.gainApplied = true;
    const float inverseCount = 1.0f / static_cast<float>(frameCount);
    RenderStream(voice, frameCount, [&](int frame, float left, float right)
        {
        const float ramp = static_cast<float>(frame + 1) * inverseCount;
        outSamples[static_cast<size_t>(frame) * 2 + 0] += left * (startLeft + (targetGains[0] - startLeft) * ramp);
        outSamples[static_cast<size_t>(frame) * 2 + 1] += right * (startRight + (targetGains[1] - startRight) * ramp); });
}

void AudioSystem::AdvanceVoice(AudioVoice& voice, double frames, float seconds)
{
    (void)seconds;
    if (voice.isStream)
    {
        AdvanceStream(voice, frames);
        return;
    }
    voice.samplePosition += frames;
    const double length = static_cast<double>(voice.clip->frameCount);
    if (voice.samplePosition >= length)
    {
        if (voice.loop)
            voice.samplePosition = std::fmod(voice.samplePosition, length);
        else
            voice.playing = false;
    }
}

template<typename Sink>
void AudioSystem::RenderClip(AudioVoice& voice, int frameCount, Sink&& sink)
{
    const AudioClip& clip = *voice.clip;
    const double step = GetVoiceStep(voice);
    const double length = static_cast<double>(clip.frameCount);
    for (int frame = 0; frame < frameCount; ++frame)
    {
        // Checked as a double: a high pitch can step far past the clip, beyond int range.
        if (!(voice.samplePosition < length))
        {
            if (!voice.loop || !std::isfinite(voice.samplePosition))
            {
                voice.playing = false;
                break;
            }
            voice.samplePosition = std::fmod(voice.samplePosition, length);
        }
        const int index = static_cast<int>(voice.samplePosition);
        int next = index + 1;
        if (next >= clip.frameCount)
            next = voice.loop ? 0 : index;

        float l0 = 0.0f, r0 = 0.0f, l1 = 0.0f, r1 = 0.0f;
        if (!ReadFrame(voice, index, l0, r0) || !ReadFrame(voice, next, l1, r1))
        {
            voice.playing = false;
            break;
        }
        const float t = static_cast<float>(voice.samplePosition - index);
        float left = l0 + (l1 - l0) * t;
        float right = r0 + (r1 - r0) * t;
        ApplyLowPass(voice, left, right);
        sink(frame, left, right);
        voice.samplePosition += step;
    }
}

void AudioSystem::MixVoice(AudioVoice& voice, const float targetGains[2], float* outSamples, int frameCount)
{
    // Gains ramp across the buffer, otherwise moving sounds and volume changes click.
    const float startLeft = voice.gainApplied ? voice.appliedGain[0] : targetGains[0];
    const float startRight = voice.gainApplied ? voice.appliedGain[1] : targetGains[1];
    const float inverseCount = 1.0f / static_cast<float>(frameCount);
    RenderClip(voice, frameCount, [&](int frame, float left, float right)
        {
        const float ramp = static_cast<float>(frame + 1) * inverseCount;
        outSamples[static_cast<size_t>(frame) * 2 + 0] += left * (startLeft + (targetGains[0] - startLeft) * ramp);
        outSamples[static_cast<size_t>(frame) * 2 + 1] += right * (startRight + (targetGains[1] - startRight) * ramp); });
    voice.appliedGain[0] = targetGains[0];
    voice.appliedGain[1] = targetGains[1];
    voice.gainApplied = true;
}

void AudioSystem::MixSpatialVoice(AudioVoice& voice, const float targetGains[2], float* outSamples, int frameCount)
{
    float* mono = monoScratch.data();
    std::fill(mono, mono + frameCount, 0.0f);
    auto toMono = [mono](int frame, float left, float right)
    { mono[frame] = (left + right) * 0.5f; };
    if (voice.isStream)
        RenderStream(voice, frameCount, toMono);
    else
        RenderClip(voice, frameCount, toMono);

    const float direct[2] = { voice.gainApplied ? voice.appliedGain[0] : targetGains[0], targetGains[0] };
    const float dry[2] = { voice.gainApplied ? voice.appliedGain[1] : targetGains[1], targetGains[1] };
    spatial.Process(voice.spatialSource, mono, frameCount, direct, dry, voice.position, listener, outSamples);
    voice.appliedGain[0] = targetGains[0];
    voice.appliedGain[1] = targetGains[1];
    voice.gainApplied = true;
}

void AudioSystem::MixAudio(float* outSamples, int frameCount)
{
    KES_ZONE_FN(AUDIO);
    if (!outSamples || frameCount <= 0)
        return;

    const float seconds = static_cast<float>(frameCount) / static_cast<float>(deviceSpec.freq);
    mixOrder.clear();
    mixGains.resize(voices.size() * 2);

    for (size_t i = 0; i < voices.size(); ++i)
    {
        AudioVoice& voice = voices[i];
        if (!voice.playing || (!voice.isStream && (!voice.clip || voice.clip->frameCount <= 0)))
            continue;
        if (paused && !voice.ignoresPause)
            continue;

        if (voice.fadeGain != voice.fadeTarget)
        {
            const float change = voice.fadeRate * seconds;
            voice.fadeGain = voice.fadeGain < voice.fadeTarget ? (std::min)(voice.fadeGain + change, voice.fadeTarget)
                                                               : (std::max)(voice.fadeGain - change, voice.fadeTarget);
        }

        float* gains = &mixGains[i * 2];
        ComputeVoiceGains(voice, gains);
        voice.loudness = VoiceLoudness(voice, gains);
        const bool wasAudible = voice.gainApplied && VoiceLoudness(voice, voice.appliedGain) > kSilentGain;
        if (voice.loudness > kSilentGain || wasAudible) // a voice going silent still ramps down
            mixOrder.push_back(i);
        else
        {
            AdvanceVoice(voice, GetVoiceStep(voice) * frameCount, seconds);
            voice.gainApplied = false;
        }

        if (voice.stopAfterFade && voice.fadeGain <= 0.0f && !wasAudible)
            voice.playing = false;
    }

    if (mixOrder.size() > kMaxMixedVoices)
    {
        std::nth_element(mixOrder.begin(), mixOrder.begin() + kMaxMixedVoices, mixOrder.end(),
            [this](size_t a, size_t b)
            {
            if (voices[a].alwaysPlay != voices[b].alwaysPlay)
                return voices[a].alwaysPlay;
            return voices[a].loudness > voices[b].loudness; });
        for (size_t i = kMaxMixedVoices; i < mixOrder.size(); ++i)
        {
            AudioVoice& voice = voices[mixOrder[i]];
            AdvanceVoice(voice, GetVoiceStep(voice) * frameCount, seconds);
            voice.gainApplied = false;
        }
        mixOrder.resize(kMaxMixedVoices);
    }
    bool spatialWhilePaused = false;
    for (size_t index : mixOrder)
    {
        AudioVoice& voice = voices[index];
        if (UsesSpatializer(voice) && frameCount == spatial.GetFrameSize())
        {
            MixSpatialVoice(voice, &mixGains[index * 2], outSamples, frameCount);
            spatialWhilePaused = spatialWhilePaused || paused;
        }
        else if (voice.isStream)
            MixStreamVoice(voice, &mixGains[index * 2], outSamples, frameCount);
        else
            MixVoice(voice, &mixGains[index * 2], outSamples, frameCount);
        if (voice.stopAfterFade && voice.fadeGain <= 0.0f)
            voice.playing = false;
    }
    KES_ZONE_VALUE(AUDIO, static_cast<int64_t>(mixOrder.size()));
    if (spatial.IsActive() && (!paused || spatialWhilePaused))
        spatial.EndBlock(listener, outSamples, frameCount);

    const int sampleCount = frameCount * 2;
    for (int i = 0; i < sampleCount; ++i)
        outSamples[i] = ClampFloat(outSamples[i], -1.0f, 1.0f);
}

const AudioClip* AudioSystem::GetOrLoadClip(const char* soundFile, bool forceStream)
{
    KES_ZONE_FN(AUDIO);
    KES_ZONE_TEXTF(AUDIO, "%s", soundFile ? soundFile : "<null>");
    if (!soundFile || !soundFile[0])
        return nullptr;

    const std::string resolvedPath = ResolveAssetPath(soundFile);

    auto it = clipCache.find(resolvedPath);
    if (it != clipCache.end())
        return &it->second;

    SoundFileData sound = {};
    std::string error;
    if (!LoadSoundFile(resolvedPath.c_str(), sound, &error))
    {
        EngineLogf("LoadSoundFile failed for %s: %s", resolvedPath.c_str(), error.c_str());
        return nullptr;
    }

    if (sound.channels == 0 || sound.channels > 2 || sound.sampleRate == 0)
    {
        EngineLogf("Invalid sound format for %s", resolvedPath.c_str());
        return nullptr;
    }

    AudioClip clip = {};
    if (!sound.soundClass.empty())
        clip.soundClass = FindOrLoadSoundClass(sound.soundClass);
    const float seconds = static_cast<float>(sound.frameCount) / static_cast<float>(sound.sampleRate);
    if (sound.encoding == SoundEncoding::Qoa && (forceStream || seconds >= kStreamMinSeconds))
    {
        clip.streamed = true;
        clip.channels = static_cast<int>(sound.channels);
        clip.sampleRate = static_cast<int>(sound.sampleRate);
        clip.frameCount = static_cast<int>(sound.frameCount);
        clip.encoded = std::move(sound.encoded);
        auto inserted = clipCache.emplace(resolvedPath, std::move(clip));
        EngineLogf("Loaded audio clip: %s (%.1f s, %u channels, streamed, %zu KB).", resolvedPath.c_str(), seconds, sound.channels,
            inserted.first->second.encoded.size() / 1024);
        return &inserted.first->second;
    }

    if (!DecodeSoundSamples(sound, &error))
    {
        EngineLogf("Decoding %s failed: %s", resolvedPath.c_str(), error.c_str());
        return nullptr;
    }

    SDL_AudioSpec srcSpec = {};
    srcSpec.format = SDL_AUDIO_F32;
    srcSpec.channels = static_cast<int>(sound.channels);
    srcSpec.freq = static_cast<int>(sound.sampleRate);

    const bool needsConversion =
        srcSpec.format != deviceSpec.format ||
        srcSpec.channels != deviceSpec.channels ||
        srcSpec.freq != deviceSpec.freq;

    if (needsConversion)
    {
        Uint8* convertedData = nullptr;
        int convertedLen = 0;
        const int srcLen = static_cast<int>(sound.samples.size() * sizeof(float));

        if (!SDL_ConvertAudioSamples(&srcSpec, reinterpret_cast<const Uint8*>(sound.samples.data()), srcLen,
                &deviceSpec, &convertedData, &convertedLen))
        {
            EngineLogf("SDL_ConvertAudioSamples failed for %s: %s", resolvedPath.c_str(), SDL_GetError());
            return nullptr;
        }

        const int floatCount = convertedLen / (int)sizeof(float);
        clip.samples.resize(static_cast<size_t>(floatCount));
        std::memcpy(clip.samples.data(), convertedData, static_cast<size_t>(convertedLen));
        SDL_free(convertedData);
    }
    else
    {
        clip.samples = std::move(sound.samples);
    }

    clip.channels = deviceSpec.channels;
    clip.sampleRate = deviceSpec.freq;
    clip.frameCount = clip.channels > 0 ? static_cast<int>(clip.samples.size() / static_cast<size_t>(clip.channels)) : 0;

    auto inserted = clipCache.emplace(resolvedPath, std::move(clip));
    EngineLogf("Loaded audio clip: %s (%d frames, %d channels).", resolvedPath.c_str(), inserted.first->second.frameCount, inserted.first->second.channels);
    return &inserted.first->second;
}

AudioVoice* AudioSystem::FindVoice(AudioVoiceId id)
{
    for (AudioVoice& voice : voices)
    {
        if (voice.id == id)
            return &voice;
    }
    return nullptr;
}

const AudioVoice* AudioSystem::FindVoice(AudioVoiceId id) const
{
    for (const AudioVoice& voice : voices)
    {
        if (voice.id == id)
            return &voice;
    }
    return nullptr;
}

void AudioSystem::CleanupVoices()
{
    for (AudioVoice& voice : voices)
    {
        if (!voice.playing)
            ReleaseVoiceSpatial(voice);
    }
    voices.erase(
        std::remove_if(
            voices.begin(),
            voices.end(),
            [](const AudioVoice& voice)
            {
                return !voice.playing;
            }),
        voices.end());
}

int AudioSystem::FindSoundClass(const char* soundClassFile) const
{
    if (!soundClassFile || !soundClassFile[0])
        return -1;
    const std::string resolvedPath = ResolveAssetPath(soundClassFile);
    for (size_t i = 0; i < soundClasses.size(); ++i)
    {
        if (soundClasses[i].path == resolvedPath)
            return static_cast<int>(i);
    }
    return -1;
}

// Game thread only; the audio thread only reads the slots, under the mutex.
int AudioSystem::FindOrLoadSoundClass(const std::string& soundClassFile, int depth)
{
    if (soundClassFile.empty())
        return -1;
    const int existing = FindSoundClass(soundClassFile.c_str());
    if (existing >= 0)
        return existing;
    if (depth > kMaxSoundClassDepth)
    {
        EngineLogf("Sound class %s: parent chain too deep or circular.", soundClassFile.c_str());
        return -1;
    }

    SoundClassSlot slot;
    slot.path = ResolveAssetPath(soundClassFile.c_str());
    std::string error;
    if (!LoadSoundClassFile(slot.path.c_str(), slot.data, &error))
    {
        EngineLogf("LoadSoundClassFile failed for %s: %s", slot.path.c_str(), error.c_str());
        return -1;
    }
    slot.parent = FindOrLoadSoundClass(slot.data.parent, depth + 1);

    MutexLock lock(mutex);
    // A circular chain may have added this class while loading its parents.
    const int added = FindSoundClass(soundClassFile.c_str());
    if (added >= 0)
        return added;
    soundClasses.push_back(std::move(slot));
    ResolveSoundClasses();
    return static_cast<int>(soundClasses.size() - 1);
}

void AudioSystem::ResolveSoundClasses()
{
    const float rate = deviceSpec.freq > 0 ? static_cast<float>(deviceSpec.freq) : 48000.0f;
    std::vector<int> order;
    for (size_t i = 0; i < soundClasses.size(); ++i)
    {
        order.clear();
        for (int at = static_cast<int>(i); at >= 0 && order.size() <= soundClasses.size(); at = soundClasses[static_cast<size_t>(at)].parent)
            order.push_back(at);
        SoundClassProperties props;
        for (auto it = order.rbegin(); it != order.rend(); ++it)
        {
            const SoundClassSlot& link = soundClasses[static_cast<size_t>(*it)];
            props = CombineSoundClass(props, link.data);
            props.volume *= link.volumeScale;
            props.pitch *= link.pitchScale;
        }
        props.pitch = std::clamp(props.pitch, kSoundClassMinPitch, kSoundClassMaxPitch);
        props.distanceScale = std::clamp(props.distanceScale, kSoundClassMinDistanceScale, kSoundClassMaxDistanceScale);
        SoundClassSlot& slot = soundClasses[i];
        slot.resolved = props;
        slot.lowPassAlpha = props.lowPassFrequency >= kSoundClassNoLowPass
            ? 1.0f
            : 1.0f - std::exp(-2.0f * 3.14159265f * props.lowPassFrequency / rate);
    }
}

void AudioSystem::ApplySoundClass(AudioVoice& voice, int soundClass, SpatialSourceOptions* spatialOptions) const
{
    if (soundClass < 0 || static_cast<size_t>(soundClass) >= soundClasses.size())
        return;
    const SoundClassProperties& props = soundClasses[static_cast<size_t>(soundClass)].resolved;
    voice.soundClass = soundClass;
    if (props.overrideBus)
        voice.bus = props.bus;
    voice.ignoresPause = voice.ignoresPause || props.playWhilePaused || voice.bus == AudioBus::Ui;
    voice.alwaysPlay = props.alwaysPlay;
    if (spatialOptions)
    {
        spatialOptions->occlusion = spatialOptions->occlusion && props.occlusion;
        spatialOptions->reflections = spatialOptions->reflections && props.reflections;
    }
}

const SoundClassProperties* AudioSystem::VoiceClass(const AudioVoice& voice) const
{
    if (voice.soundClass < 0 || static_cast<size_t>(voice.soundClass) >= soundClasses.size())
        return nullptr;
    return &soundClasses[static_cast<size_t>(voice.soundClass)].resolved;
}

float AudioSystem::EffectiveAttenuation(const AudioVoice& voice) const
{
    const SoundClassProperties* soundClass = VoiceClass(voice);
    return soundClass ? voice.attenuation / soundClass->distanceScale : voice.attenuation;
}

void AudioSystem::ApplyLowPass(AudioVoice& voice, float& left, float& right) const
{
    if (voice.soundClass < 0)
        return;
    const float alpha = soundClasses[static_cast<size_t>(voice.soundClass)].lowPassAlpha;
    if (alpha >= 1.0f)
        return;
    voice.lowPassState[0] += alpha * (left - voice.lowPassState[0]);
    voice.lowPassState[1] += alpha * (right - voice.lowPassState[1]);
    left = voice.lowPassState[0];
    right = voice.lowPassState[1];
}

bool AudioSystem::LoadSoundClass(const char* soundClassFile)
{
    return soundClassFile && FindOrLoadSoundClass(soundClassFile) >= 0;
}

bool AudioSystem::SetSoundClassVolume(const char* soundClassFile, float volume)
{
    if (!soundClassFile || FindOrLoadSoundClass(soundClassFile) < 0)
        return false;
    MutexLock lock(mutex);
    soundClasses[static_cast<size_t>(FindSoundClass(soundClassFile))].volumeScale = (std::max)(volume, 0.0f);
    ResolveSoundClasses();
    return true;
}

bool AudioSystem::SetSoundClassPitch(const char* soundClassFile, float pitch)
{
    if (!soundClassFile || FindOrLoadSoundClass(soundClassFile) < 0)
        return false;
    MutexLock lock(mutex);
    soundClasses[static_cast<size_t>(FindSoundClass(soundClassFile))].pitchScale = (std::max)(pitch, 0.01f);
    ResolveSoundClasses();
    return true;
}

float AudioSystem::GetSoundClassVolume(const char* soundClassFile) const
{
    const int index = FindSoundClass(soundClassFile);
    return index >= 0 ? soundClasses[static_cast<size_t>(index)].volumeScale : 1.0f;
}

float AudioSystem::GetSoundClassPitch(const char* soundClassFile) const
{
    const int index = FindSoundClass(soundClassFile);
    return index >= 0 ? soundClasses[static_cast<size_t>(index)].pitchScale : 1.0f;
}

const SoundClassProperties* AudioSystem::GetSoundClassProperties(const char* soundClassFile) const
{
    const int index = FindSoundClass(soundClassFile);
    return index >= 0 ? &soundClasses[static_cast<size_t>(index)].resolved : nullptr;
}
