#include "ent_fog_volume.h"
#include <algorithm>
#include <cmath>
#include "camera.h"
#include "entity_components.h"
#include "game_context.h"
#include "text_parse_utils.h"

FogSettings FogVolumeComponent::DefaultFog()
{
    FogSettings fog;
    fog.color[0] = 0.45f;
    fog.color[1] = 0.49f;
    fog.color[2] = 0.55f;
    fog.nearDistance = 6.0f;
    fog.farDistance = 18.0f;
    fog.stepCount = 10.0f;
    fog.active = true;
    return fog;
}

bool FogVolumeComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "Color")
    {
        const Vector3 color = textparse::ParseVector3(value, { fog.color[0], fog.color[1], fog.color[2] });
        fog.color[0] = color.x;
        fog.color[1] = color.y;
        fog.color[2] = color.z;
    }
    else if (key == "Near")
        fog.nearDistance = std::max(textparse::ParseFloat(value, fog.nearDistance), 0.0f);
    else if (key == "Far")
        fog.farDistance = std::max(textparse::ParseFloat(value, fog.farDistance), 0.0f);
    else if (key == "Steps")
        fog.stepCount = ClampFloat(textparse::ParseFloat(value, fog.stepCount), 1.0f, 64.0f);
    else if (key == "Priority")
        fog.priority = static_cast<int32_t>(textparse::ParseFloat(value, static_cast<float>(fog.priority)));
    else if (key == "Size")
        size = textparse::ParseVector3(value, size);
    else if (key == "Active")
        fog.active = textparse::ParseBool(value, fog.active);
    else
        return false;
    return true;
}

void FogVolumeComponent::OnDestroy(const EntityContext& context)
{
    if (!context.game || !context.game->scene)
        return;
    FogSettings& sceneFog = context.game->scene->GetFog();
    if (sceneFog.ownerEntityId == context.self.ToId())
        sceneFog = {};
}

namespace
{
    bool ShouldReplaceFog(const FogSettings& current, const FogSettings& candidate)
    {
        if (!current.active)
            return true;
        if (candidate.priority != current.priority)
            return candidate.priority > current.priority;
        if (std::fabs(candidate.selectionVolume - current.selectionVolume) > 0.0001f)
            return candidate.selectionVolume < current.selectionVolume;
        return candidate.ownerEntityId < current.ownerEntityId;
    }

    void RunFogVolumes(EcsWorld& ecs, const SystemContext& context)
    {
        GameContext* game = context.game;
        if (!game || !game->scene || !game->mainCamera)
            return;
        const Vector3 camera = CameraGetPosition(*game->mainCamera);
        for (auto [entity, transform, volume] : ecs.Query<const TransformComponent, const FogVolumeComponent>())
        {
            if (!volume.fog.active)
                continue;
            const Vector3 delta = camera - transform.position;
            if (std::fabs(delta.x) > std::fabs(volume.size.x) * 0.5f || std::fabs(delta.y) > std::fabs(volume.size.y) * 0.5f ||
                std::fabs(delta.z) > std::fabs(volume.size.z) * 0.5f)
                continue;
            FogSettings candidate = volume.fog;
            candidate.ownerEntityId = entity.ToId();
            candidate.selectionVolume = std::fabs(volume.size.x * volume.size.y * volume.size.z);
            candidate.farDistance = std::max(candidate.farDistance, candidate.nearDistance);
            FogSettings& sceneFog = game->scene->GetFog();
            if (ShouldReplaceFog(sceneFog, candidate))
                sceneFog = candidate;
        }
    }
}

void RegisterFogSystems(SystemScheduler& systems)
{
    systems.Add({ "FogVolumes", SystemPhase::RenderSync, RunFogVolumes, { "ActiveCamera" } });
}
