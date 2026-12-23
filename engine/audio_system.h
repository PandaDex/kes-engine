#pragma once
#include <SDL3/SDL.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "engine_types.h"
#include "sound_class.h"
#include "spatial_audio.h"

using AudioVoiceId = uint32_t;

struct AudioListener
{
    Vector3 position = {};
    Vector3 forward = { 0.0f, 0.0f, 1.0f };
    Vector3 up = { 0.0f, 1.0f, 0.0f };
};

float ComputeStereoPan(const AudioListener& listener, const Vector3& soundPosition);
float ComputeDistanceGain(float distance, float attenuation);

struct AudioClip
{
    int channels = 0;
    int frameCount = 0;
    int sampleRate = 0;
    std::vector<float> samples;
    std::vector<uint8_t> encoded;
    bool streamed = false;
    int soundClass = -1;
};

// Plays silence while starved and waits for `prebufferSeconds` before (re)starting.
struct AudioStreamDesc
{
    int sampleRate = 48000;
    int channels = 1;
    float bufferSeconds = 1.0f; // ring capacity; the oldest audio is dropped beyond it
    float prebufferSeconds = 0.06f;
    float maxLatencySeconds = 0.3f; // more queued than this skips ahead to catch up
    float volume = 1.0f;
    AudioBus bus = AudioBus::Voice;
    bool spatial = false;
    Vector3 position = {};
    float attenuation = 1.0f;
    SpatialSourceOptions spatialOptions = { true, false };
    std::string soundClass;
};

struct AudioPcmQueue
{
    int channels = 0;
    int sampleRate = 0;
    std::vector<float> ring;
    uint64_t ringFrames = 0;
    uint64_t writeFrame = 0;
    double readFrame = 0.0;
    uint64_t prebufferFrames = 0;
    uint64_t maxLatencyFrames = 0;
    bool buffering = true;
};

struct AudioVoice
{
    AudioVoiceId id = 0;
    const AudioClip* clip = nullptr;
    double samplePosition = 0.0;
    float volume = 1.0f;
    float pitch = 1.0f;
    bool spatial = false;
    bool loop = false;
    bool ignoresPause = false;
    float attenuation = 1.0f;
    Vector3 position = {};
    bool playing = false;
    AudioBus bus = AudioBus::Effects;
    int soundClass = -1;
    bool alwaysPlay = false;
    float lowPassState[2] = {};

    float fadeGain = 1.0f;
    float fadeTarget = 1.0f;
    float fadeRate = 0.0f;
    bool stopAfterFade = false;

    float appliedGain[2] = {};
    bool gainApplied = false;
    float loudness = 0.0f;

    std::vector<float> blocks[2];
    uint32_t blockIndex[2] = { UINT32_MAX, UINT32_MAX };
    uint32_t blockFrames[2] = {};
    int nextBlockSlot = 0;

    bool isStream = false;
    AudioPcmQueue pcm;

    SpatialSourceId spatialSource = 0;
};

class AudioSystem
{
public:
    bool Init();
    void Shutdown();
    void Update(float dt);

    void SetListener(const AudioListener& newListener);
    const AudioListener& GetListener() const { return listener; }

    bool LoadClip(const char* soundFile);
    AudioVoiceId Play2D(const char* soundFile, float volume = 1.0f, float pitch = 1.0f, bool loop = false,
        AudioBus bus = AudioBus::Effects);
    AudioVoiceId Play3D(const Vector3& location, float attenuation, const char* soundFile, float volume = 1.0f,
        float pitch = 1.0f, bool loop = false, AudioBus bus = AudioBus::Effects, const SpatialSourceOptions& spatialOptions = {});
    AudioVoiceId PlayUi(const char* soundFile, float volume = 1.0f);
    AudioVoiceId PlayMusic(const char* soundFile, float volume = 1.0f, bool loop = true, float fadeSeconds = 1.0f);
    void StopMusic(float fadeSeconds = 1.0f);
    AudioVoiceId GetMusicVoice() const { return musicVoice; }

    AudioVoiceId PlayStream(const AudioStreamDesc& desc);
    int QueueStreamSamples(AudioVoiceId id, const int16_t* samples, int frameCount);
    int QueueStreamSamples(AudioVoiceId id, const float* samples, int frameCount);
    int GetStreamQueuedFrames(AudioVoiceId id) const;

    void StopVoice(AudioVoiceId id, float fadeSeconds = 0.0f);
    bool IsVoicePlaying(AudioVoiceId id) const;
    void UpdateVoice3D(AudioVoiceId id, const Vector3& location, float attenuation);
    void SetVoicePitch(AudioVoiceId id, float pitch);
    void SetVoiceVolume(AudioVoiceId id, float volume);
    void FadeVoice(AudioVoiceId id, float gain, float seconds);

    void SetMasterVolume(float volume);
    float GetMasterVolume() const { return masterVolume; }
    void SetBusVolume(AudioBus bus, float volume);
    float GetBusVolume(AudioBus bus) const;

    void SetPaused(bool paused);
    bool IsPaused() const { return paused; }
    void StopAll();
    bool HasOutput() const { return stream != nullptr; }
    size_t GetVoiceCount() const;

    // Settings given before Init decide what the spatializer is created with.
    void SetSpatialAudioSettings(const SpatialAudioSettings& settings);
    const SpatialAudioSettings& GetSpatialAudioSettings() const { return spatialSettings; }
    bool IsSpatialAudioActive() const { return spatial.IsActive(); }
    void SetAcousticGeometry(const std::vector<AcousticMesh>& meshes);
    AcousticInstanceId AddAcousticInstance(const std::vector<AcousticMesh>& meshes, const Vector3& position, const Vector3& rotation);
    void SetAcousticInstanceTransform(AcousticInstanceId id, const Vector3& position, const Vector3& rotation);
    void SetAcousticInstanceEnabled(AcousticInstanceId id, bool enabled);
    void RemoveAcousticInstance(AcousticInstanceId id);
    void ClearAcousticGeometry();
    SpatialAudio& GetSpatialAudio() { return spatial; }

    // Runtime multipliers on top of the asset values; children of the class follow.
    bool LoadSoundClass(const char* soundClassFile);
    bool SetSoundClassVolume(const char* soundClassFile, float volume);
    bool SetSoundClassPitch(const char* soundClassFile, float pitch);
    float GetSoundClassVolume(const char* soundClassFile) const;
    float GetSoundClassPitch(const char* soundClassFile) const;
    const SoundClassProperties* GetSoundClassProperties(const char* soundClassFile) const;

    static constexpr size_t kMaxVoices = 256;
    static constexpr size_t kMaxMixedVoices = 64;
    static constexpr float kStreamMinSeconds = 8.0f;
    // The mixer runs in fixed blocks (Steam Audio's frame size).
    static constexpr int kBlockFrames = 512;

private:
    static void SDLAudioCallback(void* userdata, SDL_AudioStream* stream, int additionalAmount, int totalAmount);
    AudioVoiceId AddVoice(AudioVoice voice);
    void MixAudio(float* outSamples, int frameCount);
    void ComputeVoiceGains(const AudioVoice& voice, float outGains[2]) const;
    void MixVoice(AudioVoice& voice, const float targetGains[2], float* outSamples, int frameCount);
    void AdvanceVoice(AudioVoice& voice, double frames, float seconds);
    bool ReadFrame(AudioVoice& voice, int frame, float& left, float& right);
    void MixStreamVoice(AudioVoice& voice, const float targetGains[2], float* outSamples, int frameCount);
    void MixSpatialVoice(AudioVoice& voice, const float targetGains[2], float* outSamples, int frameCount);
    template<typename Sink>
    void RenderClip(AudioVoice& voice, int frameCount, Sink&& sink);
    template<typename Sink>
    void RenderStream(AudioVoice& voice, int frameCount, Sink&& sink);
    bool UsesSpatializer(const AudioVoice& voice) const;
    float VoiceLoudness(const AudioVoice& voice, const float gains[2]) const;
    void ReleaseVoiceSpatial(AudioVoice& voice);
    void AdvanceStream(AudioVoice& voice, double frames);
    double GetVoiceStep(const AudioVoice& voice) const;
    template<typename T>
    int QueueStream(AudioVoiceId id, const T* samples, int frameCount);
    const AudioClip* GetOrLoadClip(const char* soundFile, bool forceStream = false);
    AudioVoice* FindVoice(AudioVoiceId id);
    const AudioVoice* FindVoice(AudioVoiceId id) const;
    void CleanupVoices();
    int FindOrLoadSoundClass(const std::string& soundClassFile, int depth = 0);
    int FindSoundClass(const char* soundClassFile) const;
    void ResolveSoundClasses();
    void ApplySoundClass(AudioVoice& voice, int soundClass, SpatialSourceOptions* spatialOptions) const;
    const SoundClassProperties* VoiceClass(const AudioVoice& voice) const;
    float EffectiveAttenuation(const AudioVoice& voice) const;
    void ApplyLowPass(AudioVoice& voice, float& left, float& right) const;

    struct SoundClassSlot
    {
        std::string path;
        SoundClassData data;
        int parent = -1;
        float volumeScale = 1.0f;
        float pitchScale = 1.0f;
        SoundClassProperties resolved;
        float lowPassAlpha = 1.0f;
    };

private:
    SDL_AudioStream* stream = nullptr;
    SDL_AudioSpec deviceSpec = {};
    std::vector<float> mixBuffer;
    int mixBufferRead = kBlockFrames;
    std::vector<float> monoScratch;
    std::vector<size_t> mixOrder;
    std::vector<float> mixGains;
    bool paused = false;
    float masterVolume = 1.0f;
    float busVolumes[static_cast<size_t>(AudioBus::Count)] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    AudioListener listener = {};
    std::unordered_map<std::string, AudioClip> clipCache;
    std::vector<AudioVoice> voices;
    AudioVoiceId nextVoiceId = 1;
    AudioVoiceId musicVoice = 0;
    SDL_Mutex* mutex = nullptr;

    SpatialAudio spatial;
    SpatialAudioSettings spatialSettings;
    std::vector<SpatialAudio::SourceUpdate> spatialUpdates;

    std::vector<SoundClassSlot> soundClasses;
};
