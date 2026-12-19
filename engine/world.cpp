#include "world.h"
#include "crash_reporter.h"
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <algorithm>
#include "camera.h"
#include "engine_configuration.h"
#include "ent_camera.h"
#include "ent_player_start.h"
#include "input.h"
#include "logger.h"
#include "text_parse_utils.h"
#include "profiler.h"

namespace
{
    constexpr const char* kBuiltInPlayerClassName = ENGINE_DEFAULT_PLAYER_CLASS_NAME;

    std::string ExpandShortMapName(std::string name)
    {
        const size_t slash = name.find_last_of("/\\");
        if (name.find('.', slash == std::string::npos ? 0 : slash) == std::string::npos)
            name += ".mapc";
        if (slash == std::string::npos)
            name = "maps/" + name;
        return name;
    }

    std::string FormatVector(const Vector3& v)
    {
        char buffer[96];
        std::snprintf(buffer, sizeof(buffer), "%g %g %g", v.x, v.y, v.z);
        return buffer;
    }

    // The axis swap mirrors the geometry, which flips winding, so every triangle is re-wound.
    MeshData ConvertMesh(const MapMesh& source)
    {
        MeshData mesh;
        mesh.vertices.reserve(source.vertices.size());
        for (const MapVertex& v : source.vertices)
        {
            const Vector3 p = ConvertMapPosition(v.position);
            const Vector3 n = Vector3Normalize(ConvertMapDirection(v.normal));
            mesh.vertices.push_back({ p.x, p.y, p.z, n.x, n.y, n.z, v.u, v.v, 1.0f, 1.0f, 1.0f, 1.0f });
        }
        mesh.indices.reserve(source.indices.size());
        for (size_t i = 0; i + 2 < source.indices.size(); i += 3)
        {
            mesh.indices.push_back(source.indices[i]);
            mesh.indices.push_back(source.indices[i + 2]);
            mesh.indices.push_back(source.indices[i + 1]);
        }
        return mesh;
    }

    MapEntityGeometry::Hull ConvertHull(const MapBrush& brush)
    {
        MapEntityGeometry::Hull hull;
        const float scale = GetMapUnitScale();
        hull.planes.reserve(brush.planes.size());
        for (const MapPlane& plane : brush.planes)
            hull.planes.push_back({ ConvertMapDirection(plane.normal), plane.dist * scale });
        const Vector3 a = ConvertMapPosition(brush.mins);
        const Vector3 b = ConvertMapPosition(brush.maxs);
        hull.boundsMin = { std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z) };
        hull.boundsMax = { std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z) };
        return hull;
    }
}

bool World::Init(Camera* mainCamera, InputState* input)
{
    KES_ZONE_FN(WORLD);
    EngineLog("World initialization begin.");
    Shutdown();
    gameContext.mainCamera = mainCamera;
    gameContext.input = input;

    if (playerClassName.empty())
        playerClassName = kBuiltInPlayerClassName;

    if (!audio.Init())
    {
        EngineLog("World initialization failed while starting audio.");
        return false;
    }

    SyncContext();
    entities.ResetClasses();
    initialized = true;
    EngineLog("World initialization complete.");
    return true;
}

void World::Shutdown()
{
    KES_ZONE_FN(WORLD);
    const bool wasInitialized = initialized;
    initialized = false;
    if (wasInitialized)
        EngineLog("World shutdown begin.");
    pendingMapLoad.clear();
    currentMapName.clear();
    paused = false;
    ClearLevelState();
    audio.Shutdown();
    assets.Clear();
    gameContext.mainCamera = nullptr;
    gameContext.input = nullptr;
    SyncContext();
    if (wasInitialized)
        EngineLog("World shutdown complete.");
}

void World::Update(float dt)
{
    KES_ZONE_FN(WORLD);
    // While paused, entity-set scene state (fog, post-process volumes) is kept so the paused frame looks the same.
    if (!paused)
    {
        scene.GetFog() = {};
        scene.ClearSubmittedPostProcessLayers();
        scene.ClearSubmittedPointLights();
        scene.ClearSubmittedWaterSurfaces();
        scene.UpdateWaterRipples(dt);
        entities.StartPending();
        entities.RunPhase(SystemPhase::Update, dt);
        entities.RunPhase(SystemPhase::Animation, dt);
        mapScript.Update(dt);
        entities.StartPending();
        entities.RunPhase(SystemPhase::Transforms, dt);
        entities.RunPhase(SystemPhase::RenderSync, dt);
        entities.RunPhase(SystemPhase::AudioSync, dt);
        entities.Flush();
        particles.Update(dt);
    }
    scene.ResolvePostProcess();
    if (gameContext.mainCamera)
    {
        AudioListener listener = {};
        listener.position = CameraGetPosition(*gameContext.mainCamera);
        listener.forward = CameraGetForward(*gameContext.mainCamera);
        listener.up = CameraGetUp(*gameContext.mainCamera);
        audio.SetListener(listener);
    }
    audio.Update(dt);

    if (pendingMapLoad.empty() || deferMapLoads)
        return;

    std::string mapName = std::move(pendingMapLoad);
    pendingMapLoad.clear();
    LoadMap(mapName.c_str());
}

void World::FixedUpdate(float fixedDt)
{
    KES_ZONE_FN(WORLD);
    if (paused)
        return;
    entities.StartPending();
    entities.RunPhase(SystemPhase::Think, fixedDt);
    entities.RunPhase(SystemPhase::Movement, fixedDt);
    entities.RunPhase(SystemPhase::PrePhysics, fixedDt);
    collision.Step(fixedDt);
    entities.RunPhase(SystemPhase::PostPhysics, fixedDt);
    entities.RunPhase(SystemPhase::Touch, fixedDt);
}

void World::SetPaused(bool pause)
{
    if (paused == pause)
        return;
    paused = pause;
    audio.SetPaused(pause);
    EngineLogf("World %s.", pause ? "paused" : "resumed");
}

bool World::LoadMap(const char* mapName)
{
    KES_ZONE_FN(WORLD);
    KES_ZONE_TEXTF(WORLD, "%s", mapName ? mapName : "<null>");
    if ((entities.IsUpdating() || mapScript.IsDispatching()) && mapName && mapName[0])
    {
        QueueMapLoad(mapName);
        return true;
    }
    EngineLogf("Loading map: %s", mapName ? mapName : "<null>");

    CompiledMap map;
    std::string error;
    std::string shortName;
    bool loaded = mapName && mapName[0] && LoadCompiledMap(mapName, map, &error);
    if (!loaded && mapName && mapName[0])
    {
        shortName = ExpandShortMapName(mapName);
        if (shortName != mapName && LoadCompiledMap(shortName.c_str(), map, nullptr))
        {
            mapName = shortName.c_str();
            loaded = true;
        }
        else if (shortName != mapName)
            error += " (also tried " + shortName + ")";
    }
    lastMapLoadError.clear();
    if (!loaded)
    {
        lastMapLoadError = (mapName && mapName[0]) ? error : "No map name given.";
        // Read before anything is torn down, so a bad map name leaves the current level playable.
        EngineLogf("LoadMap failed for %s: %s%s", mapName ? mapName : "<null>", error.c_str(),
            currentMapName.empty() ? "" : " Keeping the current level.");
        return false;
    }

    ClearLevelState();
    assets.Clear();
    InstantiateMap(map);
    currentMapName = mapName;
    ++levelGeneration;
    CrashReporterSetTag("map", mapName);

    if (!CreatePlayerEntity().IsValid())
        EngineLogf("No player entity was created for %s (player class \"%s\").", mapName, playerClassName.c_str());
    entities.StartPending();
    // Fog and post-process volumes reach the scene now, not on the first unpaused update.
    entities.RunPhase(SystemPhase::RenderSync, 0.0f);
    EngineLogf("Map loaded successfully: %s (%zu meshes, %zu brushes, %zu entities, %zu materials).",
        mapName ? mapName : "<null>", map.meshes.size(), map.brushes.size(), map.entities.size(), map.materials.size());
    return true;
}

std::string World::TakePendingMapLoad()
{
    std::string mapName = std::move(pendingMapLoad);
    pendingMapLoad.clear();
    return mapName;
}

void World::QueueMapLoad(const std::string& mapName)
{
    pendingMapLoad = mapName;
    EngineLogf("Queued map load: %s", mapName.c_str());
}

void World::RegisterEntityClass(EntityClass entityClass)
{
    if (!entityClass.name.empty())
        entities.AddClass(std::move(entityClass));
}

void World::SetPlayerClassName(const std::string& className)
{
    if (className.empty())
        return;

    playerClassName = className;
}

const std::string& World::GetPlayerClassName() const
{
    return playerClassName;
}

Scene& World::GetScene()
{
    return scene;
}

const Scene& World::GetScene() const
{
    return scene;
}

AudioSystem& World::GetAudio()
{
    return audio;
}

AssetSystem& World::GetAssets()
{
    return assets;
}

const AssetSystem& World::GetAssets() const
{
    return assets;
}

GameContext& World::GetGameContext()
{
    return gameContext;
}

const GameContext& World::GetGameContext() const
{
    return gameContext;
}

void World::ClearLevelState()
{
    KES_ZONE_FN(WORLD);
    entities.DestroyAll();
    particles.Clear();
    mapScript.Clear();
    collision.Clear();
    audio.ClearAcousticGeometry();
    scene.Clear();
    gameContext.activeCamera = {};
    SyncContext();
}

void World::InstantiateMap(const CompiledMap& map)
{
    KES_ZONE_FN(WORLD);
    MaterialHandle defaultMaterial = 0;
    auto getDefaultMaterial = [&]()
    {
        if (defaultMaterial == 0)
            defaultMaterial = assets.CreateMaterial(MaterialData{});
        return defaultMaterial;
    };
    std::vector<MaterialHandle> materials(map.materials.size(), 0);
    for (size_t i = 0; i < map.materials.size(); ++i)
    {
        if (!map.materials[i].empty())
        {
            materials[i] = assets.LoadMaterial(map.materials[i].c_str());
            if (materials[i] == 0)
                EngineLogf("Map material %s could not be loaded; using the default material.", map.materials[i].c_str());
        }
        if (materials[i] == 0)
            materials[i] = getDefaultMaterial();
    }
    auto materialFor = [&](uint32_t index)
    {
        return index < materials.size() ? materials[index] : getDefaultMaterial();
    };

    const bool acoustics = audio.IsSpatialAudioActive();
    std::vector<AcousticMesh> acousticMeshes;
    for (const MapMesh& mesh : map.meshes)
    {
        if (mesh.entity >= 0 || mesh.indices.empty())
            continue;
        SceneObject object = {};
        MeshData converted = ConvertMesh(mesh);
        object.material = materialFor(mesh.material);
        if (acoustics)
            acousticMeshes.push_back(MakeAcousticMesh(converted, assets.GetMaterialPhysics(object.material)));
        object.mesh = assets.CreateMesh(std::move(converted));
        object.transform.scale = { 1.0f, 1.0f, 1.0f };
        scene.CreateObject(object);
    }
    if (acoustics)
        audio.SetAcousticGeometry(acousticMeshes);
    for (const MapBrush& brush : map.brushes)
    {
        if (brush.entity >= 0 || brush.planes.empty())
            continue;
        const MapEntityGeometry::Hull hull = ConvertHull(brush);
        collision.AddConvex({}, hull.planes, hull.boundsMin, hull.boundsMax);
    }

    std::vector<EntityHandle> spawned(map.entities.size());
    std::vector<MapEntityGeometry> geometries;
    for (size_t index = 0; index < map.entities.size(); ++index)
    {
        const MapEntity& source = map.entities[index];
        EntitySpawnDesc desc;
        desc.className = source.className;
        desc.name = source.name;
        desc.guid = source.guid;
        desc.position = ConvertMapPosition(source.origin);
        desc.rotation = ConvertMapAngles(source.angles);
        if (source.solid)
            desc.keys.emplace_back("Size", FormatVector(ConvertMapExtents(source.maxs - source.mins)));
        desc.keys.insert(desc.keys.end(), source.keyValues.begin(), source.keyValues.end());

        MapEntityGeometry geometry;
        if (source.solid)
        {
            const Vector3 a = ConvertMapPosition(source.mins);
            const Vector3 b = ConvertMapPosition(source.maxs);
            geometry.boundsMin = { std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z) };
            geometry.boundsMax = { std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z) };
            for (const MapMesh& mesh : map.meshes)
            {
                if (mesh.entity == static_cast<int32_t>(index) && !mesh.indices.empty())
                    geometry.meshes.push_back({ assets.CreateMesh(ConvertMesh(mesh)), materialFor(mesh.material) });
            }
            for (const MapBrush& brush : map.brushes)
            {
                if (brush.entity == static_cast<int32_t>(index) && !brush.planes.empty())
                    geometry.hulls.push_back(ConvertHull(brush));
            }
            desc.geometry = &geometry;
        }

        const EntityHandle entity = entities.Spawn(desc);
        if (!entity.IsValid())
        {
            EngineLogf("Map entity class \"%s\" is not registered; skipped.", source.className.c_str());
            continue;
        }
        spawned[index] = entity;
        if (source.guid.IsValid() && entities.GetGuid(entity) != source.guid)
            EngineLogf("Map entity \"%s\" (%s) reuses GUID %s; it keeps a runtime GUID and links to it are lost.",
                source.name.c_str(), source.className.c_str(), source.guid.ToString().c_str());
    }

    LinkMapScript(map, spawned);
}

// Mismatched ports are logged but kept: ports are only a declaration.
void World::LinkMapScript(const CompiledMap& map, const std::vector<EntityHandle>& spawned)
{
    EcsWorld& ecs = entities.GetEcs();
    const EntityClassRegistry& classes = entities.GetClasses();
    for (size_t index = 0; index < map.entities.size(); ++index)
    {
        const MapEntity& source = map.entities[index];
        const EntityHandle entity = spawned[index];
        if (!entity.IsValid() || source.outputs.empty())
            continue;

        for (const MapConnection& connection : source.outputs)
        {
            if (!classes.HasOutput(ecs, entity, connection.output))
                EngineLogf("MapScript: %s \"%s\" has no output \"%s\".",
                    source.className.c_str(), source.name.c_str(), connection.output.c_str());

            const EntityHandle target = entities.FindByGuid(connection.target);
            if (!target.IsValid())
                EngineLogf("MapScript: %s \"%s\" output \"%s\" targets %s, which is not in the map.",
                    source.className.c_str(), source.name.c_str(), connection.output.c_str(),
                    connection.target.ToString().c_str());
            else if (connection.input != "Kill" && !classes.HasInput(ecs, target, connection.input))
                EngineLogf("MapScript: the target of %s \"%s\" output \"%s\" has no input \"%s\".",
                    source.className.c_str(), source.name.c_str(), connection.output.c_str(), connection.input.c_str());

            MapScriptLink link;
            link.output = connection.output;
            link.target = connection.target;
            link.input = connection.input;
            link.parameter = connection.param;
            link.delay = connection.delay;
            link.once = connection.once;
            mapScript.AddLink(entities.GetGuid(entity), std::move(link));
        }
    }
    if (const size_t count = mapScript.GetLinkCount())
        EngineLogf("MapScript: %zu link(s) loaded.", count);
}

EntityHandle World::CreatePlayerEntity()
{
    KES_ZONE_FN(WORLD);
    if (!gameContext.input)
        return {};

    Vector3 spawnPosition = {};
    Vector3 spawnRotation = {};
    if (const EntityHandle playerStart = entities.FindFirst<PlayerStartComponent>(); playerStart.IsValid())
    {
        spawnPosition = entities.GetPosition(playerStart);
        spawnRotation = entities.GetRotation(playerStart);
    }
    else if (gameContext.mainCamera)
    {
        spawnPosition = CameraGetPosition(*gameContext.mainCamera);
        spawnRotation = { gameContext.mainCamera->pitch, gameContext.mainCamera->yaw, 0.0f };
    }

    bool startupCamera = false;
    for (auto [entity, camera] : entities.GetEcs().QueryAll<const CameraComponent>())
        startupCamera = startupCamera || camera.activateOnStart;
    if (!startupCamera)
    {
        EntitySpawnDesc camera;
        camera.className = "CameraEntity";
        camera.position = spawnPosition;
        camera.rotation = spawnRotation;
        camera.keys = { { "Active", "1" }, { "PlayerControlled", "1" } };
        entities.Spawn(camera);
    }

    EntitySpawnDesc player;
    player.className = playerClassName;
    player.name = kPlayerTag;
    player.position = spawnPosition;
    player.rotation = spawnRotation;
    EntityHandle entity = entities.Spawn(player);
    if (!entity.IsValid() && playerClassName != kBuiltInPlayerClassName)
    {
        EngineLogf("Player class %s is not registered. Falling back to %s.", playerClassName.c_str(), kBuiltInPlayerClassName);
        player.className = kBuiltInPlayerClassName;
        entity = entities.Spawn(player);
    }
    return entity;
}

void World::SyncContext()
{
    gameContext.world = this;
    gameContext.scene = &scene;
    gameContext.assets = &assets;
    gameContext.audio = &audio;
    gameContext.collision = &collision;
    gameContext.entities = &entities;
    gameContext.mapScript = &mapScript;
    gameContext.particles = &particles;
    particles.Init(&assets, &collision, &scene);
    mapScript.SetGameContext(&gameContext);
    entities.SetGameContext(&gameContext);
}
