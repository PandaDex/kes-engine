#include "entity_components.h"
#include <algorithm>
#include "entity_world.h"
#include "game_context.h"
#include "profiler.h"
#include "text_parse_utils.h"

bool EntityInfoComponent::HasTag(std::string_view tag) const
{
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
}

bool GravityComponent::ApplyKey(std::string_view key, const std::string& value)
{
    (void)key;
    enabled = textparse::ParseBool(value, enabled);
    if (!enabled)
        velocity = 0.0f;
    return true;
}

RigidBodyDesc RigidBodyComponent::StaticDesc()
{
    RigidBodyDesc desc;
    desc.motion = ColliderMotion::Static;
    return desc;
}

bool RigidBodyComponent::ApplyKey(std::string_view key, const std::string& value)
{
    ++revision;
    using textparse::ParseBool;
    using textparse::ParseFloat;
    if (key == "Dynamic")
        desc.motion = ParseBool(value, IsDynamic()) ? ColliderMotion::Dynamic : ColliderMotion::Static;
    else if (key == "Density")
        desc.density = ParseFloat(value, desc.density);
    else if (key == "Friction")
        desc.friction = ParseFloat(value, desc.friction);
    else if (key == "Restitution")
        desc.restitution = ParseFloat(value, desc.restitution);
    else if (key == "RollingResistance")
        desc.rollingResistance = ParseFloat(value, desc.rollingResistance);
    else if (key == "LinearDamping")
        desc.linearDamping = ParseFloat(value, desc.linearDamping);
    else if (key == "AngularDamping")
        desc.angularDamping = ParseFloat(value, desc.angularDamping);
    else if (key == "GravityScale")
        desc.gravityScale = ParseFloat(value, desc.gravityScale);
    else if (key == "Bullet")
        desc.bullet = ParseBool(value, desc.bullet);
    else if (key == "Buoyancy")
        desc.buoyancy = ParseFloat(value, desc.buoyancy);
    else if (key == "WaterDrag")
        desc.waterDrag = ParseFloat(value, desc.waterDrag);
    // Lock keys use editor axes (Z up); the engine is Y up.
    else if (key == "LockMoveX")
        desc.lockX = ParseBool(value, desc.lockX);
    else if (key == "LockMoveY")
        desc.lockZ = ParseBool(value, desc.lockZ);
    else if (key == "LockMoveZ")
        desc.lockY = ParseBool(value, desc.lockY);
    else if (key == "LockRotation")
    {
        const std::string lock = textparse::ParseString(value);
        desc.rotationLock = lock == "Fixed" ? RotationLock::Fixed
            : lock == "Yaw"                 ? RotationLock::SpinY
            : lock == "X"                   ? RotationLock::SpinX
            : lock == "Y"                   ? RotationLock::SpinZ
                                            : RotationLock::Free;
    }
    else
        return false;
    return true;
}

bool OcclusionComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "Occluder")
        occluder = ParseOccluderMode(textparse::ParseString(value));
    else if (key == "OcclusionCulled")
        culled = textparse::ParseBool(value, culled);
    else
        return false;
    return true;
}

namespace
{
    void RunGravity(EcsWorld& ecs, const SystemContext& context)
    {
        EntityWorld* entities = context.game ? context.game->entities : nullptr;
        if (!entities || context.dt <= 0.0f)
            return;
        CollisionWorld* collision = context.game->collision;
        std::vector<RaycastHit> hits;
        for (auto [entity, transform, gravity] : ecs.Query<TransformComponent, GravityComponent>())
        {
            if (!gravity.enabled)
                continue;
            gravity.velocity -= gravity.acceleration * context.dt;
            Vector3 next = transform.position;
            next.y += gravity.velocity * context.dt;

            if (collision && next.y <= transform.position.y)
            {
                // A ray starting on the floor gets no normal, so it starts above.
                const float lift = 0.1f;
                RaycastQuery query = {};
                query.maxDistance = (transform.position.y - next.y) + lift + 0.05f;
                query.includeTriggers = false;
                const Ray ray = { transform.position + Vector3{ 0.0f, lift, 0.0f }, { 0.0f, -1.0f, 0.0f } };
                hits.clear();
                collision->RaycastAll(ray, hits, query);
                for (const RaycastHit& hit : hits)
                {
                    if (entities->FindColliderOwner(hit.other) == entity)
                        continue;
                    if (hit.normal.y > 0.25f)
                    {
                        next.y = hit.point.y;
                        gravity.velocity = 0.0f;
                    }
                    break;
                }
            }
            entities->Teleport(entity, next);
        }
    }
}

void RegisterCoreSystems(SystemScheduler& systems)
{
    systems.Add({ "Gravity", SystemPhase::PrePhysics, RunGravity });
}
