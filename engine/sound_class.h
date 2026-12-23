#pragma once
#include <cstdint>
#include <string>

enum class AudioBus : uint8_t
{
    Effects,
    Music,
    Ambient,
    Voice,
    Ui,
    Count
};
const char* AudioBusName(AudioBus bus);
bool ParseAudioBus(const std::string& name, AudioBus& out);

inline constexpr float kSoundClassNoLowPass = 20000.0f;
inline constexpr float kSoundClassMaxVolume = 4.0f;
inline constexpr float kSoundClassMinPitch = 0.01f;
inline constexpr float kSoundClassMaxPitch = 8.0f;
inline constexpr float kSoundClassMinDistanceScale = 0.01f;
inline constexpr float kSoundClassMaxDistanceScale = 100.0f;

struct SoundClassData
{
    std::string parent;
    bool overrideBus = false;
    AudioBus bus = AudioBus::Effects;
    float volume = 1.0f;
    float pitch = 1.0f;
    float lowPassFrequency = kSoundClassNoLowPass;
    float distanceScale = 1.0f;
    bool playWhilePaused = false;
    bool alwaysPlay = false;
    bool occlusion = true;
    bool reflections = true;
};

// What a voice ends up with after walking the parent chain.
struct SoundClassProperties
{
    bool overrideBus = false;
    AudioBus bus = AudioBus::Effects;
    float volume = 1.0f;
    float pitch = 1.0f;
    float lowPassFrequency = kSoundClassNoLowPass;
    float distanceScale = 1.0f;
    bool playWhilePaused = false;
    bool alwaysPlay = false;
    bool occlusion = true;
    bool reflections = true;
};

SoundClassProperties CombineSoundClass(const SoundClassProperties& parent, const SoundClassData& child);

bool ParseSoundClass(const std::string& text, SoundClassData& out, std::string* outError = nullptr);
std::string WriteSoundClass(const SoundClassData& soundClass);
bool LoadSoundClassFile(const char* path, SoundClassData& out, std::string* outError = nullptr);
