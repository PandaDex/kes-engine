#include "entity.h"
#include "collision_world.h"
#include "entity_property_utils.h"
#include "game_context.h"
#include "map_script.h"
#include "profiler.h"

void Entity::FireOutput(std::string_view output, Entity* activator, std::string_view value)
{
    if (game && game->mapScript)
        game->mapScript->FireOutput(*this, output, activator, value);
}

void Entity::Teleport(const Vector3& newPosition)
{
    Position = newPosition;
}

bool Entity::ApplyProperty(const std::string& name, const std::string& value)
{
    if (name == "UseGravity" || name == "GravityEnabled" || name == "Gravity")
    {
        gravityEnabled = entityprops::ParseBool(value, gravityEnabled);
        if (!gravityEnabled)
            verticalVelocity = 0.0f;
        return true;
    }

    return false;
}

bool Entity::ApplyRigidBodyProperty(RigidBodyDesc& desc, const std::string& name, const std::string& value)
{
    if (name == "Dynamic")
    {
        const bool dynamic = entityprops::ParseBool(value, desc.motion == ColliderMotion::Dynamic);
        desc.motion = dynamic ? ColliderMotion::Dynamic : ColliderMotion::Static;
        return true;
    }
    if (name == "Density")
    {
        desc.density = entityprops::ParseFloat(value, desc.density);
        return true;
    }
    if (name == "Friction")
    {
        desc.friction = entityprops::ParseFloat(value, desc.friction);
        return true;
    }
    if (name == "Restitution")
    {
        desc.restitution = entityprops::ParseFloat(value, desc.restitution);
        return true;
    }
    if (name == "RollingResistance")
    {
        desc.rollingResistance = entityprops::ParseFloat(value, desc.rollingResistance);
        return true;
    }
    if (name == "LinearDamping")
    {
        desc.linearDamping = entityprops::ParseFloat(value, desc.linearDamping);
        return true;
    }
    if (name == "AngularDamping")
    {
        desc.angularDamping = entityprops::ParseFloat(value, desc.angularDamping);
        return true;
    }
    if (name == "GravityScale")
    {
        desc.gravityScale = entityprops::ParseFloat(value, desc.gravityScale);
        return true;
    }
    if (name == "Bullet")
    {
        desc.bullet = entityprops::ParseBool(value, desc.bullet);
        return true;
    }
    if (name == "Buoyancy")
    {
        desc.buoyancy = entityprops::ParseFloat(value, desc.buoyancy);
        return true;
    }
    if (name == "WaterDrag")
    {
        desc.waterDrag = entityprops::ParseFloat(value, desc.waterDrag);
        return true;
    }
    // Lock keys use editor axes (Z up); the engine is Y up.
    if (name == "LockMoveX")
    {
        desc.lockX = entityprops::ParseBool(value, desc.lockX);
        return true;
    }
    if (name == "LockMoveY")
    {
        desc.lockZ = entityprops::ParseBool(value, desc.lockZ);
        return true;
    }
    if (name == "LockMoveZ")
    {
        desc.lockY = entityprops::ParseBool(value, desc.lockY);
        return true;
    }
    if (name == "LockRotation")
    {
        const std::string lock = entityprops::ParseString(value);
        desc.rotationLock = lock == "Fixed" ? RotationLock::Fixed
            : lock == "Yaw"                 ? RotationLock::SpinY
            : lock == "X"                   ? RotationLock::SpinX
            : lock == "Y"                   ? RotationLock::SpinZ
                                            : RotationLock::Free;
        return true;
    }
    return false;
}

void Entity::RunBuiltinPhysics(float fixedDt)
{
    KES_ZONE(PHYSICS, "Entity::RunBuiltinPhysics");
    if (!gravityEnabled || fixedDt <= 0.0f)
        return;

    verticalVelocity -= gravityAcceleration * fixedDt;

    Vector3 nextPosition = Position;
    nextPosition.y += verticalVelocity * fixedDt;

    if (game && game->collision && nextPosition.y <= Position.y)
    {
        RaycastQuery query = {};
        query.maxDistance = (Position.y - nextPosition.y) + 0.05f;
        query.includeTriggers = false;

        const Ray ray = { Position, { 0.0f, -1.0f, 0.0f } };
        std::vector<RaycastHit> hits;
        game->collision->RaycastAll(ray, hits, query);
        for (const RaycastHit& hit : hits)
        {
            if (OwnsCollider(hit.other))
                continue;
            if (hit.normal.y > 0.25f)
            {
                nextPosition.y = hit.point.y;
                verticalVelocity = 0.0f;
            }
            break;
        }
    }

    Teleport(nextPosition);
}
