#pragma once
#include <cstdint>
#include <memory>
#include "render_common.h"

class AssetSystem;
class Scene;
struct GraphicsOptions;
struct SceneObject;
struct SceneState;

namespace render
{
    struct OcclusionStats
    {
        bool supported = false;
        bool enabled = false;
        uint32_t occluders = 0;
        uint32_t occluderTriangles = 0;
        uint32_t tested = 0;
        uint32_t occluded = 0;
    };

    class OcclusionCuller
    {
    public:
        OcclusionCuller();
        ~OcclusionCuller();
        OcclusionCuller(OcclusionCuller&&) noexcept;
        OcclusionCuller& operator=(OcclusionCuller&&) noexcept;

        void Update(const Scene& scene, const AssetSystem& assets, const Matrix4& viewProj, const Vector3& cameraPosition,
            float fovY, float aspect, bool enabled);
        bool IsOccluded(const SceneObject& object) const;
        bool GetSkinnedBounds(const SceneObject& object, Vector3& outCenter, float& outRadius) const;

        const OcclusionStats& GetStats() const;

        void Reset();

    private:
        struct Impl;
        std::unique_ptr<Impl> m;
    };

    void UpdateOcclusionCulling(OcclusionCuller& culler, const SceneState& state, const GraphicsOptions& options, const Scene& scene,
        const AssetSystem& assets, const Matrix4& viewProj, const Vector3& cameraPosition, float fovY, float aspect);
}
