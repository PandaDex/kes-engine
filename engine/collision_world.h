#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "engine_types.h"

// Box3D stays an implementation detail of collision_world.cpp.

using ColliderHandle = uint32_t;

enum class ColliderType
{
    Box,
    Sphere,
    Capsule,
    Convex
};

// Kinematic moves where it is told and pushes dynamic bodies.
enum class ColliderMotion
{
    Static,
    Kinematic,
    Dynamic
};

// dot(normal, p) == dist, normal points outward.
struct CollisionPlane
{
    Vector3 normal = { 0.0f, 1.0f, 0.0f };
    float dist = 0.0f;
};

struct ConvexCollider
{
    std::vector<CollisionPlane> planes;
    Vector3 boundsMin = {};
    Vector3 boundsMax = {};
};

// Box uses halfExtents, Sphere radius, Capsule radius and halfHeight along its local Y.
struct RigidShape
{
    ColliderType type = ColliderType::Box;
    Vector3 center = {};
    float rotation[4] = { 0.0f, 0.0f, 0.0f, 1.0f }; // quaternion x, y, z, w
    Vector3 halfExtents = { 0.5f, 0.5f, 0.5f };
    float radius = 0.5f;
    float halfHeight = 0.5f;
};

enum class RotationLock
{
    Free,
    Fixed,
    SpinX,
    SpinY,
    SpinZ
};

struct RigidBodyDesc
{
    ColliderMotion motion = ColliderMotion::Dynamic;
    Vector3 position = {};
    Vector3 rotation = {};
    float density = 500.0f;
    float friction = 0.6f;
    float restitution = 0.0f;
    float rollingResistance = 0.1f; // spheres: without it they roll forever on a flat floor
    float linearDamping = 0.0f;
    float angularDamping = 0.0f;
    float gravityScale = 1.0f;
    bool bullet = false;
    bool lockX = false;
    bool lockY = false;
    bool lockZ = false;
    RotationLock rotationLock = RotationLock::Free;
    float buoyancy = 1.0f;
    float waterDrag = 1.0f;
};

using WaterHandle = uint32_t;
using JointHandle = uint32_t;

// Joint frames are body-local rotations that coincide in the rest pose; the cone is around frame A's z axis.
struct BallJointDesc
{
    Vector3 pivot = {};
    float frameA[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float frameB[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float coneAngle = 0.8f;
    float twistLower = -0.5f;
    float twistUpper = 0.5f;
};

struct WaterVolumeDesc
{
    Vector3 boundsMin = {};
    Vector3 boundsMax = {};
    float density = 1000.0f;
    float linearDrag = 2.0f;
    float angularDrag = 1.0f;
    Vector3 flow = {};
    float waveHeight = 0.0f;
    float waveLength = 8.0f;
    float waveSpeed = 1.0f;
    Vector3 waveDirection = { 1.0f, 0.0f, 0.0f };
};

enum class WaterEventType
{
    Enter,
    Exit,
    Wake
};

struct WaterEvent
{
    WaterEventType type = WaterEventType::Enter;
    ColliderHandle body = 0;
    Vector3 position = {};
    Vector3 velocity = {};
    float size = 0.0f;
    float submerged = 0.0f;
};

struct WaterSample
{
    bool inside = false;
    WaterHandle water = 0;
    float surfaceHeight = 0.0f;
    float depth = 0.0f;
    Vector3 flow = {};
    float density = 0.0f;
};

struct CollisionHit
{
    bool hit = false;
    ColliderHandle other = 0;
    Vector3 normal = {}; // surface normal at the contact, facing the moving shape
    float fraction = 1.0f;
};

struct Ray
{
    Vector3 origin = {};
    Vector3 direction = { 0.0f, 0.0f, 1.0f };
};

struct RaycastQuery
{
    float maxDistance = 1000.0f;
    ColliderHandle ignore = 0;
    bool includeTriggers = false;
};

struct RaycastHit
{
    bool hit = false;
    ColliderHandle other = 0;
    ColliderType type = ColliderType::Box;
    Vector3 point = {};
    Vector3 normal = {};
    float distance = 0.0f;
};

class CollisionWorld
{
public:
    CollisionWorld();
    ~CollisionWorld();
    CollisionWorld(const CollisionWorld&) = delete;
    CollisionWorld& operator=(const CollisionWorld&) = delete;

    ColliderHandle AddBox(const Vector3& position, const Vector3& halfExtents, bool isTrigger = false, const Vector3& offset = {});
    ColliderHandle AddSphere(const Vector3& position, float radius, bool isTrigger = false, const Vector3& offset = {});
    // A character's capsule is Kinematic so it pushes dynamic bodies.
    ColliderHandle AddCapsule(const Vector3& position, float radius, float halfHeight, bool isTrigger = false,
        const Vector3& offset = {}, ColliderMotion motion = ColliderMotion::Static);
    ColliderHandle AddConvex(const Vector3& position, const std::vector<CollisionPlane>& planes,
        const Vector3& boundsMin, const Vector3& boundsMax, bool isTrigger = false);

    ColliderHandle AddRigidHulls(const std::vector<ConvexCollider>& hulls, const RigidBodyDesc& desc);
    ColliderHandle AddRigidBox(const Vector3& halfExtents, const Vector3& offset, const RigidBodyDesc& desc);
    ColliderHandle AddRigidSphere(float radius, const Vector3& offset, const RigidBodyDesc& desc);
    ColliderHandle AddRigidShapes(const std::vector<RigidShape>& shapes, const RigidBodyDesc& desc);

    bool Remove(ColliderHandle handle);
    bool Exists(ColliderHandle handle) const;
    void SetActive(ColliderHandle handle, bool active);
    bool GetMotion(ColliderHandle handle, ColliderMotion& outMotion) const;
    // Keeps the velocity when becoming dynamic, so a kinematic body carries its motion over.
    void SetMotion(ColliderHandle handle, ColliderMotion motion);
    void SetDamping(ColliderHandle handle, float linear, float angular);
    // Bodies sharing a group never collide with each other; 0 removes it.
    int AllocateCollisionGroup();
    void SetCollisionGroup(ColliderHandle handle, int group);

    JointHandle AddBallJoint(ColliderHandle a, ColliderHandle b, const BallJointDesc& desc);
    JointHandle AddWeldJoint(ColliderHandle a, ColliderHandle b);
    void RemoveJoint(JointHandle handle);

    void SetPosition(ColliderHandle handle, const Vector3& position);
    // Reaches `position` over `timeStep` at a velocity, so it pushes what it meets.
    void SetTargetPosition(ColliderHandle handle, const Vector3& position, float timeStep);
    // parent is a position and Euler rotation (as on entities), local a position and quaternion.
    void SetTargetPose(ColliderHandle handle, const Vector3& parentPosition, const Vector3& parentRotation,
        const Vector3& localPosition, const float localRotation[4], float timeStep);
    Vector3 GetWorldPosition(ColliderHandle handle) const;

    void Step(float timeStep);
    bool GetBodyPose(ColliderHandle handle, float alpha, Vector3& outPosition, Vector3& outRotation) const;
    bool GetBodyTransform(ColliderHandle handle, float alpha, Vector3& outPosition, float outRotation[4]) const;
    void ApplyImpulse(ColliderHandle handle, const Vector3& impulse);
    void ApplyForce(ColliderHandle handle, const Vector3& force);
    void SetLinearVelocity(ColliderHandle handle, const Vector3& velocity);
    Vector3 GetLinearVelocity(ColliderHandle handle) const;

    bool CheckBox(const Vector3& position, const Vector3& halfExtents, ColliderHandle ignore = 0) const;
    bool CheckSphere(const Vector3& position, float radius, ColliderHandle ignore = 0) const;
    bool CheckCapsule(const Vector3& position, float radius, float halfHeight, ColliderHandle ignore = 0) const;
    size_t OverlapBox(const Vector3& position, const Vector3& halfExtents, std::vector<ColliderHandle>& outColliders) const;

    CollisionHit SweepCapsule(const Vector3& from, const Vector3& to, float radius, float halfHeight, ColliderHandle ignore = 0) const;
    // Rays starting inside a shape hit it at distance 0.
    bool Raycast(const Ray& ray, RaycastHit& outHit, const RaycastQuery& query = {}) const;
    std::size_t RaycastAll(const Ray& ray, std::vector<RaycastHit>& outHits, const RaycastQuery& query = {}) const;

    // Dynamic bodies don't stop the capsule; its kinematic body pushes them.
    Vector3 MoveCapsule(const Vector3& position, const Vector3& delta, float radius, float halfHeight, ColliderHandle ignore = 0) const;

    WaterHandle AddWaterVolume(const WaterVolumeDesc& desc);
    void SetWaterVolume(WaterHandle handle, const WaterVolumeDesc& desc);
    void SetWaterVolumeActive(WaterHandle handle, bool active);
    bool RemoveWaterVolume(WaterHandle handle);
    size_t DrainWaterEvents(WaterHandle handle, std::vector<WaterEvent>& outEvents);
    WaterSample SampleWater(const Vector3& point) const;
    float GetSubmergedFraction(ColliderHandle handle) const;
    void SetWaterResponse(ColliderHandle handle, float buoyancy, float waterDrag);

    // Takes effect at the next Clear.
    static void SetDefaultWorkerCount(int count);
    int GetWorkerCount() const;
    double GetSimulationTime() const;

    void Clear();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
