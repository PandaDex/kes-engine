#include "ent_particle_system.h"
#include <algorithm>
#include <cstdlib>
#include "entity_components.h"
#include "entity_world.h"
#include "game_context.h"
#include "logger.h"
#include "text_parse_utils.h"

namespace
{
    Vector3 Uniform(float scale)
    {
        return { scale, scale, scale };
    }
}

ParticleSystemInstance* ParticleSystemComponent::GetInstance(const GameContext* game) const
{
    return game && game->particles ? game->particles->Find(handle) : nullptr;
}

bool ParticleSystemComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "System")
        systemPath = textparse::ParseString(value);
    else if (key == "AutoActivate")
        autoActivate = textparse::ParseBool(value, autoActivate);
    else if (key == "Scale")
        scale = textparse::ParseFloat(value, scale);
    else
        return false;
    return true;
}

bool ParticleSystemComponent::ApplyOtherKey(std::string_view key, const std::string& value)
{
    if (key.rfind("User.", 0) != 0)
        return false;
    const std::string name(key.substr(5));
    const float number = textparse::ParseFloat(value, 0.0f);
    if (std::find(editedUserValues.begin(), editedUserValues.end(), name) == editedUserValues.end())
        editedUserValues.push_back(name);
    for (auto& user : userValues)
    {
        if (user.first == name)
        {
            user.second = number;
            return true;
        }
    }
    userValues.emplace_back(name, number);
    return true;
}

ParticleSystemHandle ParticleSystemComponent::SpawnInstance(const EntityContext& context)
{
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (!context.game || !context.game->particles || systemPath.empty() || !transform)
        return 0;
    const ParticleSystemHandle spawned =
        context.game->particles->Spawn(systemPath, transform->position, transform->rotation, false, Uniform(scale));
    ParticleSystemInstance* instance = context.game->particles->Find(spawned);
    if (!instance)
        return 0;
    for (const auto& user : userValues)
    {
        if (!instance->SetUserFloat(user.first, user.second))
            EngineLogf("%s has no user parameter \"%s\".", systemPath.c_str(), user.first.c_str());
    }
    finishedFired = false;
    if (!autoActivate)
    {
        instance->Deactivate();
        instance->Clear();
        finishedFired = true; // only report systems that ran
    }
    return spawned;
}

void ParticleSystemComponent::OnSpawn(const EntityContext& context)
{
    editedUserValues.clear();
    handle = SpawnInstance(context);
    if (handle)
        spawnedPath = systemPath;
}

void ParticleSystemComponent::OnKeysChanged(const EntityContext& context)
{
    const std::vector<std::string> edited = std::move(editedUserValues);
    editedUserValues.clear();
    if (systemPath != spawnedPath)
    {
        // A missing asset keeps the running effect; an empty System clears it.
        const ParticleSystemHandle replacement = SpawnInstance(context);
        if (replacement || systemPath.empty())
        {
            OnDestroy(context);
            handle = replacement;
            spawnedPath = replacement ? systemPath : std::string();
            return;
        }
    }
    OnTeleport(context);
    for (const auto& user : userValues)
    {
        if (std::find(edited.begin(), edited.end(), user.first) != edited.end())
            SetUserFloat(context.game, user.first, user.second);
    }
}

void ParticleSystemComponent::OnTeleport(const EntityContext& context)
{
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (ParticleSystemInstance* instance = GetInstance(context.game); instance && transform)
        instance->SetTransform(transform->position, transform->rotation, Uniform(scale), true);
}

void ParticleSystemComponent::OnDestroy(const EntityContext& context)
{
    if (context.game && context.game->particles && handle)
        context.game->particles->Destroy(handle);
    handle = 0;
}

void ParticleSystemComponent::Activate(const EntityContext& context, bool reset)
{
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (ParticleSystemInstance* instance = GetInstance(context.game); instance && transform)
    {
        instance->SetTransform(transform->position, transform->rotation, Uniform(scale), true);
        instance->Activate(reset);
        finishedFired = false;
    }
}

bool ParticleSystemComponent::SetUserFloat(const GameContext* game, const std::string& name, float value) const
{
    ParticleSystemInstance* instance = GetInstance(game);
    return instance && instance->SetUserFloat(name, value);
}

void ParticleSystemComponent::InputDeactivate(const EntityInput& input)
{
    if (ParticleSystemInstance* instance = GetInstance(input.game))
        instance->Deactivate();
}

void ParticleSystemComponent::InputToggle(const EntityInput& input)
{
    ParticleSystemInstance* instance = GetInstance(input.game);
    if (instance && instance->IsActive())
        instance->Deactivate();
    else
        Activate(input.Context(), false);
}

void ParticleSystemComponent::InputClearParticles(const EntityInput& input)
{
    if (ParticleSystemInstance* instance = GetInstance(input.game))
    {
        instance->Deactivate();
        instance->Clear();
    }
}

void ParticleSystemComponent::InputSetUserParameter(const EntityInput& input)
{
    // "Name value"
    const std::string text = textparse::Trim(std::string(input.value));
    const size_t split = text.find_first_of(" =");
    if (split == std::string::npos)
        return;
    const std::string name = text.substr(0, split);
    if (!SetUserFloat(input.game, name, std::strtof(text.c_str() + split + 1, nullptr)))
        EngineLogf("SetUserParameter: no user parameter \"%s\".", name.c_str());
}

void RegisterParticleSystemSystems(SystemScheduler& systems)
{
    systems.Add({ "ParticleSystems", SystemPhase::Update, [](EcsWorld& ecs, const SystemContext& context)
        {
            GameContext* game = context.game;
            if (!game || !game->particles || !game->entities)
                return;
            for (auto [entity, transform, system] : ecs.Query<const TransformComponent, ParticleSystemComponent>())
            {
                ParticleSystemInstance* instance = system.GetInstance(game);
                if (!instance)
                    continue;
                instance->SetTransform(transform.position, transform.rotation, Uniform(system.scale));
                if (instance->IsComplete() && instance->GetData() && !system.finishedFired)
                {
                    system.finishedFired = true;
                    game->entities->FireOutput(entity, "OnFinished");
                }
            }
        } });
}
