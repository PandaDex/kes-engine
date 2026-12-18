#include "ent_decal.h"
#include <algorithm>
#include "asset_system.h"
#include "entity_components.h"
#include "game_context.h"
#include "text_parse_utils.h"

namespace
{
    void PushDecal(GameContext* game, const TransformComponent& transform, DecalComponent& decal)
    {
        decal.data.transform.position = transform.position;
        decal.data.transform.rotation = transform.rotation;
        decal.data.transform.scale = decal.size;
        if (!game || !game->scene)
            return;
        if (Decal* live = game->scene->FindDecal(decal.sceneDecal))
        {
            const uint32_t id = live->id;
            *live = decal.data;
            live->id = id;
        }
    }
}

bool DecalComponent::ApplyKey(std::string_view name, const std::string& value)
{
    if (name == "Material")
    {
        materialPath = textparse::ParseString(value);
        return true;
    }
    if (name == "Size")
    {
        size = textparse::ParseVector3(value, size);
        return true;
    }
    if (name == "Color")
    {
        const Vector3 color = textparse::ParseVector3(value, { data.color[0], data.color[1], data.color[2] });
        data.color[0] = color.x;
        data.color[1] = color.y;
        data.color[2] = color.z;
        return true;
    }
    if (name == "Opacity")
    {
        data.color[3] = std::clamp(textparse::ParseFloat(value, data.color[3]), 0.0f, 1.0f);
        return true;
    }
    if (name == "NormalStrength")
    {
        data.normalStrength = textparse::ParseFloat(value, data.normalStrength);
        return true;
    }
    if (name == "AngleFadeStart")
    {
        data.angleFadeStart = textparse::ParseFloat(value, data.angleFadeStart);
        return true;
    }
    if (name == "AngleFadeEnd")
    {
        data.angleFadeEnd = textparse::ParseFloat(value, data.angleFadeEnd);
        return true;
    }
    if (name == "DepthFade")
    {
        data.depthFade = std::clamp(textparse::ParseFloat(value, data.depthFade), 0.0f, 1.0f);
        return true;
    }
    if (name == "FadeDistance")
    {
        data.fadeDistance = std::max(textparse::ParseFloat(value, data.fadeDistance), 0.0f);
        return true;
    }
    if (name == "SortOrder")
    {
        data.sortOrder = static_cast<int32_t>(textparse::ParseFloat(value, static_cast<float>(data.sortOrder)));
        return true;
    }
    const struct
    {
        const char* key;
        uint32_t channel;
    } channels[] = {
        { "AffectBaseColor", DecalChannel_BaseColor },
        { "AffectNormal", DecalChannel_Normal },
        { "AffectSurface", DecalChannel_Surface },
        { "AffectEmissive", DecalChannel_Emissive },
    };
    for (const auto& channel : channels)
    {
        if (name == channel.key)
        {
            if (textparse::ParseBool(value, (data.channels & channel.channel) != 0))
                data.channels |= channel.channel;
            else
                data.channels &= ~channel.channel;
            return true;
        }
    }
    if (name == "Active")
    {
        data.active = textparse::ParseBool(value, data.active);
        return true;
    }
    return false;
}

void DecalComponent::OnSpawn(const EntityContext& context)
{
    if (!context.game || !context.game->scene)
        return;
    SetMaterialPath(context.game, materialPath);
    if (const TransformComponent* transform = context.Get<TransformComponent>())
    {
        data.transform.position = transform->position;
        data.transform.rotation = transform->rotation;
    }
    data.transform.scale = size;
    sceneDecal = context.game->scene->CreateDecal(data);
}

void DecalComponent::OnTeleport(const EntityContext& context)
{
    if (const TransformComponent* transform = context.Get<TransformComponent>())
        PushDecal(context.game, *transform, *this);
}

void DecalComponent::OnDestroy(const EntityContext& context)
{
    if (context.game && context.game->scene && sceneDecal != 0)
        context.game->scene->RemoveDecal(sceneDecal);
    sceneDecal = 0;
}

void DecalComponent::InputSetOpacity(const EntityInput& input)
{
    data.color[3] = std::clamp(textparse::ParseFloat(std::string(input.value), data.color[3]), 0.0f, 1.0f);
}

void DecalComponent::SetMaterialPath(GameContext* game, const std::string& path)
{
    materialPath = path;
    data.material = 0;
    if (game && game->assets && !materialPath.empty())
        data.material = game->assets->LoadMaterial(materialPath.c_str());
}

void RegisterDecalSystems(SystemScheduler& systems)
{
    systems.Add({ "Decals", SystemPhase::RenderSync, [](EcsWorld& ecs, const SystemContext& context)
        {
            for (auto [entity, transform, decal] : ecs.Query<const TransformComponent, DecalComponent>())
                PushDecal(context.game, transform, decal);
        } });
}
