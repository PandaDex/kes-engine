#include "ent_decal.h"
#include <algorithm>
#include "asset_system.h"
#include "entity_property_utils.h"
#include "game_context.h"

void DecalEntity::Start()
{
    if (!game || !game->scene)
        return;
    if (game->assets && !materialPath.empty())
        decalData.material = game->assets->LoadMaterial(materialPath.c_str());
    decalData.transform.position = Position;
    decalData.transform.rotation = Rotation;
    decalData.transform.scale = size;
    decalId = game->scene->CreateDecal(decalData);
}

void DecalEntity::Update(float dt)
{
    (void)dt;
    PushToScene();
}

void DecalEntity::Teleport(const Vector3& newPosition)
{
    Entity::Teleport(newPosition);
    PushToScene();
}

void DecalEntity::PushToScene()
{
    decalData.transform.position = Position;
    decalData.transform.rotation = Rotation;
    decalData.transform.scale = size;
    if (!game || !game->scene)
        return;
    if (Decal* live = game->scene->FindDecal(decalId))
    {
        const uint32_t id = live->id;
        *live = decalData;
        live->id = id;
    }
}

void DecalEntity::SetMaterialPath(const std::string& path)
{
    materialPath = path;
    decalData.material = 0;
    if (game && game->assets && !materialPath.empty())
        decalData.material = game->assets->LoadMaterial(materialPath.c_str());
}

void DecalEntity::SetChannel(uint32_t channel, bool enabled)
{
    if (enabled)
        decalData.channels |= channel;
    else
        decalData.channels &= ~channel;
}

bool DecalEntity::ApplyProperty(const std::string& name, const std::string& value)
{
    if (name == "Material")
    {
        SetMaterialPath(entityprops::ParseString(value));
        return true;
    }
    if (name == "Size")
    {
        size = entityprops::ParseVector3(value, size);
        return true;
    }
    if (name == "Color")
    {
        const Vector3 color = entityprops::ParseVector3(value, { decalData.color[0], decalData.color[1], decalData.color[2] });
        decalData.color[0] = color.x;
        decalData.color[1] = color.y;
        decalData.color[2] = color.z;
        return true;
    }
    if (name == "Opacity")
    {
        decalData.color[3] = std::clamp(entityprops::ParseFloat(value, decalData.color[3]), 0.0f, 1.0f);
        return true;
    }
    if (name == "NormalStrength")
    {
        decalData.normalStrength = entityprops::ParseFloat(value, decalData.normalStrength);
        return true;
    }
    if (name == "AngleFadeStart")
    {
        decalData.angleFadeStart = entityprops::ParseFloat(value, decalData.angleFadeStart);
        return true;
    }
    if (name == "AngleFadeEnd")
    {
        decalData.angleFadeEnd = entityprops::ParseFloat(value, decalData.angleFadeEnd);
        return true;
    }
    if (name == "DepthFade")
    {
        decalData.depthFade = std::clamp(entityprops::ParseFloat(value, decalData.depthFade), 0.0f, 1.0f);
        return true;
    }
    if (name == "FadeDistance")
    {
        decalData.fadeDistance = std::max(entityprops::ParseFloat(value, decalData.fadeDistance), 0.0f);
        return true;
    }
    if (name == "SortOrder")
    {
        decalData.sortOrder = static_cast<int32_t>(entityprops::ParseFloat(value, static_cast<float>(decalData.sortOrder)));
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
            SetChannel(channel.channel, entityprops::ParseBool(value, (decalData.channels & channel.channel) != 0));
            return true;
        }
    }
    if (name == "Active")
    {
        decalData.active = entityprops::ParseBool(value, decalData.active);
        return true;
    }
    return Entity::ApplyProperty(name, value);
}

void DecalEntity::OnDestroy()
{
    if (game && game->scene)
        game->scene->RemoveDecal(decalId);
    decalId = 0;
}

const MapScriptPorts& DecalEntity::GetMapScriptPorts() const
{
    static const MapScriptPorts ports = {
        { { "Enable" }, { "Disable" }, { "Toggle" }, { "SetOpacity", "float" } },
        {},
    };
    return ports;
}

bool DecalEntity::AcceptInput(const std::string& input, const MapScriptCall& call)
{
    if (input == "Enable" || input == "Disable" || input == "Toggle")
    {
        decalData.active = input == "Enable" || (input == "Toggle" && !decalData.active);
        return true;
    }
    if (input == "SetOpacity")
    {
        decalData.color[3] = std::clamp(entityprops::ParseFloat(call.value, decalData.color[3]), 0.0f, 1.0f);
        return true;
    }
    return false;
}
