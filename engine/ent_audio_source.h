#pragma once
#include <string>
#include "entity.h"
#include "map_script.h"
#include "audio_system.h"

K_ENTITY(Point, Bases = "Targetname, Kill", Color = "255 150 0", Size = "-6 -6 -6, 6 6 6", Description = "Plays a sound.")
class AudioSourceEntity : public Entity
    , public IMapScriptable
{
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

public:
    AudioSourceEntity(const char* soundFile = nullptr, bool spatial = true);

    void Start() override;
    void Update(float dt) override;
    void Teleport(const Vector3& newPosition) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;

    void SetPosition(const Vector3& newPosition) { Teleport(newPosition); }
    const Vector3& GetPosition() const { return Position; }

    void SetAttenuation(float value) { attenuation = value; }
    void SetVolume(float value) { volume = value; }
    void SetPitch(float value) { pitch = value; }
    void SetLoop(bool value) { loop = value; }
    void SetSpatial(bool value) { spatial = value; }
    void SetSoundFile(const char* path) { soundFile = path ? path : ""; }

    void Play();
    void Stop();
    bool IsPlaying() const;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

private:
    void OnDestroy() override;

    std::string soundFile;
    float attenuation = 1.0f;
    float volume = 1.0f;
    float pitch = 1.0f;
    bool loop = false;
    bool autoPlay = false; // looping sounds always start with the map
    bool spatial = true;
    SpatialSourceOptions spatialOptions;
    AudioBus bus = AudioBus::Effects;
    AudioVoiceId voiceId = 0;
};
