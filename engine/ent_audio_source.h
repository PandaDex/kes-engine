#pragma once
#include <string>
#include <string_view>
#include "audio_system.h"
#include "ecs_reflection.h"
#include "ecs_scheduler.h"

struct AudioSourceComponent
{
    K_COMPONENT(AudioSource)
    K_KEY(Sound, sound, Label = "Sound", Help = "Sound asset (.snd)")
    K_KEY(Volume, float, Label = "Volume", Default = 1)
    K_KEY(Pitch, float, Label = "Pitch", Default = 1)
    K_KEY(Attenuation, float, Label = "Attenuation", Default = 1)
    K_KEY(Loop, boolean, Label = "Loop", Default = 0, Help = "Looping sounds start with the map.")
    K_KEY(AutoPlay, boolean, Label = "Auto Play", Default = 0, Help = "Start with the map.")
    K_KEY(Spatial, boolean, Label = "3D", Default = 1)
    K_KEY(Occlusion, boolean, Label = "Occlusion", Default = 1, Help = "Muffled by geometry between the sound and the listener.")
    K_KEY(Reflections, boolean, Label = "Reflections", Default = 1, Help = "Echoes and reverb from the surrounding geometry.")
    K_KEY(Bus, choices, Label = "Bus", Default = "Effects", Help = "Mixer bus the sound plays on.",
        Choices = { "Effects" : "Effects", "Music" : "Music", "Ambient" : "Ambient", "Voice" : "Voice", "Ui" : "UI" })
    K_INPUT(Play, Help = "Start the sound (restarts it if playing).")
    K_INPUT(Stop, Help = "Stop the sound.")
    K_INPUT(Toggle, Help = "Play if stopped, stop if playing.")

    std::string soundFile;
    float attenuation = 1.0f;
    float volume = 1.0f;
    float pitch = 1.0f;
    bool loop = false;
    bool autoPlay = false; // looping sounds always start with the map
    bool spatial = true;
    SpatialSourceOptions spatialOptions;
    AudioBus bus = AudioBus::Effects;
    AudioVoiceId voice = 0;
    std::string playingFile;

    bool ApplyKey(std::string_view key, const std::string& value);
    void OnSpawn(const EntityContext& context);
    void OnTeleport(const EntityContext& context);
    void OnKeysChanged(const EntityContext& context);
    void OnDestroy(const EntityContext& context) { Stop(context.game); }
    void InputPlay(const EntityInput& input) { Play(input.game, input.world, input.self); }
    void InputStop(const EntityInput& input) { Stop(input.game); }
    void InputToggle(const EntityInput& input);

    void Play(GameContext* game, EcsWorld& world, EntityHandle self);
    void Stop(GameContext* game);
    bool IsPlaying(const GameContext* game) const;
};

K_ENTITY(Point, Name = "AudioSourceEntity", Bases = "Targetname, Kill", Color = "255 150 0", Size = "-6 -6 -6, 6 6 6", Description = "Plays a sound.",
    Components = "AudioSource")

void RegisterAudioSourceSystems(SystemScheduler& systems);
