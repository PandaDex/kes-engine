#include "occlusion_culler.h"
#include <algorithm>
#include <cmath>
#include <cfloat>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "asset_system.h"
#include "camera.h"
#include "kmodel.h"
#include "material.h"
#include "mesh.h"
#include "render_backend.h"
#include "profiler.h"
#include "scene.h"

#if KES_HAS_MOC
#include <MaskedOcclusionCulling.h>
#endif

namespace render
{
    namespace
    {
        constexpr uint32_t kMaxOccluders = 256;
        constexpr uint32_t kMaxOccluderTriangles = 200000;
        constexpr float kMinOccluderScreenSize = 0.08f;
        constexpr uint32_t kOccluderLodTriangles = 4000;
        constexpr uint32_t kBufferWidth = 512;

        struct Aabb
        {
            Vector3 min = { FLT_MAX, FLT_MAX, FLT_MAX };
            Vector3 max = { -FLT_MAX, -FLT_MAX, -FLT_MAX };

            bool Valid() const { return min.x <= max.x; }
            void Add(const Vector3& p)
            {
                min = { std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z) };
                max = { std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z) };
            }
        };

        Vector3 TransformRowPoint(const Matrix4& m, const Vector3& p)
        {
            return { p.x * m.m[0] + p.y * m.m[4] + p.z * m.m[8] + m.m[12],
                p.x * m.m[1] + p.y * m.m[5] + p.z * m.m[9] + m.m[13],
                p.x * m.m[2] + p.y * m.m[6] + p.z * m.m[10] + m.m[14] };
        }

        Aabb TransformAabb(const Aabb& box, const Matrix4& m)
        {
            Aabb out;
            for (int i = 0; i < 8; ++i)
            {
                const Vector3 corner = { i & 1 ? box.max.x : box.min.x, i & 2 ? box.max.y : box.min.y, i & 4 ? box.max.z : box.min.z };
                out.Add(TransformRowPoint(m, corner));
            }
            return out;
        }

        bool AabbInFrustum(const Frustum& frustum, const Aabb& box)
        {
            for (const auto& plane : frustum.planes)
            {
                const float x = plane[0] >= 0.0f ? box.max.x : box.min.x;
                const float y = plane[1] >= 0.0f ? box.max.y : box.min.y;
                const float z = plane[2] >= 0.0f ? box.max.z : box.min.z;
                if (plane[0] * x + plane[1] * y + plane[2] * z + plane[3] < 0.0f)
                    return false;
            }
            return true;
        }

        float BoxRadius(const Aabb& box)
        {
            const Vector3 half = (box.max - box.min) * 0.5f;
            return std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z);
        }

        Vector3 BoxCenter(const Aabb& box)
        {
            return (box.min + box.max) * 0.5f;
        }

        float DistanceSqToBox(const Aabb& box, const Vector3& p)
        {
            const float dx = std::max({ box.min.x - p.x, 0.0f, p.x - box.max.x });
            const float dy = std::max({ box.min.y - p.y, 0.0f, p.y - box.max.y });
            const float dz = std::max({ box.min.z - p.z, 0.0f, p.z - box.max.z });
            return dx * dx + dy * dy + dz * dz;
        }

        struct MeshInfo
        {
            Aabb bounds;
            std::vector<float> positions;
            std::vector<uint32_t> indices;
            uint32_t revision = 0;
        };

        struct SkinInfo
        {
            std::vector<Aabb> boneBounds;
        };

        bool IsOpaque(const MaterialData* material)
        {
            return !material || ((material->flags & MaterialFlag_Transparent) == 0 && material->alphaCutoff <= 0.0f);
        }
    }

    struct OcclusionCuller::Impl
    {
#if KES_HAS_MOC
        MaskedOcclusionCulling* moc = nullptr;
#endif
        uint32_t width = 0;
        uint32_t height = 0;
        std::unordered_map<MeshHandle, MeshInfo> meshes;
        std::unordered_map<ModelHandle, SkinInfo> skins;
        uint64_t assetGeneration = ~0ull;

        std::unordered_set<uint32_t> occluded;
        struct Sphere
        {
            Vector3 center;
            float radius;
        };
        std::unordered_map<uint32_t, Sphere> skinnedBounds;

        OcclusionStats stats;

        const MeshInfo* GetMesh(const AssetSystem& assets, MeshHandle handle)
        {
            const uint32_t revision = assets.GetMeshRevision(handle);
            auto it = meshes.find(handle);
            if (it != meshes.end())
            {
                if (it->second.revision == revision)
                    return &it->second;
                meshes.erase(it);
            }
            const MeshData* mesh = assets.GetMesh(handle);
            if (!mesh || mesh->vertices.empty())
                return nullptr;
            MeshInfo info;
            info.revision = revision;
            info.positions.reserve(mesh->vertices.size() * 3);
            for (const MeshVertex& v : mesh->vertices)
            {
                info.bounds.Add({ v.px, v.py, v.pz });
                info.positions.insert(info.positions.end(), { v.px, v.py, v.pz });
            }
            if (mesh->indices.size() / 3 > kOccluderLodTriangles && !mesh->lods.empty())
            {
                const size_t baseCount = mesh->indices.size();
                for (const MeshSection& section : mesh->lods.back().sections)
                {
                    for (uint32_t i = section.firstIndex; i < section.firstIndex + section.indexCount; ++i)
                    {
                        const uint32_t index = i < baseCount ? mesh->indices[i] : mesh->lodIndices[i - baseCount];
                        info.indices.push_back(index);
                    }
                }
            }
            else
            {
                info.indices = mesh->indices;
            }
            info.indices.resize(info.indices.size() / 3 * 3);
            return &meshes.emplace(handle, std::move(info)).first->second;
        }

        const SkinInfo* GetSkin(const KModelData& model, ModelHandle handle)
        {
            auto it = skins.find(handle);
            if (it != skins.end())
                return &it->second;
            SkinInfo info;
            info.boneBounds.resize(model.bones.size());
            for (const KModelMesh& mesh : model.meshes)
            {
                for (const KModelVertex& v : mesh.vertices)
                {
                    for (int i = 0; i < 4; ++i)
                    {
                        if (v.boneWeights[i] > 0.0f && v.boneIndices[i] < info.boneBounds.size())
                            info.boneBounds[v.boneIndices[i]].Add({ v.px, v.py, v.pz });
                    }
                }
            }
            return &skins.emplace(handle, std::move(info)).first->second;
        }

        bool WorldBounds(const SceneObject& object, const AssetSystem& assets, Aabb& out, bool& outSkinned)
        {
            outSkinned = false;
            Vector3 scale;
            const Matrix4 world = SceneObjectMatrix(object, scale);
            const KModelData* model = object.model ? assets.GetModel(object.model) : nullptr;
            if (model && !model->bones.empty() && object.skinMatrixCount > 0)
            {
                outSkinned = true;
                const SkinInfo* skin = GetSkin(*model, object.model);
                const uint32_t count = std::min<uint32_t>(object.skinMatrixCount, static_cast<uint32_t>(skin->boneBounds.size()));
                out = {};
                for (uint32_t bone = 0; bone < count; ++bone)
                {
                    if (!skin->boneBounds[bone].Valid() || object.skinMatrices.size() < (bone + 1) * 16)
                        continue;
                    Matrix4 skinMatrix;
                    std::copy_n(object.skinMatrices.data() + bone * 16, 16, skinMatrix.m);
                    const Aabb box = TransformAabb(skin->boneBounds[bone], MatrixMultiply(skinMatrix, world));
                    out.Add(box.min);
                    out.Add(box.max);
                }
                return out.Valid();
            }
            const MeshInfo* mesh = object.mesh ? GetMesh(assets, object.mesh) : nullptr;
            if (!mesh || !mesh->bounds.Valid())
                return false;
            out = TransformAabb(mesh->bounds, world);
            return true;
        }
    };

    OcclusionCuller::OcclusionCuller() : m(std::make_unique<Impl>())
    {
#if KES_HAS_MOC
        m->moc = MaskedOcclusionCulling::Create();
        m->stats.supported = m->moc != nullptr;
#endif
    }

    OcclusionCuller::~OcclusionCuller()
    {
#if KES_HAS_MOC
        if (m && m->moc)
            MaskedOcclusionCulling::Destroy(m->moc);
#endif
    }

    OcclusionCuller::OcclusionCuller(OcclusionCuller&&) noexcept = default;

    OcclusionCuller& OcclusionCuller::operator=(OcclusionCuller&& other) noexcept
    {
        if (this != &other)
        {
#if KES_HAS_MOC
            if (m && m->moc)
                MaskedOcclusionCulling::Destroy(m->moc);
#endif
            m = std::move(other.m);
        }
        return *this;
    }

    void OcclusionCuller::Reset()
    {
        m->meshes.clear();
        m->skins.clear();
        m->occluded.clear();
        m->skinnedBounds.clear();
    }

    const OcclusionStats& OcclusionCuller::GetStats() const
    {
        return m->stats;
    }

    bool OcclusionCuller::IsOccluded(const SceneObject& object) const
    {
        return !m->occluded.empty() && m->occluded.count(object.id) != 0;
    }

    bool OcclusionCuller::GetSkinnedBounds(const SceneObject& object, Vector3& outCenter, float& outRadius) const
    {
        auto it = m->skinnedBounds.find(object.id);
        if (it == m->skinnedBounds.end())
            return false;
        outCenter = it->second.center;
        outRadius = it->second.radius;
        return true;
    }

    void OcclusionCuller::Update(const Scene& scene, const AssetSystem& assets, const Matrix4& viewProj, const Vector3& cameraPosition,
        float fovY, float aspect, bool enabled)
    {
        KES_ZONE(RENDER, "Occlusion culling");
        Impl& s = *m;
        if (s.assetGeneration != assets.GetGeneration())
        {
            Reset();
            s.assetGeneration = assets.GetGeneration();
        }
        s.occluded.clear();
        s.skinnedBounds.clear();
        const bool supported = s.stats.supported;
        s.stats = {};
        s.stats.supported = supported;
        s.stats.enabled = enabled && supported;

        const Frustum frustum = ExtractFrustum(viewProj);

        struct Candidate
        {
            const SceneObject* object;
            Aabb bounds;
            float distanceSq;
            bool skinned;
        };
        std::vector<Candidate> visible;
        const std::vector<SceneObject>& objects = scene.GetObjects();
        visible.reserve(objects.size());
        for (const SceneObject& object : objects)
        {
            if (!object.active)
                continue;
            Candidate c = { &object, {}, 0.0f, false };
            if (!s.WorldBounds(object, assets, c.bounds, c.skinned))
                continue;
            if (c.skinned)
                s.skinnedBounds[object.id] = { BoxCenter(c.bounds), BoxRadius(c.bounds) };
            if (!AabbInFrustum(frustum, c.bounds))
                continue;
            c.distanceSq = DistanceSqToBox(c.bounds, cameraPosition);
            visible.push_back(c);
        }

#if KES_HAS_MOC
        if (!s.stats.enabled)
            return;
        MaskedOcclusionCulling& moc = *s.moc;

        const uint32_t width = kBufferWidth;
        const uint32_t height = std::max(32u, (static_cast<uint32_t>(kBufferWidth / std::max(aspect, 0.1f)) + 3u) & ~3u);
        if (width != s.width || height != s.height)
        {
            moc.SetResolution(width, height);
            s.width = width;
            s.height = height;
        }
        moc.SetNearClipPlane(kCameraNearPlane);
        moc.ClearBuffer();

        std::vector<const Candidate*> occluders;
        for (const Candidate& c : visible)
        {
            const SceneObject& object = *c.object;
            if (c.skinned || object.occluder == OccluderMode::Never || !object.mesh)
                continue;
            if (object.occluder == OccluderMode::Auto)
            {
                if (ProjectedScreenSize(BoxCenter(c.bounds), BoxRadius(c.bounds), cameraPosition, fovY) < kMinOccluderScreenSize)
                    continue;
                const MeshData* mesh = assets.GetMesh(object.mesh);
                bool opaque = IsOpaque(assets.GetMaterial(object.material));
                if (mesh)
                    for (const MeshSection& section : mesh->sections)
                        opaque = opaque && IsOpaque(assets.GetMaterial(SectionMaterial(object, section.materialSlot)));
                if (!opaque)
                    continue;
            }
            occluders.push_back(&c);
        }
        std::sort(occluders.begin(), occluders.end(), [](const Candidate* a, const Candidate* b)
            { return a->distanceSq < b->distanceSq; });

        for (const Candidate* c : occluders)
        {
            const MeshInfo* mesh = s.GetMesh(assets, c->object->mesh);
            const uint32_t triangles = mesh ? static_cast<uint32_t>(mesh->indices.size() / 3) : 0;
            if (triangles == 0)
                continue;
            if (s.stats.occluders >= kMaxOccluders)
                break;
            if (s.stats.occluderTriangles + triangles > kMaxOccluderTriangles)
                continue;
            Vector3 scale;
            const Matrix4 modelToClip = MatrixMultiply(SceneObjectMatrix(*c->object, scale), viewProj);
            moc.RenderTriangles(mesh->positions.data(), mesh->indices.data(), static_cast<int>(triangles), modelToClip.m,
                MaskedOcclusionCulling::BACKFACE_NONE, MaskedOcclusionCulling::CLIP_PLANE_ALL,
                MaskedOcclusionCulling::VertexLayout(12, 4, 8));
            ++s.stats.occluders;
            s.stats.occluderTriangles += triangles;
        }

        if (s.stats.occluders > 0)
        {
            for (const Candidate& c : visible)
            {
                if (!c.object->occlusionCulled)
                    continue;
                ++s.stats.tested;
                float xmin = FLT_MAX, ymin = FLT_MAX, xmax = -FLT_MAX, ymax = -FLT_MAX, wmin = FLT_MAX;
                bool crossesNear = false;
                for (int i = 0; i < 8 && !crossesNear; ++i)
                {
                    const Aabb& b = c.bounds;
                    const Vector3 p = { i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z };
                    const float* v = viewProj.m;
                    const float x = p.x * v[0] + p.y * v[4] + p.z * v[8] + v[12];
                    const float y = p.x * v[1] + p.y * v[5] + p.z * v[9] + v[13];
                    const float w = p.x * v[3] + p.y * v[7] + p.z * v[11] + v[15];
                    if (w <= kCameraNearPlane)
                    {
                        crossesNear = true;
                        break;
                    }
                    xmin = std::min(xmin, x / w);
                    xmax = std::max(xmax, x / w);
                    ymin = std::min(ymin, y / w);
                    ymax = std::max(ymax, y / w);
                    wmin = std::min(wmin, w);
                }
                if (crossesNear)
                    continue;
                xmin = std::max(xmin, -1.0f);
                ymin = std::max(ymin, -1.0f);
                xmax = std::min(xmax, 1.0f);
                ymax = std::min(ymax, 1.0f);
                if (moc.TestRect(xmin, ymin, xmax, ymax, wmin) == MaskedOcclusionCulling::OCCLUDED)
                {
                    s.occluded.insert(c.object->id);
                    ++s.stats.occluded;
                }
            }
        }
        KES_PROFILE_PLOT("Occluders", static_cast<int64_t>(s.stats.occluders));
        KES_PROFILE_PLOT("Occluded objects", static_cast<int64_t>(s.stats.occluded));
#else
        (void)fovY;
        (void)aspect;
#endif
    }

    void UpdateOcclusionCulling(OcclusionCuller& culler, const SceneState& state, const GraphicsOptions& options, const Scene& scene,
        const AssetSystem& assets, const Matrix4& viewProj, const Vector3& cameraPosition, float fovY, float aspect)
    {
        culler.Update(scene, assets, viewProj, cameraPosition, fovY, aspect, options.occlusionCulling && !state.occlusionDisabled);
    }
}
