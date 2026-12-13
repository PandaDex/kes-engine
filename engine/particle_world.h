#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "engine_types.h"
#include "material.h"
#include "mesh.h"
#include "particle_sim.h"

class AssetSystem;
class CollisionWorld;
class Scene;

using ParticleSystemHandle = uint32_t;

class ParticleWorld
{
public:
    void Init(AssetSystem* assets, CollisionWorld* collision, Scene* scene);
    void Clear();

    const ParticleSystemData* LoadSystem(const std::string& path);

    // autoDestroy: removed once it completes (one-shot effects).
    ParticleSystemHandle Spawn(const std::string& path, const Vector3& position, const Vector3& rotation = {}, bool autoDestroy = true,
        const Vector3& scale = { 1.0f, 1.0f, 1.0f });
    // Editor previews of unsaved edits; the data is copied and never auto-destroyed.
    ParticleSystemHandle SpawnFromData(const ParticleSystemData& data, const Vector3& position,
        std::vector<std::string>* outErrors = nullptr);
    ParticleSystemInstance* Find(ParticleSystemHandle handle);
    void Destroy(ParticleSystemHandle handle);

    void Update(float dt);

    size_t GetSystemCount() const { return systems.size(); }
    uint32_t GetParticleCount() const;

private:
    struct RendererAssets
    {
        MaterialHandle material = 0;
        MeshHandle mesh = 0;
    };
    struct CachedSystem
    {
        ParticleSystemData data;
        bool loaded = false;
        std::vector<std::vector<RendererAssets>> assets;
    };
    struct Entry
    {
        std::unique_ptr<ParticleSystemInstance> instance;
        CachedSystem* cached = nullptr;
        bool autoDestroy = false;
    };

    void BuildRenderData();
    CachedSystem* LoadCached(const std::string& path);
    void LoadRendererAssets(CachedSystem& cached);

    AssetSystem* assets = nullptr;
    CollisionWorld* collision = nullptr;
    Scene* scene = nullptr;
    std::unordered_map<std::string, std::unique_ptr<CachedSystem>> cache;
    std::unordered_map<ParticleSystemHandle, Entry> systems;
    std::unordered_map<ParticleSystemHandle, std::unique_ptr<CachedSystem>> dataSystems;
    ParticleSystemHandle nextHandle = 1;
};
