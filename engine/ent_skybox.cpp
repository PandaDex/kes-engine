#include "ent_skybox.h"
#include <algorithm>
#include "asset_system.h"
#include "entity_components.h"
#include "game_context.h"
#include "text_parse_utils.h"

namespace
{
    void SetColor(float out[3], const std::string& value)
    {
        const Vector3 color = textparse::ParseVector3(value, { out[0], out[1], out[2] });
        out[0] = color.x;
        out[1] = color.y;
        out[2] = color.z;
    }

    void PushSky(GameContext* game, EntityHandle entity, const TransformComponent& transform, SkySettings& sky)
    {
        const Vector3 sun = Vector3DirectionFromRotation(transform.rotation);
        sky.sunDirection[0] = sun.x;
        sky.sunDirection[1] = sun.y;
        sky.sunDirection[2] = sun.z;
        sky.ownerEntityId = entity.ToId();
        if (game && game->scene)
            game->scene->GetSky() = sky;
    }
}

SkySettings SkyboxComponent::DefaultSky()
{
    SkySettings sky;
    sky.active = true;
    return sky;
}

bool SkyboxComponent::ApplyKey(std::string_view key, const std::string& value)
{
    using textparse::ParseFloat;
    if (key == "TopColor")
        SetColor(sky.topColor, value);
    else if (key == "HorizonColor")
        SetColor(sky.horizonColor, value);
    else if (key == "BottomColor")
        SetColor(sky.bottomColor, value);
    else if (key == "SunColor")
        SetColor(sky.sunColor, value);
    else if (key == "SunSize")
        sky.sunSize = std::max(ParseFloat(value, sky.sunSize), 0.1f);
    else if (key == "SunIntensity")
        sky.sunIntensity = std::max(ParseFloat(value, sky.sunIntensity), 0.0f);
    else if (key == "HorizonExponent")
        sky.horizonExponent = std::max(ParseFloat(value, sky.horizonExponent), 0.05f);
    else if (key == "Active")
        sky.active = textparse::ParseBool(value, sky.active);
    else if (key == "Environment")
        environmentPath = value;
    else if (key == "EnvironmentRotation")
        sky.environmentRotation = ParseFloat(value, sky.environmentRotation);
    else if (key == "SkyIntensity")
        sky.skyIntensity = std::max(ParseFloat(value, sky.skyIntensity), 0.0f);
    else if (key == "AmbientIntensity")
        sky.ambientIntensity = std::max(ParseFloat(value, sky.ambientIntensity), 0.0f);
    else
        return false;
    return true;
}

void SkyboxComponent::OnSpawn(const EntityContext& context)
{
    sky.environment = 0;
    if (context.game && context.game->assets && !environmentPath.empty())
        sky.environment = context.game->assets->LoadEnvironment(environmentPath.c_str());
    if (const TransformComponent* transform = context.Get<TransformComponent>())
        PushSky(context.game, context.self, *transform, sky);
}

void SkyboxComponent::OnDestroy(const EntityContext& context)
{
    if (!context.game || !context.game->scene)
        return;
    SkySettings& sceneSky = context.game->scene->GetSky();
    if (sceneSky.ownerEntityId == context.self.ToId())
        sceneSky = {};
}

void RegisterSkyboxSystems(SystemScheduler& systems)
{
    systems.Add({ "Skybox", SystemPhase::RenderSync, [](EcsWorld& ecs, const SystemContext& context)
        {
            for (auto [entity, transform, skybox] : ecs.Query<const TransformComponent, SkyboxComponent>())
                PushSky(context.game, entity, transform, skybox.sky);
        } });
}
