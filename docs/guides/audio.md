---
title: Audio
description: Playing sounds and music, mixer buses, streamed audio and Steam Audio spatialization.
sidebar:
  order: 11
---

`AudioSystem` plays `.snd` clips. It mixes on SDL's audio thread at 48 kHz in float stereo, in blocks of 512 frames (about 11 ms). Without an output device (a headless machine, no sound card) it runs silent instead of failing.

## Playing sounds

From an entity, the short form:

```cpp
game->Play2DSound("sounds/ui_click.snd");
game->Play3DSound("sounds/explosion.snd", Position, /*attenuation*/ 0.2f);
```

The full API on `game->audio` returns a voice id for later control:

```cpp
AudioSystem& audio = *game->audio;

AudioVoiceId engineHum = audio.Play3D(Position, 0.5f, "sounds/engine.snd",
                                      /*volume*/ 1.0f, /*pitch*/ 1.0f, /*loop*/ true);

// each frame
audio.UpdateVoice3D(engineHum, Position, 0.5f);
audio.SetVoicePitch(engineHum, 0.8f + speed * 0.05f);

// later
audio.StopVoice(engineHum, /*fadeSeconds*/ 0.5f);
```

| Call | |
| --- | --- |
| `Play2D` | no position |
| `Play3D` | positional. Gain falls off as `1 / (1 + distance × attenuation)`. |
| `PlayUi` | on the Ui bus. Keeps playing while the game is paused. |
| `PlayMusic(file, volume, loop, fadeSeconds)` | one track at a time, crossfaded. Keeps playing while paused. `StopMusic(fadeSeconds)` stops it. |
| `StopVoice(id, fadeSeconds)`, `FadeVoice(id, gain, seconds)` | |
| `SetVoiceVolume`, `SetVoicePitch`, `IsVoicePlaying` | |

In maps, place an `AudioSourceEntity` (`Sound`, `Volume`, `Pitch`, `Attenuation`, `Loop`, `AutoPlay`, `Spatial`, `Bus`). It has `Play`, `Stop` and `Toggle` inputs.

## Buses

Every voice plays on a bus: `Effects` (default), `Music`, `Ambient`, `Voice` or `Ui`. The final gain is master × bus × voice, times the [sound class](#sound-classes) when the sound has one.

```cpp
audio.SetMasterVolume(0.8f);
audio.SetBusVolume(AudioBus::Music, 0.5f);
```

For player-facing volume sliders use [GameSettings](settings.md) (`SetMasterVolume`, `SetAudioBusVolume`) instead: it applies the values and saves them.

`AudioSystem::SetPaused(true)` holds every voice except UI sounds and music. `EngineSetPaused` does this for you.

## Sound classes

A sound class (`.sndclass`) groups sounds that share settings: footsteps, weapons, dialogue, UI. Each `.snd` names its class in the Sound tab, and every play call of that file uses it. Make one with Asset Browser > New > Sound Class and edit it in the Sound Class tab.

| Key | Default | |
| --- | --- | --- |
| `Parent` | none | another `.sndclass` |
| `Bus` | inherit | moves the sound to this bus, whatever the play call asked for |
| `Volume` | 1 | |
| `Pitch` | 1 | |
| `LowPassFrequency` | 20000 | low pass cutoff in Hz; 20000 is off |
| `DistanceScale` | 1 | above 1 the sound carries further |
| `PlayWhilePaused` | 0 | |
| `AlwaysPlay` | 0 | mixed before other voices and never replaced when the voice list is full. The 64-voice mix limit still applies. |
| `Occlusion`, `Reflections` | 1 | turn the spatial audio effects off for the class |

Down the parent chain, `Volume`, `Pitch` and `DistanceScale` multiply, the lowest `LowPassFrequency` wins, `PlayWhilePaused` and `AlwaysPlay` turn on if any class has them, and `Occlusion` and `Reflections` stay on only if every class has them. The nearest class with a `Bus` sets it.

The final gain is master × bus × class × voice. Game code can scale a class and its children at runtime, for ducking or a per-category slider:

```cpp
audio.SetSoundClassVolume("sounds/classes/dialogue.sndclass", 0.3f);
audio.SetSoundClassPitch("sounds/classes/sfx.sndclass", 0.5f); // slow motion
```

Streams take a class through `AudioStreamDesc::soundClass`.

## Voice limits

Up to 256 voices exist at once; the loudest 64 are mixed each block and the rest keep their place silently. When all 256 are in use, a new sound replaces the quietest non-looping voice if it's louder, otherwise the play call returns 0.

Short clips are decoded on first use. Clips of 8 seconds or more, and all music, stay compressed in memory and are decoded while they play.

## Streams

For audio produced at runtime (voice chat, procedural sound) open a stream and push samples into it:

```cpp
AudioStreamDesc desc;
desc.sampleRate = 48000;
desc.channels = 1;
desc.bus = AudioBus::Voice;
desc.spatial = true;
desc.position = speaker->Position;
AudioVoiceId stream = audio.PlayStream(desc);

// whenever data arrives
audio.QueueStreamSamples(stream, pcm16, frameCount);
```

The stream plays silence while it runs dry and waits until `prebufferSeconds` are queued before it restarts, so late packets become a short gap rather than crackle. If more than `maxLatencySeconds` is queued it skips ahead. Streams run until `StopVoice`.

## Spatial audio

With Steam Audio (built when the SDK is in `external/steamaudio`, CMake option `KES_STEAM_AUDIO`), 3D voices get:

- **Direction**: binaural HRTF for headphones, or speaker panning.
- **Occlusion and transmission**: rays from the listener to the source against the level geometry. How much passes through a wall comes from the surface's [physics material](assets.md#physics-materials), so a brick wall muffles less than concrete.
- **Air absorption** over distance.
- **Reflections**: real-time ray-traced reverb from the surrounding geometry, on a background thread every 0.1 s. Up to 32 voices get reflections; the rest get the direct path only.

The acoustic scene is built when a map loads: world geometry, plus each `BrushEntity` as an instance that follows it and drops out while it's hidden or not solid, so an open door lets sound through. Surfaces without a physics material use Steam Audio's generic material.

Per voice, `Play3D` takes `SpatialSourceOptions { occlusion, reflections }`; `AudioSourceEntity` has `Occlusion` and `Reflections` keys. Both default to on.

Players toggle HRTF and reflections through `GameSettings::SetHeadphoneSpatialization` and `SetAudioReflections`. For finer control:

```cpp
SpatialAudioSettings s = audio.GetSpatialAudioSettings();
s.reflectionGain = 0.7f;
audio.SetSpatialAudioSettings(s);
```

`hrtf`, `occlusion`, `transmission`, `airAbsorption`, `reflections` and `reflectionGain` apply live. The rest (ray counts, bounces, reverb length, threads) are fixed once audio starts.

Game code can add its own acoustic geometry with `AddAcousticInstance(meshes, position, rotation)`, then move, toggle or remove it with `SetAcousticInstanceTransform`, `SetAcousticInstanceEnabled` and `RemoveAcousticInstance`.

When Steam Audio is off, missing or fails to start, 3D sounds fall back to stereo panning. 2D sounds, UI sounds and music never go through it.
