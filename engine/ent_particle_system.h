#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "particle_world.h"

// Local-space emitters follow the entity. User.<name> keys set user parameters.
struct ParticleSystemComponent
{
    K_COMPONENT(ParticleSystem)
    K_KEY(System, particlesystem, Label = "System", Help = "Particle system asset (.kfx)")
    K_KEY(AutoActivate, boolean, Label = "Auto Activate", Default = 1, Help = "Start with the map.")
    K_KEY(Scale, float, Label = "Scale", Default = 1, Help = "Uniform scale of the system.")
    K_INPUT(Activate, Help = "Start spawning (keeps live particles).")
    K_INPUT(Deactivate, Help = "Stop spawning; live particles finish.")
    K_INPUT(Toggle, Help = "Activate or deactivate.")
    K_INPUT(Restart, Help = "Clear and start again.")
    K_INPUT(ClearParticles, Help = "Stop and remove every particle.")
    K_INPUT(SetUserParameter, string, Help = "Name and value, e.g. Heat 2.")
    K_OUTPUT(OnFinished, Help = "Every emitter finished and the last particle died.")

    std::string systemPath;
    bool autoActivate = true;
    float scale = 1.0f;
    std::vector<std::pair<std::string, float>> userValues;
    std::vector<std::string> editedUserValues;
    ParticleSystemHandle handle = 0;
    std::string spawnedPath;
    bool finishedFired = false;

    bool ApplyKey(std::string_view key, const std::string& value);
    bool ApplyOtherKey(std::string_view key, const std::string& value);
    void OnSpawn(const EntityContext& context);
    void OnTeleport(const EntityContext& context);
    void OnKeysChanged(const EntityContext& context);
    void OnDestroy(const EntityContext& context);
    void InputActivate(const EntityInput& input) { Activate(input.Context(), false); }
    void InputDeactivate(const EntityInput& input);
    void InputToggle(const EntityInput& input);
    void InputRestart(const EntityInput& input) { Activate(input.Context(), true); }
    void InputClearParticles(const EntityInput& input);
    void InputSetUserParameter(const EntityInput& input);

    ParticleSystemInstance* GetInstance(const GameContext* game) const;
    ParticleSystemHandle SpawnInstance(const EntityContext& context);
    void Activate(const EntityContext& context, bool reset);
    bool SetUserFloat(const GameContext* game, const std::string& name, float value) const;
};

K_ENTITY(Point, Name = "ParticleSystemEntity", Bases = "Targetname, Angles", Color = "255 170 60", Size = "-8 -8 -8, 8 8 8",
    Description = "Particle system (.kfx), edited in Forge's Particle System tab. Local-space emitters follow the entity. Add User.<name> keys to set user parameters.",
    Components = "ParticleSystem")

void RegisterParticleSystemSystems(SystemScheduler& systems);
