---
title: AudioSystem
description: Voices, buses, music, streams and Steam Audio settings.
sidebar:
  order: 10
---

```cpp
#include "audio_system.h"
```

Reach it with `game->audio` or `World::GetAudio()`. See the [Audio guide](../guides/audio.md).

## Types

```cpp
using AudioVoiceId = uint32_t;   // 0 = failed

enum class AudioBus : uint8_t { Effects, Music, Ambient, Voice, Ui };

struct SpatialSourceOptions { bool occlusion = true; bool reflections = true; };
```

## Playing

```cpp
AudioVoiceId Play2D(const char* soundFile, float volume = 1.0f, float pitch = 1.0f,
                    bool loop = false, AudioBus bus = AudioBus::Effects);

AudioVoiceId Play3D(const Vector3& location, float attenuation, const char* soundFile,
                    float volume = 1.0f, float pitch = 1.0f, bool loop = false,
                    AudioBus bus = AudioBus::Effects, const SpatialSourceOptions& spatialOptions = {});

AudioVoiceId PlayUi(const char* soundFile, float volume = 1.0f);

AudioVoiceId PlayMusic(const char* soundFile, float volume = 1.0f, bool loop = true, float fadeSeconds = 1.0f);
void StopMusic(float fadeSeconds = 1.0f);
AudioVoiceId GetMusicVoice() const;

bool LoadClip(const char* soundFile);   // preload
```

3D gain is `1 / (1 + distance × attenuation)`, faded to 0 below 1%. `PlayUi` and `PlayMusic` keep playing while paused. One music track plays at a time; a new one crossfades.

## Controlling voices

| Function | |
| --- | --- |
| `void StopVoice(id, float fadeSeconds = 0)` | |
| `void FadeVoice(id, float gain, float seconds)` | |
| `bool IsVoicePlaying(id) const` | |
| `void UpdateVoice3D(id, const Vector3& location, float attenuation)` | move a 3D voice |
| `void SetVoicePitch(id, float pitch)` | |
| `void SetVoiceVolume(id, float volume)` | |

## Streams

```cpp
AudioVoiceId PlayStream(const AudioStreamDesc& desc);
int QueueStreamSamples(AudioVoiceId id, const int16_t* samples, int frameCount);
int QueueStreamSamples(AudioVoiceId id, const float* samples, int frameCount);
int GetStreamQueuedFrames(AudioVoiceId id) const;
```

Samples are interleaved in the stream's channel count. Returns the frames queued. Streams run until `StopVoice`.

| AudioStreamDesc | Default | |
| --- | --- | --- |
| `sampleRate` | 48000 | |
| `channels` | 1 | |
| `bufferSeconds` | 1.0 | ring size; the oldest audio is dropped beyond it |
| `prebufferSeconds` | 0.06 | queued before (re)starting |
| `maxLatencySeconds` | 0.3 | skip ahead when more than this is queued |
| `volume` | 1 | |
| `bus` | `Voice` | |
| `spatial`, `position`, `attenuation` | false, 0, 1 | |
| `spatialOptions` | occlusion on, reflections off | |
| `soundClass` | empty | `.sndclass` path |

## Mixer

| Function | |
| --- | --- |
| `SetMasterVolume(float)`, `GetMasterVolume()` | |
| `SetBusVolume(AudioBus, float)`, `GetBusVolume(AudioBus)` | |
| `SetPaused(bool)`, `IsPaused()` | holds every voice except UI and music |
| `StopAll()` | |
| `HasOutput()` | false when there's no audio device |
| `GetVoiceCount()` | |
| `SetListener(const AudioListener&)`, `GetListener()` | position, forward and up. The engine sets it from the camera. |

## Sound classes

```cpp
bool LoadSoundClass(const char* soundClassFile);
bool SetSoundClassVolume(const char* soundClassFile, float volume);
bool SetSoundClassPitch(const char* soundClassFile, float pitch);
float GetSoundClassVolume(const char* soundClassFile) const;
float GetSoundClassPitch(const char* soundClassFile) const;
const SoundClassProperties* GetSoundClassProperties(const char* soundClassFile) const;
```

Classes load with the first sound that uses them, or with `LoadSoundClass`. The setters load the class if needed and multiply on top of the asset's values, for the class and its children; they apply to playing voices. `GetSoundClassProperties` returns the combined values down the parent chain, or null when the class isn't loaded; the pointer is valid until the next class loads.

`sound_class.h` has `SoundClassData`, `ParseSoundClass`, `WriteSoundClass`, `LoadSoundClassFile` and `CombineSoundClass`.

Limits: `kMaxVoices` 256, `kMaxMixedVoices` 64, `kBlockFrames` 512, `kStreamMinSeconds` 8.

## Spatial audio

```cpp
void SetSpatialAudioSettings(const SpatialAudioSettings& settings);
const SpatialAudioSettings& GetSpatialAudioSettings() const;
bool IsSpatialAudioActive() const;
```

| SpatialAudioSettings | Default | |
| --- | --- | --- |
| `hrtf` | true | live. Binaural; off = speaker panning. |
| `occlusion`, `transmission`, `airAbsorption`, `reflections` | true | live |
| `reflectionGain` | 1 | live |
| `enabled` | true | at startup only |
| `reflectionRays` | 2048 | at startup only |
| `reflectionBounces` | 8 | at startup only |
| `reflectionDuration` | 1.0 | seconds of reverb tail, at startup only |
| `reflectionOrder` | 1 | ambisonic order, at startup only |
| `reflectionInterval` | 0.1 | seconds between simulations, at startup only |
| `occlusionSamples` | 16 | at startup only |
| `occlusionRadius` | 0.25 | meters, at startup only |
| `simulationThreads` | 2 | at startup only |

Acoustic geometry:

| Function | |
| --- | --- |
| `SetAcousticGeometry(meshes)` | static level geometry. Done on map load. |
| `AddAcousticInstance(meshes, position, rotation)` | movable geometry; returns an `AcousticInstanceId` |
| `SetAcousticInstanceTransform(id, position, rotation)` | |
| `SetAcousticInstanceEnabled(id, enabled)` | |
| `RemoveAcousticInstance(id)` | |
| `ClearAcousticGeometry()` | |

Build an `AcousticMesh` with `MakeAcousticMesh(meshData, physicsMaterial)` (`spatial_audio.h`).
