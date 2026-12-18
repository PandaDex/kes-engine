#pragma once
#include <string>
#include <utility>
#include <vector>
#include "scene.h"
#include "asset_system.h"
#include "collision_world.h"
#include "audio_system.h"
#include "game_context.h"
#include "entity_world.h"
#include "map_file.h"
#include "map_script.h"
#include "particle_world.h"

struct InputState;

class World
{
public:
    bool Init(Camera* mainCamera = nullptr, InputState* input = nullptr);
    void Shutdown();
    void Update(float dt);
    void FixedUpdate(float fixedDt);
    bool LoadMap(const char* mapName);
    const std::string& GetCurrentMapName() const { return currentMapName; }
    const std::string& GetLastMapLoadError() const { return lastMapLoadError; }
    void SetPaused(bool paused);
    bool IsPaused() const { return paused; }
    void QueueMapLoad(const std::string& mapName);
    void SetDeferMapLoads(bool defer) { deferMapLoads = defer; }
    bool HasPendingMapLoad() const { return !pendingMapLoad.empty(); }
    std::string TakePendingMapLoad();
    uint64_t GetLevelGeneration() const { return levelGeneration; }
    void RegisterEntityClass(EntityClass entityClass);
    void SetPlayerClassName(const std::string& className);
    const std::string& GetPlayerClassName() const;

    Scene& GetScene();
    const Scene& GetScene() const;

    AssetSystem& GetAssets();
    const AssetSystem& GetAssets() const;

    AudioSystem& GetAudio();

    GameContext& GetGameContext();
    const GameContext& GetGameContext() const;

    EntityWorld& GetEntities() { return entities; }
    const EntityWorld& GetEntities() const { return entities; }

    MapScriptSystem& GetMapScript() { return mapScript; }
    const EntityClassRegistry& GetEntityClasses() const { return entities.GetClasses(); }
    ParticleWorld& GetParticles() { return particles; }

private:
    void ClearLevelState();
    void InstantiateMap(const CompiledMap& map);
    void LinkMapScript(const CompiledMap& map, const std::vector<EntityHandle>& spawned);
    EntityHandle CreatePlayerEntity();
    void SyncContext();

private:
    Scene scene;
    AssetSystem assets;
    CollisionWorld collision;
    AudioSystem audio;
    GameContext gameContext;
    MapScriptSystem mapScript;
    ParticleWorld particles;
    EntityWorld entities;
    std::string pendingMapLoad;
    std::string currentMapName;
    std::string lastMapLoadError;
    std::string playerClassName;
    bool paused = false;
    bool initialized = false;
    bool deferMapLoads = false;
    uint64_t levelGeneration = 0;
};
