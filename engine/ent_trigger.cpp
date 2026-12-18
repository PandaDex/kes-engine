#include "ent_trigger.h"
#include <algorithm>
#include <cmath>
#include <vector>
#include "entity_world.h"
#include "game_context.h"
#include "profiler.h"
#include "text_parse_utils.h"

bool TriggerComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "OnEntityEnter")
        onEntityEnter = textparse::ParseString(value);
    else if (key == "OnEntityExit")
        onEntityExit = textparse::ParseString(value);
    else if (key == "StartDisabled")
        enabled = !textparse::ParseBool(value, !enabled);
    else if (key == "Filter")
        filterTag = textparse::ParseString(value);
    else if (key == "Size")
        size = textparse::ParseVector3(value, size);
    else
        return false;
    return true;
}

void TriggerComponent::SetEnabled(bool value)
{
    enabled = value;
    if (!enabled)
        inside.clear();
}

namespace
{
    bool IsInside(const Vector3& center, const Vector3& size, const Vector3& point)
    {
        const Vector3 delta = point - center;
        return std::fabs(delta.x) <= std::fabs(size.x) * 0.5f && std::fabs(delta.y) <= std::fabs(size.y) * 0.5f &&
            std::fabs(delta.z) <= std::fabs(size.z) * 0.5f;
    }

    void RunTriggers(EcsWorld& ecs, const SystemContext& context)
    {
        GameContext* game = context.game;
        EntityWorld* entities = game ? game->entities : nullptr;
        if (!entities)
            return;
        std::vector<ColliderHandle> colliders;
        std::unordered_set<EntityHandle> now;
        std::vector<EntityHandle> entered;
        std::vector<EntityHandle> left;
        for (auto [trigger, transform, volume] : ecs.Query<const TransformComponent, TriggerComponent>())
        {
            if (!volume.enabled)
                continue;
            now.clear();
            auto counts = [&](EntityHandle other)
            {
                return other != trigger && (volume.filterTag.empty() || entities->HasTag(other, volume.filterTag));
            };
            for (auto [other, otherTransform] : ecs.Query<const TransformComponent>())
            {
                if (counts(other) && IsInside(transform.position, volume.size, otherTransform.position))
                    now.insert(other);
            }
            if (game->collision)
            {
                colliders.clear();
                const Vector3 half = { std::fabs(volume.size.x) * 0.5f, std::fabs(volume.size.y) * 0.5f, std::fabs(volume.size.z) * 0.5f };
                game->collision->OverlapBox(transform.position, half, colliders);
                for (const ColliderHandle collider : colliders)
                {
                    const EntityHandle owner = entities->FindColliderOwner(collider);
                    if (owner.IsValid() && counts(owner))
                        now.insert(owner);
                }
            }

            entered.clear();
            left.clear();
            for (const EntityHandle other : now)
            {
                if (!volume.inside.count(other))
                    entered.push_back(other);
            }
            for (const EntityHandle other : volume.inside)
            {
                if (!now.count(other))
                    left.push_back(other);
            }
            const auto byIndex = [](EntityHandle a, EntityHandle b)
            { return a.index < b.index; };
            std::sort(entered.begin(), entered.end(), byIndex);
            std::sort(left.begin(), left.end(), byIndex);
            volume.inside.swap(now);
            // Commands and outputs may spawn or destroy entities; the copies above keep the loop safe.
            for (const EntityHandle other : entered)
            {
                game->ExecuteCommand(volume.onEntityEnter, trigger, other);
                entities->FireOutput(trigger, "OnStartTouch", other);
            }
            for (const EntityHandle other : left)
            {
                game->ExecuteCommand(volume.onEntityExit, trigger, other);
                entities->FireOutput(trigger, "OnEndTouch", other);
            }
        }
    }
}

void RegisterTriggerSystems(SystemScheduler& systems)
{
    systems.Add({ "Triggers", SystemPhase::Touch, RunTriggers });
}
