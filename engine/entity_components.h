#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "collision_world.h"
#include "ecs_component.h"
#include "engine_types.h"
#include "guid.h"
#include "material.h"
#include "mesh.h"
#include "reflection.h"
#include "scene.h"

inline constexpr const char* kPlayerTag = "Player";

struct MapEntityGeometry
{
    Vector3 boundsMin;
    Vector3 boundsMax;
    struct Mesh
    {
        MeshHandle mesh = 0;
        MaterialHandle material = 0;
    };
    std::vector<Mesh> meshes;
    using Hull = ConvexCollider;
    std::vector<Hull> hulls;
};

struct TransformComponent
{
    K_COMPONENT(Transform)

    Vector3 position = {};
    Vector3 rotation = {};
};

struct EntityInfoComponent
{
    K_COMPONENT(EntityInfo)

    std::string className;
    Guid guid;
    std::vector<std::string> tags;

    bool HasTag(std::string_view tag) const;
    const char* GetName() const { return tags.empty() ? "<unnamed>" : tags.front().c_str(); }
};

struct MapGeometryComponent
{
    K_COMPONENT(MapGeometry)

    MapEntityGeometry geometry;
};

struct GravityComponent
{
    K_COMPONENT(Gravity)
    K_KEY(UseGravity, boolean, Hidden = 1, Aliases = "GravityEnabled, Gravity")

    bool enabled = false;
    float velocity = 0.0f;
    float acceleration = 18.0f;

    bool ApplyKey(std::string_view key, const std::string& value);
};

struct RigidBodyComponent
{
    K_COMPONENT(RigidBody)
    K_KEY(Dynamic, boolean, Hidden = 1)
    K_KEY(Density, float, Hidden = 1)
    K_KEY(Friction, float, Hidden = 1)
    K_KEY(Restitution, float, Hidden = 1)
    K_KEY(RollingResistance, float, Hidden = 1)
    K_KEY(LinearDamping, float, Hidden = 1)
    K_KEY(AngularDamping, float, Hidden = 1)
    K_KEY(GravityScale, float, Hidden = 1)
    K_KEY(Bullet, boolean, Hidden = 1)
    K_KEY(Buoyancy, float, Hidden = 1)
    K_KEY(WaterDrag, float, Hidden = 1)
    K_KEY(LockMoveX, boolean, Hidden = 1)
    K_KEY(LockMoveY, boolean, Hidden = 1)
    K_KEY(LockMoveZ, boolean, Hidden = 1)
    K_KEY(LockRotation, string, Hidden = 1)

    RigidBodyDesc desc = StaticDesc();
    uint32_t revision = 0;

    static RigidBodyDesc StaticDesc();
    bool IsDynamic() const { return desc.motion == ColliderMotion::Dynamic; }
    bool ApplyKey(std::string_view key, const std::string& value);
};

struct OcclusionComponent
{
    K_COMPONENT(Occlusion)
    K_KEY(Occluder, string, Hidden = 1)
    K_KEY(OcclusionCulled, boolean, Hidden = 1)

    OccluderMode occluder = OccluderMode::Auto;
    bool culled = true;

    bool ApplyKey(std::string_view key, const std::string& value);
};

class SystemScheduler;
void RegisterCoreSystems(SystemScheduler& systems);
