#include "ent_light.h"
#include "entity_components.h"
#include "game_context.h"
#include "text_parse_utils.h"

bool LightComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "Type")
    {
        const std::string type = textparse::ParseString(value);
        if (type == "Directional")
            data.type = LightType::Directional;
        else if (type == "Point")
            data.type = LightType::Point;
        else if (type == "Spot")
            data.type = LightType::Spot;
        else
            return false;
    }
    else if (key == "Color")
    {
        const Vector3 color = textparse::ParseVector3(value, { data.color[0], data.color[1], data.color[2] });
        data.color[0] = color.x;
        data.color[1] = color.y;
        data.color[2] = color.z;
    }
    else if (key == "Intensity")
        data.intensity = textparse::ParseFloat(value, data.intensity);
    else if (key == "Range")
        data.range = textparse::ParseFloat(value, data.range);
    else if (key == "SpotAngle")
        data.spotAngle = textparse::ParseFloat(value, data.spotAngle);
    else if (key == "CastShadows")
    {
        castShadowsSet = !textparse::Trim(value).empty();
        if (castShadowsSet)
            data.castShadows = textparse::ParseBool(value, data.castShadows);
    }
    else
        return false;
    return true;
}

void LightComponent::OnKeysChanged(const EntityContext&)
{
    // Point lights would need six shadow passes each.
    if (!castShadowsSet)
        data.castShadows = data.type != LightType::Point;
}

void LightComponent::OnSpawn(const EntityContext& context)
{
    OnKeysChanged(context);
    if (const TransformComponent* transform = context.Get<TransformComponent>())
    {
        data.transform.position = transform->position;
        data.transform.rotation = transform->rotation;
    }
    if (context.game && context.game->scene)
        sceneLight = context.game->scene->CreateLight(data);
}

void LightComponent::OnDestroy(const EntityContext& context)
{
    if (context.game && context.game->scene && sceneLight != 0)
        context.game->scene->RemoveLight(sceneLight);
    sceneLight = 0;
}

void LightComponent::InputSetIntensity(const EntityInput& input)
{
    data.intensity = textparse::ParseFloat(std::string(input.value), data.intensity);
}

void RegisterLightSystems(SystemScheduler& systems)
{
    systems.Add({ "Lights", SystemPhase::RenderSync, [](EcsWorld& ecs, const SystemContext& context)
        {
            Scene* scene = context.game ? context.game->scene : nullptr;
            if (!scene)
                return;
            for (auto [entity, transform, light] : ecs.Query<const TransformComponent, LightComponent>())
            {
                light.data.transform.position = transform.position;
                light.data.transform.rotation = transform.rotation;
                if (Light* live = scene->FindLight(light.sceneLight))
                {
                    const uint32_t id = live->id;
                    *live = light.data;
                    live->id = id;
                }
            }
        } });
}
