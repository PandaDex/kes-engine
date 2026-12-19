#include "collision_world.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <box3d/box3d.h>
#include "logger.h"
#include "profiler.h"

namespace
{
    // A shape only matches a query when its mask has the query's category, so triggers accept kCategoryQuery only.
    constexpr uint64_t kCategorySolid = 1u << 0;
    constexpr uint64_t kCategoryDynamic = 1u << 1;
    constexpr uint64_t kCategoryTrigger = 1u << 2;
    constexpr uint64_t kCategoryQuery = 1u << 3;

    constexpr int kSubStepCount = 4;
    constexpr float kGravity = -9.81f;
    constexpr float kMinHalfExtent = 0.005f; // Box3D rejects degenerate shapes
    constexpr float kDynamicPushLimit = 0.02f; // how far a dynamic body may push the mover per solve
    constexpr int kMaxMoverPlanes = 32;
    constexpr int kMaxMoverIterations = 5;
    constexpr int kCapsuleWaterSamples = 5;
    constexpr float kWakeInterval = 0.12f;
    constexpr float kWakeSpeed = 0.2f;
    constexpr size_t kMaxWaterEvents = 256;
    constexpr float kPi = 3.14159265359f;

    int DefaultWorkerCount()
    {
        // Box3D gains little from hyper-threads.
        const unsigned threads = std::thread::hardware_concurrency();
        return std::clamp(static_cast<int>(threads / 2), 1, 4);
    }
    int g_defaultWorkerCount = DefaultWorkerCount();

    float SphereVolume(float radius)
    {
        return 4.0f / 3.0f * kPi * radius * radius * radius;
    }

    float SubmergedSphere(const b3Vec3& center, float radius, float surface, float& outCentroidY)
    {
        const float h = ClampFloat(surface - (center.y - radius), 0.0f, 2.0f * radius);
        if (h <= 0.0f)
            return 0.0f;
        const float volume = kPi * h * h * (3.0f * radius - h) / 3.0f;
        const float b = 2.0f * radius - h;
        outCentroidY = center.y - 3.0f * b * b / (4.0f * (3.0f * radius - h));
        return volume;
    }

    // Tetrahedra fanned from a point on the surface, so the waterline face adds nothing.
    float SubmergedHull(const b3HullData* hull, const std::vector<b3Vec3>& points, float surface, b3Vec3& outCentroid)
    {
        const b3HullHalfEdge* edges = b3GetHullEdges(hull);
        const b3HullFace* faces = b3GetHullFaces(hull);
        b3Vec3 reference = { 0.0f, surface, 0.0f };
        for (const b3Vec3& p : points)
        {
            reference.x += p.x;
            reference.z += p.z;
        }
        reference.x /= static_cast<float>(points.size());
        reference.z /= static_cast<float>(points.size());

        float volume = 0.0f;
        b3Vec3 moment = { 0.0f, 0.0f, 0.0f };
        const auto addTriangle = [&](const b3Vec3& a, const b3Vec3& b, const b3Vec3& c)
        {
            const b3Vec3 e1 = b3Sub(a, reference), e2 = b3Sub(b, reference), e3 = b3Sub(c, reference);
            const float v = b3Dot(e1, b3Cross(e2, e3)) / 6.0f;
            volume += v;
            moment = b3MulAdd(moment, v * 0.25f, b3Add(b3Add(reference, a), b3Add(b, c)));
        };

        b3Vec3 polygon[64];
        b3Vec3 clipped[66];
        for (int f = 0; f < hull->faceCount; ++f)
        {
            int count = 0;
            int edge = faces[f].edge;
            do
            {
                polygon[count++] = points[edges[edge].origin];
                edge = edges[edge].next;
            } while (edge != faces[f].edge && count < 64);

            int clippedCount = 0;
            for (int i = 0; i < count; ++i)
            {
                const b3Vec3& a = polygon[i];
                const b3Vec3& b = polygon[(i + 1) % count];
                const bool aIn = a.y <= surface, bIn = b.y <= surface;
                if (aIn)
                    clipped[clippedCount++] = a;
                if (aIn != bIn)
                {
                    const float t = (surface - a.y) / (b.y - a.y);
                    clipped[clippedCount++] = b3Lerp(a, b, t);
                }
            }
            for (int i = 1; i + 1 < clippedCount; ++i)
                addTriangle(clipped[0], clipped[i], clipped[i + 1]);
        }

        if (std::fabs(volume) <= 1e-9f)
            return 0.0f;
        outCentroid = b3MulSV(1.0f / volume, moment);
        return std::fabs(volume);
    }
    struct Pose
    {
        b3Pos position = {};
        b3Quat rotation = b3Quat_identity;
    };

    b3Vec3 ToB3(const Vector3& v)
    {
        return { v.x, v.y, v.z };
    }
    Vector3 FromB3(b3Vec3 v)
    {
        return { v.x, v.y, v.z };
    }

    // Entity rotations are applied X, then Y, then Z (render::TransformToMatrix).
    b3Quat QuatFromEuler(const Vector3& euler)
    {
        const float cx = std::cos(euler.x * 0.5f), sx = std::sin(euler.x * 0.5f);
        const float cy = std::cos(euler.y * 0.5f), sy = std::sin(euler.y * 0.5f);
        const float cz = std::cos(euler.z * 0.5f), sz = std::sin(euler.z * 0.5f);
        b3Quat q;
        q.v.x = cz * cy * sx - sz * sy * cx;
        q.v.y = cz * sy * cx + sz * cy * sx;
        q.v.z = sz * cy * cx - cz * sy * sx;
        q.s = cz * cy * cx + sz * sy * sx;
        return q;
    }

    Vector3 EulerFromQuat(b3Quat q)
    {
        const float x = q.v.x, y = q.v.y, z = q.v.z, w = q.s;
        const float m00 = 1.0f - 2.0f * (y * y + z * z);
        const float m10 = 2.0f * (x * y + z * w);
        const float m20 = 2.0f * (x * z - y * w);
        const float m21 = 2.0f * (y * z + x * w);
        const float m22 = 1.0f - 2.0f * (x * x + y * y);
        const float yaw = std::asin(ClampFloat(-m20, -1.0f, 1.0f));
        if (std::fabs(m20) > 0.9999f)
        {
            // Gimbal lock: X and Z turn about the same axis, so Z takes all of it.
            const float m01 = 2.0f * (x * y - z * w);
            const float m11 = 1.0f - 2.0f * (x * x + z * z);
            return { 0.0f, yaw, std::atan2(-m01, m11) };
        }
        return { std::atan2(m21, m22), yaw, std::atan2(m10, m00) };
    }

    b3Quat BlendQuat(b3Quat from, b3Quat to, float t)
    {
        const float dot = from.v.x * to.v.x + from.v.y * to.v.y + from.v.z * to.v.z + from.s * to.s;
        const float sign = dot < 0.0f ? -1.0f : 1.0f;
        b3Quat q;
        q.v.x = from.v.x + (to.v.x * sign - from.v.x) * t;
        q.v.y = from.v.y + (to.v.y * sign - from.v.y) * t;
        q.v.z = from.v.z + (to.v.z * sign - from.v.z) * t;
        q.s = from.s + (to.s * sign - from.s) * t;
        const float length = std::sqrt(q.v.x * q.v.x + q.v.y * q.v.y + q.v.z * q.v.z + q.s * q.s);
        if (length <= 1e-6f)
            return to;
        q.v.x /= length;
        q.v.y /= length;
        q.v.z /= length;
        q.s /= length;
        return q;
    }

    ColliderHandle HandleOf(b3ShapeId shape)
    {
        return static_cast<ColliderHandle>(reinterpret_cast<uintptr_t>(b3Shape_GetUserData(shape)));
    }

    b3QueryFilter MakeQueryFilter(bool includeTriggers)
    {
        b3QueryFilter filter = b3DefaultQueryFilter();
        filter.categoryBits = kCategoryQuery;
        filter.maskBits = kCategorySolid | kCategoryDynamic | (includeTriggers ? kCategoryTrigger : 0u);
        return filter;
    }

    std::vector<b3Vec3> HullPointsFromPlanes(const std::vector<CollisionPlane>& planes)
    {
        struct Plane
        {
            double x, y, z, d;
        };
        std::vector<Plane> p;
        p.reserve(planes.size());
        for (const CollisionPlane& plane : planes)
            p.push_back({ plane.normal.x, plane.normal.y, plane.normal.z, plane.dist });

        std::vector<b3Vec3> points;
        const size_t count = p.size();
        for (size_t i = 0; i < count; ++i)
        {
            for (size_t j = i + 1; j < count; ++j)
            {
                const double cx = p[i].y * p[j].z - p[i].z * p[j].y;
                const double cy = p[i].z * p[j].x - p[i].x * p[j].z;
                const double cz = p[i].x * p[j].y - p[i].y * p[j].x;
                for (size_t k = j + 1; k < count; ++k)
                {
                    const double det = cx * p[k].x + cy * p[k].y + cz * p[k].z;
                    if (std::fabs(det) < 1e-9)
                        continue;

                    // Cramer's rule: (d_i (n_j x n_k) + d_j (n_k x n_i) + d_k (n_i x n_j)) / det
                    const double jkx = p[j].y * p[k].z - p[j].z * p[k].y;
                    const double jky = p[j].z * p[k].x - p[j].x * p[k].z;
                    const double jkz = p[j].x * p[k].y - p[j].y * p[k].x;
                    const double kix = p[k].y * p[i].z - p[k].z * p[i].y;
                    const double kiy = p[k].z * p[i].x - p[k].x * p[i].z;
                    const double kiz = p[k].x * p[i].y - p[k].y * p[i].x;
                    const double x = (p[i].d * jkx + p[j].d * kix + p[k].d * cx) / det;
                    const double y = (p[i].d * jky + p[j].d * kiy + p[k].d * cy) / det;
                    const double z = (p[i].d * jkz + p[j].d * kiz + p[k].d * cz) / det;

                    bool inside = true;
                    for (const Plane& plane : p)
                    {
                        if (plane.x * x + plane.y * y + plane.z * z - plane.d > 1e-4)
                        {
                            inside = false;
                            break;
                        }
                    }
                    if (!inside)
                        continue;

                    const b3Vec3 point = { static_cast<float>(x), static_cast<float>(y), static_cast<float>(z) };
                    const bool duplicate = std::any_of(points.begin(), points.end(), [&point](const b3Vec3& other)
                        { return std::fabs(other.x - point.x) + std::fabs(other.y - point.y) + std::fabs(other.z - point.z) < 1e-4f; });
                    if (!duplicate)
                        points.push_back(point);
                }
            }
        }
        return points;
    }

    struct CapsuleProxy
    {
        b3Vec3 points[2];
        b3ShapeProxy proxy;

        CapsuleProxy(float radius, float halfHeight)
        {
            points[0] = { 0.0f, -halfHeight, 0.0f };
            points[1] = { 0.0f, halfHeight, 0.0f };
            proxy = { points, 2, radius };
        }
    };

    struct OverlapContext
    {
        ColliderHandle ignore = 0;
        bool found = false;
        ColliderHandle first = 0;
        b3ShapeId shape = {};
    };

    bool OverlapCallback(b3ShapeId shape, void* context)
    {
        auto* overlap = static_cast<OverlapContext*>(context);
        const ColliderHandle handle = HandleOf(shape);
        if (handle == overlap->ignore)
            return true;
        overlap->found = true;
        overlap->first = handle;
        overlap->shape = shape;
        return false;
    }

    bool CollectOverlapCallback(b3ShapeId shape, void* context)
    {
        auto* out = static_cast<std::vector<ColliderHandle>*>(context);
        const ColliderHandle handle = HandleOf(shape);
        if (handle != 0 && std::find(out->begin(), out->end(), handle) == out->end())
            out->push_back(handle);
        return true;
    }

    struct ClosestCastContext
    {
        ColliderHandle ignore = 0;
        bool found = false;
        float fraction = 1.0f;
        ColliderHandle other = 0;
        Vector3 point = {};
        Vector3 normal = {};
    };

    float ClosestCastCallback(b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* context)
    {
        auto* cast = static_cast<ClosestCastContext*>(context);
        const ColliderHandle handle = HandleOf(shape);
        if (handle == cast->ignore)
            return -1.0f;
        if (!cast->found || fraction < cast->fraction)
        {
            cast->found = true;
            cast->fraction = fraction;
            cast->other = handle;
            cast->point = FromB3(point);
            cast->normal = FromB3(normal);
        }
        return fraction;
    }
}

struct CollisionWorld::Impl
{
    struct Entry
    {
        b3BodyId body = {};
        ColliderType type = ColliderType::Box;
        ColliderMotion motion = ColliderMotion::Static;
        Vector3 offset = {};
        Pose previous;
        Pose current;
        b3JointId lock = b3_nullJointId;
        bool lockAxes[3] = {};
        RotationLock rotationLock = RotationLock::Free;
        float buoyancy = 1.0f;
        float waterDrag = 1.0f;
        float submerged = 0.0f;
        bool inWater = false;
        float wakeTimer = 0.0f;
        Vector3 surfacePoint = {};
        WaterHandle water = 0;
    };

    struct Water
    {
        WaterVolumeDesc desc;
        bool active = true;
    };

    b3WorldId world = {};
    std::unordered_map<ColliderHandle, Entry> entries;
    std::vector<ColliderHandle> dynamicBodies;
    ColliderHandle nextHandle = 1;
    std::unordered_map<WaterHandle, Water> waters;
    WaterHandle nextWater = 1;
    b3BodyId lockGround = b3_nullBodyId;
    std::unordered_map<JointHandle, b3JointId> joints;
    JointHandle nextJoint = 1;
    int nextGroup = 1;
    double time = 0.0;
    int workerCount = 1;

    struct BodyWater
    {
        float submergedVolume = 0.0f;
        float volume = 0.0f;
        float angularDrag = 0.0f;
        bool wake = false;
        WaterHandle water = 0;
        Vector3 flow = {};
        float surface = 0.0f;
        b3AABB bounds = {};
        bool kinematic = false;
        float dragTotal = 0.0f;
    };
    struct DragSample
    {
        ColliderHandle body = 0;
        b3Pos point = {};
        b3Vec3 relative = {};
        float drag = 0.0f;
        bool wake = false;
    };
    std::vector<DragSample> dragSamples;
    std::unordered_map<WaterHandle, std::vector<WaterEvent>> waterEvents;
    std::vector<ColliderHandle> wetLastStep;
    std::vector<b3ShapeId> waterShapes;
    std::unordered_set<uint64_t> wetShapes;
    std::unordered_map<ColliderHandle, BodyWater> wetBodies;
    std::vector<b3Vec3> hullPoints;

    void CreateWorld()
    {
        b3WorldDef def = b3DefaultWorldDef();
        def.gravity = { 0.0f, kGravity, 0.0f };
        workerCount = std::clamp(g_defaultWorkerCount, 1, 64);
        def.workerCount = static_cast<uint32_t>(workerCount);
        world = b3CreateWorld(&def);
        lockGround = b3_nullBodyId;
        time = 0.0;
    }

    float SurfaceHeight(const WaterVolumeDesc& desc, float x, float z) const
    {
        if (desc.waveHeight <= 0.0f || desc.waveLength <= 0.0f)
            return desc.boundsMax.y;
        Vector3 direction = { desc.waveDirection.x, 0.0f, desc.waveDirection.z };
        direction = Vector3LengthSq(direction) > 1e-6f ? Vector3Normalize(direction) : Vector3{ 1.0f, 0.0f, 0.0f };
        const float k = 2.0f * kPi / desc.waveLength;
        const float phase = k * (direction.x * x + direction.z * z) - k * desc.waveSpeed * static_cast<float>(time);
        return desc.boundsMax.y + 0.5f * desc.waveHeight * std::sin(phase);
    }

    void ApplyLocks(ColliderHandle handle, const RigidBodyDesc& desc)
    {
        Entry& entry = entries[handle];
        entry.lockAxes[0] = desc.lockX;
        entry.lockAxes[1] = desc.lockY;
        entry.lockAxes[2] = desc.lockZ;
        entry.rotationLock = desc.rotationLock;
        entry.buoyancy = std::max(desc.buoyancy, 0.0f);
        entry.waterDrag = std::max(desc.waterDrag, 0.0f);
        if (desc.motion == ColliderMotion::Dynamic)
            CreateLockJoint(entry);
    }

    // Box3D locks rotation to the joint frame's z axis, so the frame turns that axis onto the
    // free world axis and the linear locks follow the frame axes that land on each world axis.
    void CreateLockJoint(Entry& entry)
    {
        if (B3_IS_NON_NULL(entry.lock))
        {
            b3DestroyJoint(entry.lock, false);
            entry.lock = b3_nullJointId;
        }
        b3Body_SetFixedRotation(entry.body, entry.rotationLock == RotationLock::Fixed);

        b3MotionLockJointDef def = b3DefaultMotionLockJointDef();
        def.lockLinearX = entry.lockAxes[0];
        def.lockLinearY = entry.lockAxes[1];
        def.lockLinearZ = entry.lockAxes[2];
        b3Quat frame = b3Quat_identity;
        if (entry.rotationLock == RotationLock::SpinX)
        {
            def.lockAngularXY = true;
            frame = b3MakeQuatFromAxisAngle(b3Vec3_axisY, 0.5f * kPi);
            def.lockLinearX = entry.lockAxes[2];
            def.lockLinearZ = entry.lockAxes[0];
        }
        else if (entry.rotationLock == RotationLock::SpinY)
        {
            def.lockAngularXY = true;
            frame = b3MakeQuatFromAxisAngle(b3Vec3_axisX, -0.5f * kPi);
            def.lockLinearY = entry.lockAxes[2];
            def.lockLinearZ = entry.lockAxes[1];
        }
        else if (entry.rotationLock == RotationLock::SpinZ)
        {
            def.lockAngularXY = true;
        }
        if (!def.lockLinearX && !def.lockLinearY && !def.lockLinearZ && !def.lockAngularXY)
            return;

        if (B3_IS_NULL(lockGround))
        {
            b3BodyDef groundDef = b3DefaultBodyDef();
            lockGround = b3CreateBody(world, &groundDef);
        }
        def.base.bodyIdA = lockGround;
        def.base.bodyIdB = entry.body;
        def.base.localFrameA.q = frame;
        def.base.localFrameA.p = b3Body_GetLocalPoint(lockGround, b3Body_GetWorldCenter(entry.body));
        def.base.localFrameB.q = b3InvMulQuat(b3Body_GetRotation(entry.body), frame);
        def.base.localFrameB.p = b3Body_GetLocalCenter(entry.body);
        def.base.collideConnected = true;
        entry.lock = b3CreateMotionLockJoint(world, &def);
    }

    // Sleeping bodies don't notice water going away or changing.
    void WakeBodiesIn(const WaterVolumeDesc& desc)
    {
        b3QueryFilter filter = b3DefaultQueryFilter();
        filter.categoryBits = kCategoryQuery;
        filter.maskBits = kCategoryDynamic;
        const float crest = 0.5f * std::max(desc.waveHeight, 0.0f);
        const b3AABB box = { { desc.boundsMin.x, desc.boundsMin.y, desc.boundsMin.z },
            { desc.boundsMax.x, desc.boundsMax.y + crest, desc.boundsMax.z } };
        const auto wake = [](b3ShapeId shape, void*) -> bool
        {
            b3Body_SetAwake(b3Shape_GetBody(shape), true);
            return true;
        };
        b3World_OverlapAABB(world, box, filter, wake, nullptr);
    }

    // Volume of the shape below `height`, its centroid, and the shape's whole volume.
    float SubmergedBelow(b3ShapeId shape, const b3WorldTransform& transform, float height, float& volume, b3Vec3& centroid)
    {
        const b3Vec3 bodyPosition = b3ToVec3(transform.p);
        float submerged = 0.0f;
        volume = 0.0f;
        centroid = {};
        switch (b3Shape_GetType(shape))
        {
        case b3_sphereShape:
        {
            const b3Sphere sphere = b3Shape_GetSphere(shape);
            const b3Vec3 center = b3Add(bodyPosition, b3RotateVector(transform.q, sphere.center));
            volume = SphereVolume(sphere.radius);
            float y = center.y;
            submerged = SubmergedSphere(center, sphere.radius, height, y);
            centroid = { center.x, y, center.z };
            break;
        }
        case b3_capsuleShape:
        {
            // Spheres along the axis, each standing for an equal share of the volume.
            const b3Capsule capsule = b3Shape_GetCapsule(shape);
            const b3Vec3 a = b3Add(bodyPosition, b3RotateVector(transform.q, capsule.center1));
            const b3Vec3 b = b3Add(bodyPosition, b3RotateVector(transform.q, capsule.center2));
            const float r = capsule.radius;
            volume = kPi * r * r * b3Length(b3Sub(b, a)) + SphereVolume(r);
            const float share = volume / (kCapsuleWaterSamples * SphereVolume(r));
            b3Vec3 moment = {};
            for (int i = 0; i < kCapsuleWaterSamples; ++i)
            {
                const b3Vec3 c = b3Lerp(a, b, (i + 0.5f) / kCapsuleWaterSamples);
                float y = c.y;
                const float v = SubmergedSphere(c, r, height, y) * share;
                submerged += v;
                moment = b3MulAdd(moment, v, b3Vec3{ c.x, y, c.z });
            }
            if (submerged > 0.0f)
                centroid = b3MulSV(1.0f / submerged, moment);
            break;
        }
        case b3_hullShape:
        {
            const b3HullData* hull = b3Shape_GetHull(shape);
            const b3Vec3* local = b3GetHullPoints(hull);
            hullPoints.resize(static_cast<size_t>(hull->vertexCount));
            bool allUnder = true;
            for (int i = 0; i < hull->vertexCount; ++i)
            {
                hullPoints[i] = b3Add(bodyPosition, b3RotateVector(transform.q, local[i]));
                allUnder = allUnder && hullPoints[i].y <= height;
            }
            volume = hull->volume;
            if (allUnder)
            {
                submerged = volume;
                centroid = b3Add(bodyPosition, b3RotateVector(transform.q, hull->center));
            }
            else
            {
                submerged = std::min(SubmergedHull(hull, hullPoints, height, centroid), volume);
            }
            break;
        }
        default:
            return 0.0f;
        }
        return submerged;
    }

    void ApplyWater(float timeStep)
    {
        KES_ZONE(PHYSICS, "CollisionWorld::ApplyWater");
        for (ColliderHandle handle : dynamicBodies)
            entries[handle].submerged = 0.0f;

        wetShapes.clear();
        wetBodies.clear();
        dragSamples.clear();
        const float maxDrag = 0.5f / timeStep;
        b3QueryFilter filter = b3DefaultQueryFilter();
        filter.categoryBits = kCategoryQuery;
        filter.maskBits = kCategoryDynamic | kCategorySolid;
        const float gravity = -kGravity;

        for (const auto& [waterHandle, water] : waters)
        {
            if (!water.active)
                continue;
            const WaterVolumeDesc& desc = water.desc;
            const float crest = 0.5f * std::max(desc.waveHeight, 0.0f);
            const b3AABB box = { { desc.boundsMin.x, desc.boundsMin.y, desc.boundsMin.z },
                { desc.boundsMax.x, desc.boundsMax.y + crest, desc.boundsMax.z } };
            waterShapes.clear();
            const auto collect = [](b3ShapeId shape, void* context) -> bool
            {
                static_cast<std::vector<b3ShapeId>*>(context)->push_back(shape);
                return true;
            };
            b3World_OverlapAABB(world, box, filter, collect, &waterShapes);

            const bool moving = desc.waveHeight > 0.0f || Vector3LengthSq(desc.flow) > 0.0f;
            for (b3ShapeId shape : waterShapes)
            {
                if (wetShapes.count(b3StoreShapeId(shape)))
                    continue;
                Entry* entry = Find(HandleOf(shape));
                if (!entry || entry->motion == ColliderMotion::Static)
                    continue;

                const b3AABB bounds = b3Shape_GetAABB(shape);
                const float cx = 0.5f * (bounds.lowerBound.x + bounds.upperBound.x);
                const float cz = 0.5f * (bounds.lowerBound.z + bounds.upperBound.z);
                if (cx < desc.boundsMin.x || cx > desc.boundsMax.x || cz < desc.boundsMin.z || cz > desc.boundsMax.z)
                    continue;
                const float surface = SurfaceHeight(desc, cx, cz);
                if (bounds.lowerBound.y >= surface)
                    continue;
                wetShapes.insert(b3StoreShapeId(shape));

                BodyWater& wet = wetBodies[HandleOf(shape)];
                if (wet.water == 0)
                {
                    wet.water = waterHandle;
                    wet.flow = desc.flow;
                    wet.surface = surface;
                    wet.bounds = bounds;
                    wet.kinematic = entry->motion == ColliderMotion::Kinematic;
                }
                else
                {
                    wet.bounds = b3AABB_Union(wet.bounds, bounds);
                }
                if (entry->motion != ColliderMotion::Dynamic)
                    continue;

                const b3WorldTransform transform = b3Body_GetTransform(entry->body);
                float volume = 0.0f;
                b3Vec3 centroid = {};
                float submerged = SubmergedBelow(shape, transform, surface, volume, centroid);
                if (submerged > 0.0f && bounds.lowerBound.y < desc.boundsMin.y)
                {
                    float ignored = 0.0f;
                    b3Vec3 low = {};
                    const float below = SubmergedBelow(shape, transform, desc.boundsMin.y, ignored, low);
                    const float inside = submerged - below;
                    if (below > 0.0f && inside > 1e-9f)
                        centroid = b3MulSV(1.0f / inside, b3Sub(b3MulSV(submerged, centroid), b3MulSV(below, low)));
                    submerged = std::max(inside, 0.0f);
                }
                if (submerged <= 0.0f || volume <= 0.0f)
                    continue;

                // Drag scales with displaced water so any density settles alike; the per-body overshoot cap comes after all shapes.
                const bool wake = moving || b3Body_IsAwake(entry->body);
                const b3Pos point = b3ToPos(centroid);
                const b3Vec3 lift = { 0.0f, desc.density * submerged * gravity * entry->buoyancy, 0.0f };
                b3Body_ApplyForce(entry->body, lift, point, wake);
                DragSample sample;
                sample.body = HandleOf(shape);
                sample.point = point;
                sample.relative = b3Sub(b3Body_GetWorldPointVelocity(entry->body, point), ToB3(desc.flow));
                sample.drag = desc.linearDrag * entry->waterDrag * desc.density * submerged;
                sample.wake = wake;
                dragSamples.push_back(sample);

                wet.dragTotal += sample.drag;
                wet.submergedVolume += submerged;
                wet.angularDrag = std::max(wet.angularDrag, desc.angularDrag);
                wet.wake = wet.wake || wake;
            }
        }

        for (const DragSample& sample : dragSamples)
        {
            const BodyWater& wet = wetBodies[sample.body];
            const b3BodyId body = entries[sample.body].body;
            const float budget = b3Body_GetMass(body) * maxDrag;
            const float scale = wet.dragTotal > budget ? budget / wet.dragTotal : 1.0f;
            b3Body_ApplyForce(body, b3MulSV(-sample.drag * scale, sample.relative), sample.point, sample.wake);
        }

        for (auto& [handle, wet] : wetBodies)
        {
            Entry& entry = entries[handle];
            if (entry.motion != ColliderMotion::Dynamic)
                continue;
            float volume = 0.0f;
            b3ShapeId shapes[64];
            const int count = b3Body_GetShapes(entry.body, shapes, 64);
            for (int i = 0; i < count; ++i)
            {
                const b3MassData mass = b3Shape_ComputeMassData(shapes[i]);
                const float density = b3Shape_GetDensity(shapes[i]);
                volume += density > 0.0f ? mass.mass / density : 0.0f;
            }
            entry.submerged = volume > 0.0f ? ClampFloat(wet.submergedVolume / volume, 0.0f, 1.0f) : 0.0f;
            if (!wet.wake)
                continue;
            const float damping = wet.angularDrag * entry.waterDrag * entry.submerged * timeStep;
            if (damping > 0.0f)
                b3Body_SetAngularVelocity(entry.body, b3MulSV(1.0f / (1.0f + damping), b3Body_GetAngularVelocity(entry.body)));
        }
        RaiseWaterEvents(timeStep);
    }

    void PushWaterEvent(WaterHandle water, const WaterEvent& event)
    {
        std::vector<WaterEvent>& events = waterEvents[water];
        if (events.size() >= kMaxWaterEvents)
            events.erase(events.begin());
        events.push_back(event);
    }

    void RaiseWaterEvents(float timeStep)
    {
        for (const auto& [handle, wet] : wetBodies)
        {
            Entry& entry = entries[handle];
            const b3AABB& b = wet.bounds;
            const float height = std::max(b.upperBound.y - b.lowerBound.y, 1e-3f);
            WaterEvent event;
            event.body = handle;
            event.position = { 0.5f * (b.lowerBound.x + b.upperBound.x), wet.surface, 0.5f * (b.lowerBound.z + b.upperBound.z) };
            event.velocity = FromB3(b3Body_GetLinearVelocity(entry.body));
            event.size = std::max(b.upperBound.x - b.lowerBound.x, b.upperBound.z - b.lowerBound.z);
            event.submerged = wet.kinematic ? ClampFloat((wet.surface - b.lowerBound.y) / height, 0.0f, 1.0f) : entry.submerged;
            if (wet.kinematic)
                entry.submerged = event.submerged;

            if (entry.inWater && entry.water != wet.water)
            {
                WaterEvent exit = event;
                exit.type = WaterEventType::Exit;
                exit.position = entry.surfacePoint;
                if (waters.count(entry.water))
                    PushWaterEvent(entry.water, exit);
                entry.inWater = false;
            }
            if (!entry.inWater)
            {
                event.type = WaterEventType::Enter;
                PushWaterEvent(wet.water, event);
                entry.wakeTimer = 0.0f;
            }
            else
            {
                entry.wakeTimer += timeStep;
                const Vector3 relative = event.velocity - wet.flow;
                const float horizontal = std::sqrt(relative.x * relative.x + relative.z * relative.z);
                const bool atSurface = b.upperBound.y > wet.surface - 0.05f;
                if (atSurface && entry.wakeTimer >= kWakeInterval && (horizontal > kWakeSpeed || std::fabs(relative.y) > 1.5f * kWakeSpeed))
                {
                    event.type = WaterEventType::Wake;
                    PushWaterEvent(wet.water, event);
                    entry.wakeTimer = 0.0f;
                }
            }
            entry.inWater = true;
            entry.surfacePoint = event.position;
            entry.water = wet.water;
        }

        for (ColliderHandle handle : wetLastStep)
        {
            Entry* entry = Find(handle);
            if (!entry || !entry->inWater || wetBodies.count(handle))
                continue;
            entry->inWater = false;
            WaterEvent event;
            event.type = WaterEventType::Exit;
            event.body = handle;
            event.position = entry->surfacePoint;
            event.velocity = FromB3(b3Body_GetLinearVelocity(entry->body));
            if (waters.count(entry->water))
                PushWaterEvent(entry->water, event);
        }
        wetLastStep.clear();
        for (const auto& [handle, wet] : wetBodies)
            wetLastStep.push_back(handle);
    }

    Entry* Find(ColliderHandle handle)
    {
        const auto found = entries.find(handle);
        return found != entries.end() ? &found->second : nullptr;
    }

    const Entry* Find(ColliderHandle handle) const
    {
        const auto found = entries.find(handle);
        return found != entries.end() ? &found->second : nullptr;
    }

    ColliderHandle CreateBody(ColliderType type, const RigidBodyDesc& desc, const Vector3& offset)
    {
        const ColliderHandle handle = nextHandle++;
        b3BodyDef def = b3DefaultBodyDef();
        def.type = desc.motion == ColliderMotion::Dynamic ? b3_dynamicBody
            : desc.motion == ColliderMotion::Kinematic    ? b3_kinematicBody
                                                          : b3_staticBody;
        def.position = b3ToPos(ToB3(desc.position));
        def.rotation = QuatFromEuler(desc.rotation);
        def.linearDamping = std::max(desc.linearDamping, 0.0f);
        def.angularDamping = std::max(desc.angularDamping, 0.0f);
        def.gravityScale = desc.gravityScale;
        def.isBullet = desc.bullet && desc.motion == ColliderMotion::Dynamic;

        Entry entry;
        entry.body = b3CreateBody(world, &def);
        entry.type = type;
        entry.motion = desc.motion;
        entry.offset = offset;
        entry.current = { def.position, def.rotation };
        entry.previous = entry.current;
        entries[handle] = entry;
        if (desc.motion == ColliderMotion::Dynamic)
            dynamicBodies.push_back(handle);
        return handle;
    }

    static b3ShapeDef MakeShapeDef(ColliderHandle handle, const RigidBodyDesc& desc, bool isTrigger)
    {
        b3ShapeDef def = b3DefaultShapeDef();
        def.userData = reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
        def.density = desc.density;
        def.baseMaterial.friction = desc.friction;
        def.baseMaterial.restitution = desc.restitution;
        def.baseMaterial.rollingResistance = desc.rollingResistance;
        if (isTrigger)
        {
            def.filter.categoryBits = kCategoryTrigger;
            def.filter.maskBits = kCategoryQuery;
        }
        else
        {
            def.filter.categoryBits = desc.motion == ColliderMotion::Dynamic ? kCategoryDynamic : kCategorySolid;
            def.filter.maskBits = kCategorySolid | kCategoryDynamic | kCategoryQuery;
        }
        return def;
    }

    void AddBoxShape(ColliderHandle handle, const Vector3& halfExtents, const Vector3& offset, const RigidBodyDesc& desc, bool isTrigger)
    {
        const b3ShapeDef def = MakeShapeDef(handle, desc, isTrigger);
        const b3BoxHull box = b3MakeOffsetBoxHull(std::max(halfExtents.x, kMinHalfExtent), std::max(halfExtents.y, kMinHalfExtent),
            std::max(halfExtents.z, kMinHalfExtent), ToB3(offset));
        b3CreateHullShape(entries[handle].body, &def, &box.base);
    }

    void AddHullShape(ColliderHandle handle, const ConvexCollider& collider, const RigidBodyDesc& desc, bool isTrigger)
    {
        const std::vector<b3Vec3> points = HullPointsFromPlanes(collider.planes);
        b3HullData* hull = points.size() >= 4 ? b3CreateHull(points.data(), static_cast<int>(points.size()), B3_MAX_HULL_VERTICES) : nullptr;
        if (!hull)
        {
            EngineLogf("Convex collider with %zu planes has no valid hull; using its bounds.", collider.planes.size());
            const Vector3 half = (collider.boundsMax - collider.boundsMin) * 0.5f;
            AddBoxShape(handle, half, (collider.boundsMax + collider.boundsMin) * 0.5f, desc, isTrigger);
            return;
        }
        const b3ShapeDef def = MakeShapeDef(handle, desc, isTrigger);
        b3CreateHullShape(entries[handle].body, &def, hull);
        b3DestroyHull(hull);
    }

    void AddSphereShape(ColliderHandle handle, float radius, const Vector3& offset, const RigidBodyDesc& desc, bool isTrigger)
    {
        const b3ShapeDef def = MakeShapeDef(handle, desc, isTrigger);
        const b3Sphere sphere = { ToB3(offset), std::max(radius, kMinHalfExtent) };
        b3CreateSphereShape(entries[handle].body, &def, &sphere);
    }

    bool Overlaps(const Vector3& position, const b3ShapeProxy& proxy, ColliderHandle ignore) const
    {
        OverlapContext context;
        context.ignore = ignore;
        b3World_OverlapShape(world, b3ToPos(ToB3(position)), &proxy, MakeQueryFilter(false), OverlapCallback, &context);
        return context.found;
    }
};

CollisionWorld::CollisionWorld() : impl(std::make_unique<Impl>())
{
    impl->CreateWorld();
}

CollisionWorld::~CollisionWorld()
{
    b3DestroyWorld(impl->world);
}

ColliderHandle CollisionWorld::AddBox(const Vector3& position, const Vector3& halfExtents, bool isTrigger, const Vector3& offset)
{
    RigidBodyDesc desc;
    desc.motion = ColliderMotion::Static;
    desc.position = position;
    const ColliderHandle handle = impl->CreateBody(ColliderType::Box, desc, offset);
    impl->AddBoxShape(handle, halfExtents, offset, desc, isTrigger);
    return handle;
}

ColliderHandle CollisionWorld::AddSphere(const Vector3& position, float radius, bool isTrigger, const Vector3& offset)
{
    RigidBodyDesc desc;
    desc.motion = ColliderMotion::Static;
    desc.position = position;
    const ColliderHandle handle = impl->CreateBody(ColliderType::Sphere, desc, offset);
    impl->AddSphereShape(handle, radius, offset, desc, isTrigger);
    return handle;
}

ColliderHandle CollisionWorld::AddCapsule(const Vector3& position, float radius, float halfHeight, bool isTrigger, const Vector3& offset,
    ColliderMotion motion)
{
    RigidBodyDesc desc;
    desc.motion = motion;
    desc.position = position;
    const ColliderHandle handle = impl->CreateBody(ColliderType::Capsule, desc, offset);
    const b3ShapeDef def = Impl::MakeShapeDef(handle, desc, isTrigger);
    const b3Capsule capsule = { { offset.x, offset.y - halfHeight, offset.z }, { offset.x, offset.y + halfHeight, offset.z }, radius };
    b3CreateCapsuleShape(impl->entries[handle].body, &def, &capsule);
    return handle;
}

ColliderHandle CollisionWorld::AddConvex(const Vector3& position, const std::vector<CollisionPlane>& planes,
    const Vector3& boundsMin, const Vector3& boundsMax, bool isTrigger)
{
    RigidBodyDesc desc;
    desc.motion = ColliderMotion::Static;
    desc.position = position;
    const ColliderHandle handle = impl->CreateBody(ColliderType::Convex, desc, {});
    impl->AddHullShape(handle, { planes, boundsMin, boundsMax }, desc, isTrigger);
    return handle;
}

ColliderHandle CollisionWorld::AddRigidHulls(const std::vector<ConvexCollider>& hulls, const RigidBodyDesc& desc)
{
    const ColliderHandle handle = impl->CreateBody(ColliderType::Convex, desc, {});
    for (const ConvexCollider& hull : hulls)
        impl->AddHullShape(handle, hull, desc, false);
    impl->ApplyLocks(handle, desc);
    return handle;
}

ColliderHandle CollisionWorld::AddRigidBox(const Vector3& halfExtents, const Vector3& offset, const RigidBodyDesc& desc)
{
    const ColliderHandle handle = impl->CreateBody(ColliderType::Box, desc, {});
    impl->AddBoxShape(handle, halfExtents, offset, desc, false);
    impl->ApplyLocks(handle, desc);
    return handle;
}

ColliderHandle CollisionWorld::AddRigidSphere(float radius, const Vector3& offset, const RigidBodyDesc& desc)
{
    const ColliderHandle handle = impl->CreateBody(ColliderType::Sphere, desc, {});
    impl->AddSphereShape(handle, radius, offset, desc, false);
    impl->ApplyLocks(handle, desc);
    return handle;
}

ColliderHandle CollisionWorld::AddRigidShapes(const std::vector<RigidShape>& shapes, const RigidBodyDesc& desc)
{
    if (shapes.empty())
        return 0;
    const ColliderType type = shapes.size() == 1 ? shapes.front().type : ColliderType::Convex;
    const ColliderHandle handle = impl->CreateBody(type, desc, {});
    const b3ShapeDef def = Impl::MakeShapeDef(handle, desc, false);
    const b3BodyId body = impl->entries[handle].body;
    for (const RigidShape& shape : shapes)
    {
        b3Quat q = { { shape.rotation[0], shape.rotation[1], shape.rotation[2] }, shape.rotation[3] };
        q = b3NormalizeQuat(q);
        if (shape.type == ColliderType::Sphere)
        {
            const b3Sphere sphere = { ToB3(shape.center), std::max(shape.radius, kMinHalfExtent) };
            b3CreateSphereShape(body, &def, &sphere);
        }
        else if (shape.type == ColliderType::Capsule)
        {
            const b3Vec3 axis = b3RotateVector(q, { 0.0f, std::max(shape.halfHeight, 0.0f), 0.0f });
            const b3Vec3 center = ToB3(shape.center);
            const b3Capsule capsule = { b3Sub(center, axis), b3Add(center, axis), std::max(shape.radius, kMinHalfExtent) };
            b3CreateCapsuleShape(body, &def, &capsule);
        }
        else
        {
            const b3Transform transform = { ToB3(shape.center), q };
            const b3BoxHull box = b3MakeTransformedBoxHull(std::max(shape.halfExtents.x, kMinHalfExtent),
                std::max(shape.halfExtents.y, kMinHalfExtent),
                std::max(shape.halfExtents.z, kMinHalfExtent), transform);
            b3CreateHullShape(body, &def, &box.base);
        }
    }
    impl->ApplyLocks(handle, desc);
    return handle;
}

bool CollisionWorld::Remove(ColliderHandle handle)
{
    Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return false;
    b3DestroyBody(entry->body);
    if (entry->motion == ColliderMotion::Dynamic)
    {
        std::vector<ColliderHandle>& bodies = impl->dynamicBodies;
        bodies.erase(std::remove(bodies.begin(), bodies.end(), handle), bodies.end());
    }
    impl->entries.erase(handle);
    return true;
}

bool CollisionWorld::Exists(ColliderHandle handle) const
{
    return impl->Find(handle) != nullptr;
}

bool CollisionWorld::GetMotion(ColliderHandle handle, ColliderMotion& outMotion) const
{
    const Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return false;
    outMotion = entry->motion;
    return true;
}

void CollisionWorld::SetMotion(ColliderHandle handle, ColliderMotion motion)
{
    Impl::Entry* entry = impl->Find(handle);
    if (!entry || entry->motion == motion)
        return;

    const b3Vec3 linear = b3Body_GetLinearVelocity(entry->body);
    const b3Vec3 angular = b3Body_GetAngularVelocity(entry->body);
    b3Body_SetType(entry->body, motion == ColliderMotion::Dynamic ? b3_dynamicBody : motion == ColliderMotion::Kinematic ? b3_kinematicBody
                                                                                                                         : b3_staticBody);
    const bool dynamic = motion == ColliderMotion::Dynamic;
    b3Body_SetLinearVelocity(entry->body, dynamic ? linear : b3Vec3{ 0.0f, 0.0f, 0.0f });
    b3Body_SetAngularVelocity(entry->body, dynamic ? angular : b3Vec3{ 0.0f, 0.0f, 0.0f });

    b3ShapeId shapes[16];
    const int count = b3Body_GetShapes(entry->body, shapes, 16);
    for (int i = 0; i < count; ++i)
    {
        b3Filter filter = b3Shape_GetFilter(shapes[i]);
        if (filter.categoryBits == kCategoryTrigger)
            continue;
        filter.categoryBits = dynamic ? kCategoryDynamic : kCategorySolid;
        b3Shape_SetFilter(shapes[i], filter, true);
    }

    std::vector<ColliderHandle>& bodies = impl->dynamicBodies;
    if (dynamic)
        bodies.push_back(handle);
    else if (entry->motion == ColliderMotion::Dynamic)
        bodies.erase(std::remove(bodies.begin(), bodies.end(), handle), bodies.end());
    entry->motion = motion;
    const b3WorldTransform transform = b3Body_GetTransform(entry->body);
    entry->current = { transform.p, transform.q };
    entry->previous = entry->current;
}

void CollisionWorld::SetDamping(ColliderHandle handle, float linear, float angular)
{
    if (Impl::Entry* entry = impl->Find(handle))
    {
        b3Body_SetLinearDamping(entry->body, std::max(linear, 0.0f));
        b3Body_SetAngularDamping(entry->body, std::max(angular, 0.0f));
    }
}

int CollisionWorld::AllocateCollisionGroup()
{
    return impl->nextGroup++;
}

void CollisionWorld::SetCollisionGroup(ColliderHandle handle, int group)
{
    Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return;
    b3ShapeId shapes[16];
    const int count = b3Body_GetShapes(entry->body, shapes, 16);
    for (int i = 0; i < count; ++i)
    {
        b3Filter filter = b3Shape_GetFilter(shapes[i]);
        filter.groupIndex = -group;
        b3Shape_SetFilter(shapes[i], filter, true);
    }
}

JointHandle CollisionWorld::AddBallJoint(ColliderHandle a, ColliderHandle b, const BallJointDesc& desc)
{
    const Impl::Entry* first = impl->Find(a);
    const Impl::Entry* second = impl->Find(b);
    if (!first || !second)
        return 0;

    b3SphericalJointDef def = b3DefaultSphericalJointDef();
    def.base.bodyIdA = first->body;
    def.base.bodyIdB = second->body;
    def.base.localFrameA.p = b3Body_GetLocalPoint(first->body, b3ToPos(ToB3(desc.pivot)));
    def.base.localFrameB.p = b3Body_GetLocalPoint(second->body, b3ToPos(ToB3(desc.pivot)));
    def.base.localFrameA.q = b3NormalizeQuat({ { desc.frameA[0], desc.frameA[1], desc.frameA[2] }, desc.frameA[3] });
    def.base.localFrameB.q = b3NormalizeQuat({ { desc.frameB[0], desc.frameB[1], desc.frameB[2] }, desc.frameB[3] });
    def.enableConeLimit = true;
    def.coneAngle = std::clamp(desc.coneAngle, 0.0f, kPi);
    def.enableTwistLimit = true;
    def.lowerTwistAngle = std::clamp(desc.twistLower, -0.99f * kPi, 0.0f);
    def.upperTwistAngle = std::clamp(desc.twistUpper, 0.0f, 0.99f * kPi);
    const JointHandle handle = impl->nextJoint++;
    impl->joints[handle] = b3CreateSphericalJoint(impl->world, &def);
    return handle;
}

JointHandle CollisionWorld::AddWeldJoint(ColliderHandle a, ColliderHandle b)
{
    const Impl::Entry* first = impl->Find(a);
    const Impl::Entry* second = impl->Find(b);
    if (!first || !second)
        return 0;

    const b3WorldTransform target = b3Body_GetTransform(second->body);
    b3WeldJointDef def = b3DefaultWeldJointDef();
    def.base.bodyIdA = first->body;
    def.base.bodyIdB = second->body;
    def.base.localFrameA.p = b3Body_GetLocalPoint(first->body, target.p);
    def.base.localFrameA.q = b3InvMulQuat(b3Body_GetRotation(first->body), target.q);
    def.base.localFrameB = b3Transform_identity;
    const JointHandle handle = impl->nextJoint++;
    impl->joints[handle] = b3CreateWeldJoint(impl->world, &def);
    return handle;
}

void CollisionWorld::RemoveJoint(JointHandle handle)
{
    const auto found = impl->joints.find(handle);
    if (found == impl->joints.end())
        return;
    // Destroying a body already took its joints with it.
    if (b3Joint_IsValid(found->second))
        b3DestroyJoint(found->second, true);
    impl->joints.erase(found);
}

void CollisionWorld::SetActive(ColliderHandle handle, bool active)
{
    if (Impl::Entry* entry = impl->Find(handle))
    {
        if (active)
            b3Body_Enable(entry->body);
        else
            b3Body_Disable(entry->body);
    }
}

void CollisionWorld::SetPosition(ColliderHandle handle, const Vector3& position)
{
    Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return;

    const b3Quat rotation = b3Body_GetRotation(entry->body);
    b3Body_SetTransform(entry->body, b3ToPos(ToB3(position)), rotation);
    if (entry->motion == ColliderMotion::Dynamic)
    {
        b3Body_SetLinearVelocity(entry->body, { 0.0f, 0.0f, 0.0f });
        b3Body_SetAngularVelocity(entry->body, { 0.0f, 0.0f, 0.0f });
        b3Body_SetAwake(entry->body, true);
        entry->current = { b3ToPos(ToB3(position)), rotation };
        entry->previous = entry->current;
        if (B3_IS_NON_NULL(entry->lock))
            impl->CreateLockJoint(*entry);
    }
}

void CollisionWorld::SetTargetPosition(ColliderHandle handle, const Vector3& position, float timeStep)
{
    Impl::Entry* entry = impl->Find(handle);
    if (!entry || timeStep <= 0.0f)
        return;

    b3WorldTransform target = b3Body_GetTransform(entry->body);
    target.p = b3ToPos(ToB3(position));
    b3Body_SetTargetTransform(entry->body, target, timeStep, true);
}

void CollisionWorld::SetTargetPose(ColliderHandle handle, const Vector3& parentPosition, const Vector3& parentRotation,
    const Vector3& localPosition, const float localRotation[4], float timeStep)
{
    Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return;

    const b3Quat parent = QuatFromEuler(parentRotation);
    const b3Quat local = b3NormalizeQuat({ { localRotation[0], localRotation[1], localRotation[2] }, localRotation[3] });
    const b3Vec3 position = b3Add(ToB3(parentPosition), b3RotateVector(parent, ToB3(localPosition)));
    const b3Quat rotation = b3NormalizeQuat(b3MulQuat(parent, local));
    if (entry->motion == ColliderMotion::Kinematic && timeStep > 0.0f)
    {
        const b3WorldTransform target = { b3ToPos(position), rotation };
        b3Body_SetTargetTransform(entry->body, target, timeStep, true);
    }
    else
    {
        b3Body_SetTransform(entry->body, b3ToPos(position), rotation);
    }
}

Vector3 CollisionWorld::GetWorldPosition(ColliderHandle handle) const
{
    const Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return {};
    return FromB3(b3ToVec3(b3Body_GetPosition(entry->body))) + entry->offset;
}

void CollisionWorld::Step(float timeStep)
{
    KES_ZONE_FN(PHYSICS);
    if (timeStep <= 0.0f)
        return;

    impl->ApplyWater(timeStep);
    b3World_Step(impl->world, timeStep, kSubStepCount);
    impl->time += timeStep;
    for (ColliderHandle handle : impl->dynamicBodies)
    {
        Impl::Entry& entry = impl->entries[handle];
        const b3WorldTransform transform = b3Body_GetTransform(entry.body);
        entry.previous = entry.current;
        entry.current = { transform.p, transform.q };
    }
}

bool CollisionWorld::GetBodyPose(ColliderHandle handle, float alpha, Vector3& outPosition, Vector3& outRotation) const
{
    const Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return false;

    const float t = ClampFloat(alpha, 0.0f, 1.0f);
    const Vector3 from = FromB3(b3ToVec3(entry->previous.position));
    const Vector3 to = FromB3(b3ToVec3(entry->current.position));
    outPosition = from + (to - from) * t;
    outRotation = EulerFromQuat(BlendQuat(entry->previous.rotation, entry->current.rotation, t));
    return true;
}

bool CollisionWorld::GetBodyTransform(ColliderHandle handle, float alpha, Vector3& outPosition, float outRotation[4]) const
{
    const Impl::Entry* entry = impl->Find(handle);
    if (!entry)
        return false;

    Pose from = entry->previous;
    Pose to = entry->current;
    if (entry->motion != ColliderMotion::Dynamic)
    {
        const b3WorldTransform transform = b3Body_GetTransform(entry->body);
        from = to = { transform.p, transform.q };
    }
    const float t = ClampFloat(alpha, 0.0f, 1.0f);
    const Vector3 a = FromB3(b3ToVec3(from.position));
    const Vector3 b = FromB3(b3ToVec3(to.position));
    outPosition = a + (b - a) * t;
    const b3Quat q = BlendQuat(from.rotation, to.rotation, t);
    outRotation[0] = q.v.x;
    outRotation[1] = q.v.y;
    outRotation[2] = q.v.z;
    outRotation[3] = q.s;
    return true;
}

void CollisionWorld::ApplyImpulse(ColliderHandle handle, const Vector3& impulse)
{
    if (Impl::Entry* entry = impl->Find(handle))
        b3Body_ApplyLinearImpulseToCenter(entry->body, ToB3(impulse), true);
}

void CollisionWorld::SetLinearVelocity(ColliderHandle handle, const Vector3& velocity)
{
    if (Impl::Entry* entry = impl->Find(handle))
    {
        b3Body_SetLinearVelocity(entry->body, ToB3(velocity));
        b3Body_SetAwake(entry->body, true);
    }
}

void CollisionWorld::ApplyForce(ColliderHandle handle, const Vector3& force)
{
    if (Impl::Entry* entry = impl->Find(handle))
        b3Body_ApplyForceToCenter(entry->body, ToB3(force), true);
}

Vector3 CollisionWorld::GetLinearVelocity(ColliderHandle handle) const
{
    const Impl::Entry* entry = impl->Find(handle);
    return entry ? FromB3(b3Body_GetLinearVelocity(entry->body)) : Vector3{};
}

bool CollisionWorld::CheckBox(const Vector3& position, const Vector3& halfExtents, ColliderHandle ignore) const
{
    KES_ZONE_FN(PHYSICS);
    b3Vec3 corners[8];
    int count = 0;
    for (float x : { -halfExtents.x, halfExtents.x })
        for (float y : { -halfExtents.y, halfExtents.y })
            for (float z : { -halfExtents.z, halfExtents.z })
                corners[count++] = { x, y, z };
    const b3ShapeProxy proxy = { corners, 8, 0.0f };
    return impl->Overlaps(position, proxy, ignore);
}

size_t CollisionWorld::OverlapBox(const Vector3& position, const Vector3& halfExtents, std::vector<ColliderHandle>& outColliders) const
{
    KES_ZONE_FN(PHYSICS);
    b3Vec3 corners[8];
    int count = 0;
    for (float x : { -halfExtents.x, halfExtents.x })
        for (float y : { -halfExtents.y, halfExtents.y })
            for (float z : { -halfExtents.z, halfExtents.z })
                corners[count++] = { x, y, z };
    const b3ShapeProxy proxy = { corners, 8, 0.0f };
    const size_t before = outColliders.size();
    b3World_OverlapShape(impl->world, b3ToPos(ToB3(position)), &proxy, MakeQueryFilter(false), CollectOverlapCallback, &outColliders);
    return outColliders.size() - before;
}

bool CollisionWorld::CheckSphere(const Vector3& position, float radius, ColliderHandle ignore) const
{
    KES_ZONE_FN(PHYSICS);
    const b3Vec3 center = { 0.0f, 0.0f, 0.0f };
    const b3ShapeProxy proxy = { &center, 1, radius };
    return impl->Overlaps(position, proxy, ignore);
}

bool CollisionWorld::CheckCapsule(const Vector3& position, float radius, float halfHeight, ColliderHandle ignore) const
{
    KES_ZONE_FN(PHYSICS);
    const CapsuleProxy capsule(radius, halfHeight);
    return impl->Overlaps(position, capsule.proxy, ignore);
}

CollisionHit CollisionWorld::SweepCapsule(const Vector3& from, const Vector3& to, float radius, float halfHeight, ColliderHandle ignore) const
{
    KES_ZONE_FN(PHYSICS);
    const CapsuleProxy capsule(radius, halfHeight);
    ClosestCastContext context;
    context.ignore = ignore;
    b3World_CastShape(impl->world, b3ToPos(ToB3(from)), &capsule.proxy, ToB3(to - from), MakeQueryFilter(false), ClosestCastCallback, &context);

    CollisionHit hit;
    if (context.found)
    {
        hit.hit = true;
        hit.other = context.other;
        hit.normal = context.normal;
        hit.fraction = context.fraction;
    }
    return hit;
}

bool CollisionWorld::Raycast(const Ray& ray, RaycastHit& outHit, const RaycastQuery& query) const
{
    KES_ZONE_FN(PHYSICS);
    outHit = {};

    const Vector3 direction = Vector3Normalize(ray.direction);
    if (Vector3LengthSq(direction) <= 0.00001f || query.maxDistance < 0.0f)
        return false;

    const b3QueryFilter filter = MakeQueryFilter(query.includeTriggers);
    const b3Pos origin = b3ToPos(ToB3(ray.origin));

    // Box3D ray casts ignore shapes the ray starts inside.
    const b3Vec3 point = { 0.0f, 0.0f, 0.0f };
    const b3ShapeProxy pointProxy = { &point, 1, 0.0f };
    OverlapContext inside;
    inside.ignore = query.ignore;
    b3World_OverlapShape(impl->world, origin, &pointProxy, filter, OverlapCallback, &inside);
    if (inside.found)
    {
        outHit.hit = true;
        outHit.other = inside.first;
        outHit.type = impl->Find(inside.first)->type;
        outHit.point = ray.origin;
        outHit.normal = direction * -1.0f;
        return true;
    }

    ClosestCastContext context;
    context.ignore = query.ignore;
    b3World_CastRay(impl->world, origin, ToB3(direction * query.maxDistance), filter, ClosestCastCallback, &context);
    if (!context.found)
        return false;

    outHit.hit = true;
    outHit.other = context.other;
    outHit.type = impl->Find(context.other)->type;
    outHit.point = context.point;
    outHit.normal = context.normal;
    outHit.distance = context.fraction * query.maxDistance;
    return true;
}

std::size_t CollisionWorld::RaycastAll(const Ray& ray, std::vector<RaycastHit>& outHits, const RaycastQuery& query) const
{
    KES_ZONE_FN(PHYSICS);
    outHits.clear();

    const Vector3 direction = Vector3Normalize(ray.direction);
    if (Vector3LengthSq(direction) <= 0.00001f || query.maxDistance < 0.0f)
        return 0;

    struct Context
    {
        const CollisionWorld::Impl* impl;
        std::vector<RaycastHit>* hits;
        ColliderHandle ignore;
        float maxDistance;
        Vector3 origin;
        Vector3 direction;
    } context = { impl.get(), &outHits, query.ignore, query.maxDistance, ray.origin, direction };

    const b3QueryFilter filter = MakeQueryFilter(query.includeTriggers);
    const b3Pos origin = b3ToPos(ToB3(ray.origin));

    const auto castCallback = [](b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* userContext) -> float
    {
        auto* cast = static_cast<Context*>(userContext);
        const ColliderHandle handle = HandleOf(shape);
        if (handle == cast->ignore)
            return -1.0f;
        RaycastHit hit;
        hit.hit = true;
        hit.other = handle;
        hit.type = cast->impl->Find(handle)->type;
        hit.point = FromB3(point);
        hit.normal = FromB3(normal);
        hit.distance = fraction * cast->maxDistance;
        cast->hits->push_back(hit);
        return 1.0f;
    };
    b3World_CastRay(impl->world, origin, ToB3(direction * query.maxDistance), filter, castCallback, &context);

    const auto overlapCallback = [](b3ShapeId shape, void* userContext) -> bool
    {
        auto* cast = static_cast<Context*>(userContext);
        const ColliderHandle handle = HandleOf(shape);
        if (handle == cast->ignore)
            return true;
        RaycastHit hit;
        hit.hit = true;
        hit.other = handle;
        hit.type = cast->impl->Find(handle)->type;
        hit.point = cast->origin;
        hit.normal = cast->direction * -1.0f;
        cast->hits->push_back(hit);
        return true;
    };
    const b3Vec3 point = { 0.0f, 0.0f, 0.0f };
    const b3ShapeProxy pointProxy = { &point, 1, 0.0f };
    b3World_OverlapShape(impl->world, origin, &pointProxy, filter, overlapCallback, &context);

    std::stable_sort(outHits.begin(), outHits.end(), [](const RaycastHit& a, const RaycastHit& b)
        { return a.distance < b.distance; });

    std::vector<RaycastHit> unique;
    unique.reserve(outHits.size());
    for (const RaycastHit& hit : outHits)
    {
        const bool seen = std::any_of(unique.begin(), unique.end(), [&hit](const RaycastHit& other)
            { return other.other == hit.other; });
        if (!seen)
            unique.push_back(hit);
    }
    outHits.swap(unique);
    return outHits.size();
}

Vector3 CollisionWorld::MoveCapsule(const Vector3& position, const Vector3& delta, float radius, float halfHeight, ColliderHandle ignore) const
{
    KES_ZONE_FN(PHYSICS);

    struct Context
    {
        const CollisionWorld::Impl* impl;
        ColliderHandle ignore;
        b3CollisionPlane planes[kMaxMoverPlanes];
        int planeCount;
    } context = {};
    context.impl = impl.get();
    context.ignore = ignore;

    const auto planeCallback = [](b3ShapeId shape, const b3PlaneResult* planes, int planeCount, void* userContext) -> bool
    {
        auto* mover = static_cast<Context*>(userContext);
        const ColliderHandle handle = HandleOf(shape);
        if (handle == mover->ignore)
            return true;
        const bool dynamic = mover->impl->Find(handle)->motion == ColliderMotion::Dynamic;
        for (int i = 0; i < planeCount && mover->planeCount < kMaxMoverPlanes; ++i)
        {
            b3CollisionPlane& plane = mover->planes[mover->planeCount++];
            plane.plane = planes[i].plane;
            plane.pushLimit = dynamic ? kDynamicPushLimit : FLT_MAX;
            plane.push = 0.0f;
            plane.clipVelocity = !dynamic;
        }
        return true;
    };
    const auto castFilter = [](b3ShapeId shape, void* userContext) -> bool
    {
        return HandleOf(shape) != static_cast<Context*>(userContext)->ignore;
    };

    const b3Capsule capsule = { { 0.0f, -halfHeight, 0.0f }, { 0.0f, halfHeight, 0.0f }, radius };
    b3QueryFilter collideFilter = MakeQueryFilter(false);
    b3QueryFilter sweepFilter = collideFilter;
    sweepFilter.maskBits = kCategorySolid; // dynamic bodies are pushed, not hit

    Vector3 current = position;
    const Vector3 target = position + delta;
    for (int iteration = 0; iteration < kMaxMoverIterations; ++iteration)
    {
        context.planeCount = 0;
        const b3Pos origin = b3ToPos(ToB3(current));
        b3World_CollideMover(impl->world, origin, &capsule, collideFilter, planeCallback, &context);

        const b3PlaneSolverResult solved = b3SolvePlanes(ToB3(target - current), context.planes, context.planeCount);
        const float fraction = b3World_CastMover(impl->world, origin, &capsule, solved.delta, sweepFilter, castFilter, &context);
        const Vector3 step = FromB3(solved.delta) * fraction;
        current += step;
        if (Vector3LengthSq(step) < 0.0001f * 0.0001f)
            break;
    }
    return current;
}

WaterHandle CollisionWorld::AddWaterVolume(const WaterVolumeDesc& desc)
{
    const WaterHandle handle = impl->nextWater++;
    impl->waters[handle] = { desc, true };
    return handle;
}

void CollisionWorld::SetWaterVolume(WaterHandle handle, const WaterVolumeDesc& desc)
{
    const auto found = impl->waters.find(handle);
    if (found == impl->waters.end())
        return;
    impl->WakeBodiesIn(found->second.desc);
    found->second.desc = desc;
    impl->WakeBodiesIn(desc);
}

void CollisionWorld::SetWaterVolumeActive(WaterHandle handle, bool active)
{
    const auto found = impl->waters.find(handle);
    if (found == impl->waters.end() || found->second.active == active)
        return;
    found->second.active = active;
    impl->WakeBodiesIn(found->second.desc);
}

bool CollisionWorld::RemoveWaterVolume(WaterHandle handle)
{
    const auto found = impl->waters.find(handle);
    if (found == impl->waters.end())
        return false;
    impl->WakeBodiesIn(found->second.desc);
    impl->waters.erase(found);
    impl->waterEvents.erase(handle);
    return true;
}

WaterSample CollisionWorld::SampleWater(const Vector3& point) const
{
    WaterSample best;
    for (const auto& [handle, water] : impl->waters)
    {
        const WaterVolumeDesc& desc = water.desc;
        if (!water.active || point.x < desc.boundsMin.x || point.x > desc.boundsMax.x || point.z < desc.boundsMin.z || point.z > desc.boundsMax.z || point.y < desc.boundsMin.y)
            continue;
        const float surface = impl->SurfaceHeight(desc, point.x, point.z);
        if (point.y > surface)
            continue;
        const float depth = surface - point.y;
        if (best.inside && depth <= best.depth)
            continue;
        best.inside = true;
        best.water = handle;
        best.surfaceHeight = surface;
        best.depth = depth;
        best.flow = desc.flow;
        best.density = desc.density;
    }
    return best;
}

size_t CollisionWorld::DrainWaterEvents(WaterHandle handle, std::vector<WaterEvent>& outEvents)
{
    outEvents.clear();
    const auto found = impl->waterEvents.find(handle);
    if (found == impl->waterEvents.end())
        return 0;
    outEvents.swap(found->second);
    found->second.clear();
    return outEvents.size();
}

float CollisionWorld::GetSubmergedFraction(ColliderHandle handle) const
{
    const Impl::Entry* entry = impl->Find(handle);
    return entry ? entry->submerged : 0.0f;
}

void CollisionWorld::SetWaterResponse(ColliderHandle handle, float buoyancy, float waterDrag)
{
    if (Impl::Entry* entry = impl->Find(handle))
    {
        entry->buoyancy = std::max(buoyancy, 0.0f);
        entry->waterDrag = std::max(waterDrag, 0.0f);
    }
}

void CollisionWorld::SetDefaultWorkerCount(int count)
{
    g_defaultWorkerCount = count > 0 ? count : DefaultWorkerCount();
}

int CollisionWorld::GetWorkerCount() const
{
    return impl->workerCount;
}

double CollisionWorld::GetSimulationTime() const
{
    return impl->time;
}

void CollisionWorld::Clear()
{
    b3DestroyWorld(impl->world);
    impl->entries.clear();
    impl->dynamicBodies.clear();
    impl->waters.clear();
    impl->waterEvents.clear();
    impl->wetLastStep.clear();
    impl->joints.clear();
    impl->nextHandle = 1;
    impl->nextWater = 1;
    impl->nextJoint = 1;
    impl->nextGroup = 1;
    impl->CreateWorld();
}
