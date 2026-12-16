#pragma once
#include <string>
#include <utility>
#include <vector>
#include "entity.h"
#include "map_script.h"
#include "particle_world.h"

// Places a .kfx particle system in the map. Follows the entity's position and
// rotation (local-space emitters move with it).
//   System        content path of the .kfx
//   AutoActivate  start when the map starts (default true)
//   Scale         uniform scale of the system
//   User.<name>   initial value of a user parameter
K_ENTITY(Point, Bases = "Targetname, Angles", Color = "255 170 60", Size = "-8 -8 -8, 8 8 8",
    Description = "Particle system (.kfx), edited in Forge's Particle System tab. Local-space emitters follow the entity. Add User.<name> keys to set user parameters.")
class ParticleSystemEntity : public Entity
    , public IMapScriptable
{
    K_KEY(System, particlesystem, Label = "System", Help = "Particle system asset (.kfx)")
    K_KEY(AutoActivate, boolean, Label = "Auto Activate", Default = 1, Help = "Start with the map.")
    K_KEY(Scale, float, Label = "Scale", Default = 1, Help = "Uniform scale of the system.")
    K_INPUT(Activate, Help = "Start spawning (keeps live particles).")
    K_INPUT(Deactivate, Help = "Stop spawning; live particles finish.")
    K_INPUT(Toggle, Help = "Activate or deactivate.")
    K_INPUT(Restart, Help = "Clear and start again.")
    K_INPUT(Kill, Help = "Stop and remove every particle.")
    K_INPUT(SetUserParameter, string, Help = "Name and value, e.g. Heat 2.")
    K_OUTPUT(OnFinished, Help = "Every emitter finished and the last particle died.")

public:
    void Start() override;
    void Update(float dt) override;
    void Teleport(const Vector3& newPosition) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

    void Activate(bool reset = true);
    void Deactivate();
    bool SetUserFloat(const std::string& name, float value);
    ParticleSystemInstance* GetInstance();

private:
    void OnDestroy() override;

    std::string systemPath;
    bool autoActivate = true;
    float scale = 1.0f;
    std::vector<std::pair<std::string, float>> userValues;
    ParticleSystemHandle handle = 0;
    bool finishedFired = false;
};
