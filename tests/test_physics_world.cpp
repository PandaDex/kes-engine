#include <algorithm>
#include <cmath>
#include "test_framework.h"
#include "camera.h"
#include "ent_brush.h"
#include "ent_player.h"
#include "ent_skinned_model.h"
#include "ent_water_volume.h"
#include "entity_world.h"
#include "file_paths.h"
#include "input.h"
#include "anim_blend_tree.h"
#include "animation_clip.h"
#include "kmodel.h"
#include "render_common.h"
#include "world.h"

// Runs the real startup map without a window or renderer. The map is edited
// freely, so nothing here assumes its layout beyond there being something to
// stand on below the player start.
namespace
{
    constexpr float kFixedDt = 1.0f / 50.0f;

    std::string GameContentDirectory()
    {
        const std::string roots = KES_TEST_CONTENT_DIRS;
        return roots.substr(0, roots.find('|'));
    }

    std::string EngineAssetDirectory()
    {
        const std::string roots = KES_TEST_CONTENT_DIRS;
        return roots.substr(roots.find('|') + 1);
    }

    struct LoadedWorld
    {
        Camera camera;
        InputState input;
        World world;

        LoadedWorld()
        {
            SetAssetRootOverride(GameContentDirectory().c_str());
            REQUIRE(world.Init(&camera, &input));
            REQUIRE(world.LoadMap("maps/startup.mapc"));
        }

        ~LoadedWorld()
        {
            world.Shutdown();
            SetAssetRootOverride("");
        }

        CollisionWorld& Collision() { return *world.GetGameContext().collision; }
        EntityWorld& Entities() { return world.GetEntities(); }
        EntityHandle PlayerEntity() { return Entities().FindFirst<PlayerComponent>(); }
        EntityHandle Spawn(const char* className, const MapEntityGeometry* geometry = nullptr)
        {
            EntitySpawnDesc desc;
            desc.className = className;
            desc.geometry = geometry;
            const EntityHandle entity = Entities().Spawn(desc);
            REQUIRE(entity.IsValid());
            return entity;
        }
        void Set(EntityHandle entity, const std::string& key, const std::string& value)
        {
            CHECK(Entities().GetClasses().ApplyKey(Entities().GetEcs(), entity, key, value));
        }
        void Teleport(EntityHandle entity, const Vector3& position) { Entities().Teleport(entity, position); }
        Vector3 Pos(EntityHandle entity) { return Entities().GetPosition(entity); }
        ModelComponent& Model(EntityHandle entity) { return *Entities().Get<ModelComponent>(entity); }
        bool Owns(EntityHandle entity, ColliderHandle collider) { return collider != 0 && Entities().FindColliderOwner(collider) == entity; }

        // Like the engine loop: fixed steps from an accumulator, then a frame update.
        void RunFrames(int frames, float frameDt)
        {
            for (int frame = 0; frame < frames; ++frame)
            {
                accumulator += frameDt;
                while (accumulator >= kFixedDt)
                {
                    world.FixedUpdate(kFixedDt);
                    accumulator -= kFixedDt;
                }
                world.GetGameContext().fixedStepAlpha = accumulator / kFixedDt;
                world.Update(frameDt);
            }
        }
        float accumulator = 0.0f;

        void Run(int steps)
        {
            for (int step = 0; step < steps; ++step)
            {
                world.FixedUpdate(kFixedDt);
                world.Update(kFixedDt);
            }
        }

        // A point clear of the player, above something solid. Returns the
        // height of that surface.
        float FindDropPoint(Vector3& outPoint)
        {
            const Vector3 player = Pos(PlayerEntity());
            for (float side : { 2.0f, -2.0f, 4.0f, -4.0f })
            {
                outPoint = { player.x + side, player.y + 3.0f, player.z };
                std::vector<RaycastHit> hits;
                Collision().RaycastAll({ outPoint, { 0.0f, -1.0f, 0.0f } }, hits);
                if (!hits.empty() && hits[0].distance > 1.5f && hits[0].normal.y > 0.7f)
                    return hits[0].point.y;
            }
            return -1e9f;
        }
    };

    // "upper" sits 1 unit above "lower" and the bend clip turns it 90 degrees about Z,
    // so a point at its tip moves from (0, 2, 0) to (-1, 1, 0).
    KModelData MakeBenderModel()
    {
        KModelData model;
        KModelMesh mesh;
        mesh.vertices.resize(3);
        mesh.vertices[1].px = 0.1f;
        mesh.vertices[2].py = 2.0f;
        mesh.indices = { 0, 1, 2 };
        mesh.primitives.push_back({ 0, 3, -1 });
        model.meshes.push_back(mesh);
        KModelNode meshNode;
        meshNode.meshIndex = 0;
        KModelNode lower;
        lower.name = "lower";
        lower.boneIndex = 0;
        KModelNode upper;
        upper.name = "upper";
        upper.parentIndex = 1;
        upper.boneIndex = 1;
        upper.translation[1] = 1.0f;
        model.nodes = { meshNode, lower, upper };
        KModelBone lowerBone;
        lowerBone.name = "lower";
        lowerBone.nodeIndex = 1;
        KModelBone upperBone;
        upperBone.name = "upper";
        upperBone.nodeIndex = 2;
        upperBone.parentBoneIndex = 0;
        upperBone.inverseBindMatrix[13] = -1.0f;
        model.bones = { lowerBone, upperBone };
        KModelCollider tip;
        tip.shape = KModelColliderShape::Sphere;
        tip.boneIndex = 1;
        tip.center[1] = 1.0f;
        tip.radius = 0.2f;
        model.colliders.push_back(tip);
        return model;
    }

    AnimationClipData MakeBendClip()
    {
        AnimationClipData clip;
        clip.duration = 1.0f;
        clip.looping = false;
        AnimationNodeTrack track;
        track.nodeIndex = 2;
        track.rotationKeys = { { 0.0f, { 0.0f, 0.0f, 0.0f, 1.0f } }, { 1.0f, { 0.0f, 0.0f, 0.70710678f, 0.70710678f } } };
        clip.tracks.push_back(track);
        return clip;
    }

    Vector3 RunBallScene()
    {
        LoadedWorld loaded;
        Vector3 start;
        REQUIRE(loaded.FindDropPoint(start) > -1e8f);

        EntityHandle balls[3] = {};
        for (int i = 0; i < 3; ++i)
        {
            balls[i] = loaded.Spawn("SkinnedModelEntity");
            loaded.Set(balls[i], "Model", "meshes/ball.mdl");
            loaded.Set(balls[i], "Collider", "Sphere");
            loaded.Set(balls[i], "Dynamic", "true");
            loaded.Set(balls[i], "Restitution", "0.5");
            loaded.Set(balls[i], "Scale", "0.25 0.25 0.25");
            loaded.Teleport(balls[i], start + Vector3{ i * 0.3f, i * 1.0f, 0.0f });
        }
        loaded.Run(400);
        return loaded.Pos(balls[1]) + loaded.Pos(balls[2]) * 3.0f;
    }
}

TEST_CASE("world: the mover can't pass a surface of the startup map")
{
    LoadedWorld loaded;
    REQUIRE(loaded.PlayerEntity().IsValid());

    Vector3 position;
    const float surface = loaded.FindDropPoint(position);
    REQUIRE(surface > -1e8f);

    position.y = surface + 4.0f;
    for (int step = 0; step < 100; ++step)
        position = loaded.Collision().MoveCapsule(position, { 0.0f, -0.25f, 0.0f }, 0.35f, 0.9f);
    CHECK_NEAR(position.y, surface + 0.35 + 0.9, 0.05);
}

TEST_CASE("world: a dynamic model falls onto the map and stays there")
{
    LoadedWorld loaded;
    Vector3 start;
    const float surface = loaded.FindDropPoint(start);
    REQUIRE(surface > -1e8f);

    const EntityHandle ball = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(ball, "Model", "meshes/ball.mdl");
    loaded.Set(ball, "Collider", "Sphere");
    loaded.Set(ball, "Dynamic", "true");
    loaded.Set(ball, "Scale", "0.25 0.25 0.25");
    loaded.Teleport(ball, start);

    loaded.Run(300);
    CHECK(loaded.Pos(ball).y < start.y - 0.5f);
    CHECK(loaded.Pos(ball).y > surface);
}

TEST_CASE("world: a model's own colliders make it a dynamic body")
{
    LoadedWorld loaded;
    Vector3 start;
    const float surface = loaded.FindDropPoint(start);
    REQUIRE(surface > -1e8f);

    kestest::TempDir dir;
    KModelData model;
    REQUIRE(LoadKModelFile((GameContentDirectory() + "/meshes/ball.mdl").c_str(), model));
    KModelCollider collider;
    collider.shape = KModelColliderShape::Sphere;
    collider.radius = 0.3f;
    model.colliders = { collider };   // ball.mdl may carry its own colliders
    const std::string path = dir.File("ball_with_collider.mdl");
    REQUIRE(SaveKModelFile(path.c_str(), model));

    const EntityHandle ball = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(ball, "Model", path);
    loaded.Set(ball, "Dynamic", "true");
    loaded.Teleport(ball, start);

    loaded.Run(300);
    CHECK(loaded.Pos(ball).y < start.y - 0.5f);
    CHECK_NEAR(loaded.Pos(ball).y, surface + 0.3, 0.05);
}

TEST_CASE("world: colliders on bones follow the animation")
{
    LoadedWorld loaded;
    kestest::TempDir dir;

    KModelData model = MakeBenderModel();
    const std::string modelPath = dir.File("bender.mdl");
    REQUIRE(SaveKModelFile(modelPath.c_str(), model));

    const AnimationClipData clip = MakeBendClip();
    const std::string clipPath = dir.File("bend.anim");
    REQUIRE(SaveAnimationClipFile(clipPath.c_str(), clip));

    const Vector3 origin = { 500.0f, 500.0f, 500.0f };
    const EntityHandle bender = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(bender, "Model", modelPath);
    loaded.Set(bender, "AnimClip", clipPath);
    loaded.Teleport(bender, origin);
    loaded.Run(1);

    const auto hitAt = [&](float x, float y)
    {
        RaycastHit hit;
        const bool found = loaded.Collision().Raycast({ { origin.x + x, origin.y + y + 3.0f, origin.z }, { 0.0f, -1.0f, 0.0f } }, hit);
        return found && loaded.Owns(bender, hit.other) ? origin.y + y + 3.0f - hit.distance : -1e9f;
    };
    CHECK_NEAR(hitAt(0.0f, 2.0f), origin.y + 2.2f, 0.05);

    loaded.Run(75);
    CHECK_NEAR(hitAt(-1.0f, 1.0f), origin.y + 1.2f, 0.05);
    CHECK(hitAt(0.0f, 2.0f) < -1e8f);
}

TEST_CASE("world: bone colliders settle on the pose when frames run several physics steps")
{
    LoadedWorld loaded;
    kestest::TempDir dir;
    const std::string modelPath = dir.File("bender.mdl");
    REQUIRE(SaveKModelFile(modelPath.c_str(), MakeBenderModel()));
    const std::string clipPath = dir.File("bend.anim");
    REQUIRE(SaveAnimationClipFile(clipPath.c_str(), MakeBendClip()));

    const Vector3 origin = { 500.0f, 500.0f, 500.0f };
    const EntityHandle bender = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(bender, "Model", modelPath);
    loaded.Set(bender, "AnimClip", clipPath);
    loaded.Teleport(bender, origin);

    const auto tipHeight = [&]
    {
        RaycastHit hit;
        const bool found = loaded.Collision().Raycast({ { origin.x - 1.0f, origin.y + 4.0f, origin.z }, { 0.0f, -1.0f, 0.0f } }, hit);
        return found && loaded.Owns(bender, hit.other) ? origin.y + 4.0f - hit.distance : -1e9f;
    };
    loaded.RunFrames(40, 0.05f);
    CHECK_NEAR(tipHeight(), origin.y + 1.2f, 0.05);
    loaded.RunFrames(7, 0.05f);
    CHECK_NEAR(tipHeight(), origin.y + 1.2f, 0.05);
}

TEST_CASE("world: child models follow their bone and keep their own material")
{
    LoadedWorld loaded;
    kestest::TempDir dir;

    KModelData gun;
    KModelMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[1].px = 0.1f;
    mesh.vertices[2].py = 0.1f;
    mesh.indices = { 0, 1, 2 };
    mesh.primitives.push_back({ 0, 3, -1 });
    gun.meshes.push_back(mesh);
    KModelNode gunNode;
    gunNode.meshIndex = 0;
    gun.nodes.push_back(gunNode);
    gun.defaultMaterial = "materials/trim.mat";
    const std::string gunPath = dir.File("gun.mdl");
    REQUIRE(SaveKModelFile(gunPath.c_str(), gun));

    KModelData hands = MakeBenderModel();
    hands.colliders.clear();
    hands.defaultMaterial = "materials/brick.mat";
    KModelChild child;
    child.modelPath = gunPath;
    child.boneIndex = 1;
    child.translation[1] = 1.0f;
    hands.children.push_back(child);
    const std::string handsPath = dir.File("hands.mdl");
    REQUIRE(SaveKModelFile(handsPath.c_str(), hands));
    const std::string clipPath = dir.File("bend.anim");
    REQUIRE(SaveAnimationClipFile(clipPath.c_str(), MakeBendClip()));

    const Vector3 origin = { 500.0f, 500.0f, 500.0f };
    const EntityHandle entity = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(entity, "Model", handsPath);
    loaded.Set(entity, "AnimClip", clipPath);
    loaded.Teleport(entity, origin);
    loaded.Run(1);

    AssetSystem& assets = loaded.world.GetAssets();
    const MaterialHandle brick = assets.LoadMaterial("materials/brick.mat");
    const MaterialHandle trim = assets.LoadMaterial("materials/trim.mat");
    REQUIRE(brick != 0);
    REQUIRE(trim != 0);
    const auto findObjects = [&](const SceneObject*& parent, const SceneObject*& attached)
    {
        parent = attached = nullptr;
        for (const SceneObject& object : loaded.world.GetScene().GetObjects())
        {
            if (object.model == loaded.Model(entity).GetModelHandle())
                parent = &object;
            else if (object.useWorldMatrix)
                attached = &object;
        }
        REQUIRE(parent != nullptr);
        REQUIRE(attached != nullptr);
    };

    const SceneObject* parent = nullptr;
    const SceneObject* attached = nullptr;
    findObjects(parent, attached);
    CHECK(parent->material == brick);
    CHECK(attached->material == trim);
    CHECK_NEAR(attached->worldMatrix[12], origin.x, 0.05);
    CHECK_NEAR(attached->worldMatrix[13], origin.y + 2.0f, 0.05);

    loaded.Run(75);
    loaded.Set(entity, "Material", "materials/floor.mat");
    loaded.Run(1);
    findObjects(parent, attached);
    CHECK_NEAR(attached->worldMatrix[12], origin.x - 1.0f, 0.02);
    CHECK_NEAR(attached->worldMatrix[13], origin.y + 1.0f, 0.02);
    CHECK(parent->material == assets.LoadMaterial("materials/floor.mat"));
    CHECK(attached->material == trim);

    const size_t objectsBefore = loaded.world.GetScene().GetObjects().size();
    loaded.Entities().Destroy(entity);
    loaded.Run(1);
    CHECK(loaded.world.GetScene().GetObjects().size() == objectsBefore - 2);
}

TEST_CASE("world: material slots resolve per section, entity Material.<slot> wins")
{
    LoadedWorld loaded;
    kestest::TempDir dir;

    // Two triangles: "body" has a material in the .mdl, "glass" has none.
    KModelData model;
    model.materials.push_back({ "body", "materials/trim.mat" });
    model.materials.push_back({ "glass", "" });
    KModelMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[1].px = 0.1f;
    mesh.vertices[2].py = 0.1f;
    mesh.indices = { 0, 1, 2, 0, 2, 1 };
    mesh.primitives.push_back({ 0, 3, 0 });
    mesh.primitives.push_back({ 3, 3, 1 });
    model.meshes.push_back(mesh);
    KModelNode node;
    node.meshIndex = 0;
    model.nodes.push_back(node);
    model.defaultMaterial = "materials/brick.mat";
    const std::string modelPath = dir.File("car.mdl");
    REQUIRE(SaveKModelFile(modelPath.c_str(), model));

    KModelData holder = model;
    KModelChild child;
    child.modelPath = modelPath;
    child.materialPath = "materials/floor.mat";
    holder.children.push_back(child);
    const std::string holderPath = dir.File("holder.mdl");
    REQUIRE(SaveKModelFile(holderPath.c_str(), holder));

    const EntityHandle entity = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(entity, "Model", holderPath);
    loaded.Teleport(entity, { 500.0f, 500.0f, 500.0f });
    loaded.Run(1);

    AssetSystem& assets = loaded.world.GetAssets();
    const MaterialHandle brick = assets.LoadMaterial("materials/brick.mat");
    const MaterialHandle trim = assets.LoadMaterial("materials/trim.mat");
    const MaterialHandle floor = assets.LoadMaterial("materials/floor.mat");
    const auto find = [&](bool attached) -> const SceneObject&
    {
        for (const SceneObject& object : loaded.world.GetScene().GetObjects())
        {
            if (attached ? object.useWorldMatrix : object.model == loaded.Model(entity).GetModelHandle())
                return object;
        }
        REQUIRE(false);
        return loaded.world.GetScene().GetObjects().front();
    };

    const MeshData* sections = assets.GetMesh(find(false).mesh);
    REQUIRE(sections != nullptr);
    REQUIRE(sections->sections.size() == 2);
    CHECK(render::SectionMaterial(find(false), sections->sections[0].materialSlot) == trim);
    CHECK(render::SectionMaterial(find(false), sections->sections[1].materialSlot) == brick); // model default
    CHECK(render::SectionMaterial(find(true), 0) == trim);
    CHECK(render::SectionMaterial(find(true), 1) == floor); // the child's own Material

    loaded.Set(entity, "Material", "materials/floor.mat");
    loaded.Set(entity, "Material.body", "materials/brick.mat");
    loaded.Run(1);
    CHECK(render::SectionMaterial(find(false), 0) == brick);
    CHECK(render::SectionMaterial(find(false), 1) == floor);
    CHECK(render::SectionMaterial(find(true), 0) == trim); // overrides stay on the parent
    CHECK(loaded.Model(entity).GetSlotMaterialPath("body") == "materials/brick.mat");

    loaded.Model(entity).SetSlotMaterialPath("body", "");
    loaded.Run(1);
    CHECK(render::SectionMaterial(find(false), 0) == trim);
    CHECK(loaded.Model(entity).GetSlotMaterialPath("body").empty());
}

TEST_CASE("world: a child model plays its own animation and carries its children")
{
    LoadedWorld loaded;
    kestest::TempDir dir;

    KModelData marker;
    KModelMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[1].px = 0.1f;
    mesh.vertices[2].py = 0.1f;
    mesh.indices = { 0, 1, 2 };
    mesh.primitives.push_back({ 0, 3, -1 });
    marker.meshes.push_back(mesh);
    KModelNode markerNode;
    markerNode.meshIndex = 0;
    marker.nodes.push_back(markerNode);
    const std::string markerPath = dir.File("marker.mdl");
    REQUIRE(SaveKModelFile(markerPath.c_str(), marker));

    KModelData bender = MakeBenderModel();
    bender.colliders.clear();
    KModelChild tip;
    tip.name = "tip";
    tip.modelPath = markerPath;
    tip.boneIndex = 1;
    tip.translation[1] = 1.0f;
    bender.children.push_back(tip);
    const std::string benderPath = dir.File("bender.mdl");
    REQUIRE(SaveKModelFile(benderPath.c_str(), bender));
    const std::string clipPath = dir.File("bend.anim");
    REQUIRE(SaveAnimationClipFile(clipPath.c_str(), MakeBendClip()));

    KModelData holder = marker;
    KModelChild arm;
    arm.name = "arm";
    arm.modelPath = benderPath;
    arm.animationPath = clipPath;
    arm.translation[0] = 3.0f;
    holder.children.push_back(arm);
    const std::string holderPath = dir.File("holder.mdl");
    REQUIRE(SaveKModelFile(holderPath.c_str(), holder));

    const Vector3 origin = { 500.0f, 500.0f, 500.0f };
    const EntityHandle entity = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(entity, "Model", holderPath);
    loaded.Teleport(entity, origin);
    loaded.Run(76);

    const auto attached = [&](uint32_t& skinned) -> std::vector<const SceneObject*>
    {
        std::vector<const SceneObject*> out;
        skinned = 0;
        for (const SceneObject& object : loaded.world.GetScene().GetObjects())
        {
            if (!object.useWorldMatrix)
                continue;
            out.push_back(&object);
            skinned += object.skinMatrixCount > 0 ? 1u : 0u;
        }
        return out;
    };
    uint32_t skinned = 0;
    std::vector<const SceneObject*> objects = attached(skinned);
    REQUIRE(objects.size() == 2);
    CHECK(skinned == 1);
    const auto tipAt = [&](float x, float y)
    {
        for (const SceneObject* object : objects)
        {
            if (object->skinMatrixCount == 0 && std::fabs(object->worldMatrix[12] - x) < 0.02f && std::fabs(object->worldMatrix[13] - y) < 0.02f)
                return true;
        }
        return false;
    };
    CHECK(tipAt(origin.x + 3.0f - 1.0f, origin.y + 1.0f));

    CHECK(!loaded.Model(entity).SetChildAnimation("missing", clipPath));
    CHECK(loaded.Model(entity).SetChildAnimation("arm", ""));
    loaded.Run(1);
    objects = attached(skinned);
    CHECK(skinned == 0);
    CHECK(tipAt(origin.x + 3.0f, origin.y + 2.0f));
}

TEST_CASE("world: a dynamic brush falls and its scene object follows")
{
    LoadedWorld loaded;
    Vector3 start;
    const float surface = loaded.FindDropPoint(start);
    REQUIRE(surface > -1e8f);

    MapEntityGeometry geometry;
    MapEntityGeometry::Hull hull;
    hull.planes = {
        { { 1.0f, 0.0f, 0.0f }, 0.25f }, { { -1.0f, 0.0f, 0.0f }, 0.25f },
        { { 0.0f, 1.0f, 0.0f }, 0.25f }, { { 0.0f, -1.0f, 0.0f }, 0.25f },
        { { 0.0f, 0.0f, 1.0f }, 0.25f }, { { 0.0f, 0.0f, -1.0f }, 0.25f },
    };
    hull.boundsMin = { -0.25f, -0.25f, -0.25f };
    hull.boundsMax = { 0.25f, 0.25f, 0.25f };
    geometry.hulls.push_back(hull);
    geometry.meshes.push_back({ loaded.world.GetAssets().CreateCubeMesh(), 0 });

    const EntityHandle brush = loaded.Spawn("BrushEntity", &geometry);
    loaded.Set(brush, "Dynamic", "1");
    loaded.Teleport(brush, start);

    const size_t objectsBefore = loaded.world.GetScene().GetObjects().size();
    loaded.Run(150);
    CHECK(loaded.world.GetScene().GetObjects().size() == objectsBefore + 1);
    CHECK_NEAR(loaded.Pos(brush).y, surface + 0.25, 0.03);

    bool followed = false;
    for (const SceneObject& object : loaded.world.GetScene().GetObjects())
        followed = followed || (object.transform.position.y == loaded.Pos(brush).y && object.transform.position.x == loaded.Pos(brush).x);
    CHECK(followed);

    loaded.Entities().Destroy(brush);
    loaded.Run(1);
    CHECK(loaded.world.GetScene().GetObjects().size() == objectsBefore);
}

TEST_CASE("world: a water volume floats a dynamic model at its surface")
{
    LoadedWorld loaded;
    Vector3 start;
    const float surface = loaded.FindDropPoint(start);
    REQUIRE(surface > -1e8f);

    SetAssetRootOverride(EngineAssetDirectory().c_str());
    const EntityHandle water = loaded.Spawn("WaterVolumeEntity");
    loaded.Set(water, "Size", "6 2 6");
    loaded.Teleport(water, start);
    const EntityHandle ball = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(ball, "Model", GameContentDirectory() + "/meshes/ball.mdl");
    loaded.Set(ball, "Collider", "Sphere");
    loaded.Set(ball, "Dynamic", "true");
    loaded.Set(ball, "Density", "500");
    loaded.Set(ball, "Scale", "0.25 0.25 0.25");
    loaded.Teleport(ball, { start.x, start.y + 2.0f, start.z });

    bool rippled = false, spawned = false;
    for (int step = 0; step < 60; ++step)
    {
        loaded.Run(1);
        rippled = rippled || !loaded.world.GetScene().GetWaterRipples().empty();
        spawned = spawned || loaded.world.GetParticles().GetSystemCount() > 0;
    }
    CHECK(loaded.Entities().Get<WaterVolumeComponent>(water)->splashCount == 1);
    CHECK(rippled);
    CHECK(spawned);
    REQUIRE(loaded.Entities().Get<WaterVolumeComponent>(water)->surfaceObject != 0);
    const SceneObject* surfaceObject = loaded.world.GetScene().FindObject(loaded.Entities().Get<WaterVolumeComponent>(water)->surfaceObject);
    REQUIRE(surfaceObject != nullptr);
    CHECK(surfaceObject->active);
    const MaterialData* surfaceMaterial = loaded.world.GetAssets().GetMaterial(surfaceObject->material);
    REQUIRE(surfaceMaterial != nullptr);
    CHECK((surfaceMaterial->flags & MaterialFlag_Refraction) != 0);

    loaded.Run(440);
    CHECK_NEAR(loaded.Pos(ball).y, start.y + 1.0f, 0.05);
    const WaterSample sample = loaded.Collision().SampleWater({ start.x, start.y, start.z });
    CHECK(sample.inside);
    CHECK_NEAR(sample.depth, 1.0, 1e-3);

    CHECK(loaded.world.GetMapScript().SendInput(water, "Disable"));
    loaded.Run(200);
    CHECK(loaded.Pos(ball).y < start.y);
}

TEST_CASE("world: keys set on live water, brushes and models apply at once")
{
    LoadedWorld loaded;
    Vector3 start;
    REQUIRE(loaded.FindDropPoint(start) > -1e8f);
    SetAssetRootOverride(EngineAssetDirectory().c_str());

    const EntityHandle water = loaded.Spawn("WaterVolumeEntity");
    loaded.Set(water, "Size", "6 2 6");
    loaded.Teleport(water, start);
    MapEntityGeometry geometry;
    geometry.meshes.push_back({ loaded.world.GetAssets().CreateCubeMesh(), 0 });
    const EntityHandle brush = loaded.Spawn("BrushEntity", &geometry);
    const EntityHandle model = loaded.Spawn("StaticMeshEntity");
    loaded.Set(model, "Model", GameContentDirectory() + "/meshes/ball.mdl");
    loaded.Teleport(model, { start.x + 10.0f, start.y, start.z });
    loaded.Run(1);

    const Vector3 high = { start.x, start.y + 1.5f, start.z };
    CHECK(!loaded.Collision().SampleWater(high).inside);
    CHECK(loaded.Entities().ApplyKey(water, "Size", "6 4 6"));
    CHECK(loaded.Collision().SampleWater(high).inside);
    CHECK_NEAR(loaded.Entities().Get<WaterVolumeComponent>(water)->surfaceSize.y, 4.0, 1e-6);

    const BrushComponent& brushComponent = *loaded.Entities().Get<BrushComponent>(brush);
    REQUIRE(brushComponent.objects.size() == 1);
    const SceneObject* brushObject = loaded.world.GetScene().FindObject(brushComponent.objects.front());
    REQUIRE(brushObject != nullptr);
    CHECK(brushObject->occluder == OccluderMode::Auto);
    CHECK(loaded.Entities().ApplyKeys(brush, { { "Occluder", "Never" }, { "Visible", "0" } }));
    CHECK(brushObject->occluder == OccluderMode::Never);
    CHECK(!brushObject->active);

    const ColliderHandle meshCollider = loaded.Model(model).collider;
    CHECK(loaded.Entities().ApplyKey(model, "Collider", "Sphere"));
    CHECK(loaded.Model(model).collider != meshCollider);
    CHECK(loaded.Owns(model, loaded.Model(model).collider));
    CHECK(!loaded.Owns(model, meshCollider));
    CHECK(loaded.Entities().ApplyKey(model, "Occluder", "Always"));
    const SceneObject* modelObject = loaded.world.GetScene().FindObject(loaded.Model(model).objectId);
    REQUIRE(modelObject != nullptr);
    CHECK(modelObject->occluder == OccluderMode::Always);
}

TEST_CASE("world: a water brush without a water material still gets a water surface")
{
    LoadedWorld loaded;
    SetAssetRootOverride(EngineAssetDirectory().c_str());
    AssetSystem& assets = loaded.world.GetAssets();
    MeshData quad;
    quad.vertices.resize(3);
    quad.vertices[1].px = 1.0f;
    quad.vertices[2].pz = 1.0f;
    quad.indices = { 0, 1, 2 };
    const MeshHandle mesh = assets.CreateMesh(quad);

    MaterialData glass;
    glass.flags |= MaterialFlag_Transparent;
    const MaterialHandle plain = assets.CreateMaterial(MaterialData{});
    const MaterialHandle transparent = assets.CreateMaterial(glass);

    const auto surfaceOf = [&](MaterialHandle brushMaterial)
    {
        MapEntityGeometry geometry;
        geometry.boundsMin = { -1.0f, -1.0f, -1.0f };
        geometry.boundsMax = { 1.0f, 1.0f, 1.0f };
        geometry.meshes.push_back({ mesh, brushMaterial });
        const EntityHandle water = loaded.Spawn("WaterVolumeEntity", &geometry);
        loaded.Teleport(water, { 300.0f, 300.0f, 300.0f });
        loaded.Run(1);
        const SceneObject* surface = loaded.world.GetScene().FindObject(loaded.Entities().Get<WaterVolumeComponent>(water)->surfaceObject);
        return surface ? surface->material : MaterialHandle(0);
    };

    const MaterialData* fallback = assets.GetMaterial(surfaceOf(plain));
    REQUIRE(fallback != nullptr);
    CHECK((fallback->flags & MaterialFlag_Refraction) != 0);
    CHECK(surfaceOf(transparent) == transparent);
}

TEST_CASE("world: the shipped water assets load")
{
    LoadedWorld loaded;
    SetAssetRootOverride(EngineAssetDirectory().c_str());
    for (const char* path : { "engine/particles/water_splash.kfx", "engine/particles/water_drip.kfx", "engine/particles/water_wake.kfx" })
        CHECK(loaded.world.GetParticles().LoadSystem(path) != nullptr);
    const MaterialHandle material = loaded.world.GetAssets().LoadMaterial("engine/materials/water.mat");
    const MaterialData* data = loaded.world.GetAssets().GetMaterial(material);
    REQUIRE(data != nullptr);
    CHECK(data->shader != 0);
    CHECK((data->flags & MaterialFlag_Transparent) != 0);

    const MeshData mesh = BuildWaterSurfaceMesh({ 4.0f, 2.0f, 1.0f }, 0.5f);
    CHECK(mesh.vertices.size() == 9u * 3u);
    CHECK(mesh.indices.size() == 8u * 2u * 6u);
    CHECK(mesh.vertices.front().py == 1.0f);
    CHECK(BuildWaterSurfaceMesh({ 1000.0f, 1.0f, 1000.0f }, 0.1f).vertices.size() == 257u * 257u);
}

TEST_CASE("world: the same scene simulates identically twice")
{
    const Vector3 first = RunBallScene();
    const Vector3 second = RunBallScene();
    CHECK(first.x == second.x);
    CHECK(first.y == second.y);
    CHECK(first.z == second.z);
}

TEST_CASE("mover: a capsule inside a brush can walk out of it")
{
    CollisionWorld world;
    world.AddBox({ 0.0f, 0.0f, 0.0f }, { 2.0f, 2.0f, 2.0f });
    world.AddBox({ -8.0f, 0.0f, 0.0f }, { 1.0f, 5.0f, 5.0f });   // a wall to stop at

    Vector3 position = {};
    REQUIRE(world.CheckCapsule(position, 0.35f, 0.9f));
    for (int step = 0; step < 150; ++step)
        position = world.MoveCapsule(position, { -0.1f, 0.0f, 0.0f }, 0.35f, 0.9f);
    CHECK(!world.CheckCapsule(position, 0.34f, 0.89f));
    CHECK_NEAR(position.x, -7.0 + 0.35, 0.05);
}

namespace
{
    // An isolated course far from the map: a floor whose top is at origin.y,
    // a 0.3 m step at z 4.5..5.5 and a wall whose face is at z 11.5.
    struct WalkingCourse
    {
        LoadedWorld loaded;
        Vector3 origin = { 1000.0f, 1000.0f, 1000.0f };
        EntityHandle playerEntity;
        PlayerComponent* player = nullptr;

        WalkingCourse()
        {
            CollisionWorld& collision = loaded.Collision();
            collision.AddBox(origin + Vector3{ 0.0f, -0.5f, 0.0f }, { 20.0f, 0.5f, 20.0f });
            collision.AddBox(origin + Vector3{ 0.0f, 0.15f, 5.0f }, { 2.0f, 0.15f, 0.5f });
            collision.AddBox(origin + Vector3{ 0.0f, 2.0f, 12.0f }, { 5.0f, 2.0f, 0.5f });
            playerEntity = loaded.PlayerEntity();
            player = loaded.Entities().Get<PlayerComponent>(playerEntity);
            REQUIRE(player != nullptr);
            REQUIRE(player->GetMovementMode() == PlayerMovementMode::Walking);
            loaded.Entities().Get<TransformComponent>(playerEntity)->rotation = {};
            loaded.Teleport(playerEntity, origin + Vector3{ 0.0f, 2.0f, 0.0f });
        }

        float StandingHeight() const { return origin.y + 0.35f + 0.55f; }
        InputActionState& Action(const char* name) { return loaded.input.actionStates[name]; }
    };
}

TEST_CASE("player: walking mode falls and stands on the floor")
{
    WalkingCourse course;
    course.loaded.Run(100);
    CHECK(course.player->IsGrounded());
    CHECK_NEAR(course.loaded.Pos(course.playerEntity).y, course.StandingHeight(), 0.05);

    // Standing still stays put.
    const Vector3 rest = course.loaded.Pos(course.playerEntity);
    course.loaded.Run(50);
    CHECK_NEAR(course.loaded.Pos(course.playerEntity).y, rest.y, 0.001);
    CHECK_NEAR(course.loaded.Pos(course.playerEntity).x, rest.x, 0.001);
}

TEST_CASE("player: a jump reaches the jump height and lands")
{
    WalkingCourse course;
    course.loaded.Run(100);
    REQUIRE(course.player->IsGrounded());

    course.Action("InputAction_Jump").pressed = true;
    course.loaded.Run(1);
    course.Action("InputAction_Jump").pressed = false;

    float highest = course.loaded.Pos(course.playerEntity).y;
    for (int step = 0; step < 100; ++step)
    {
        course.loaded.Run(1);
        highest = (std::max)(highest, course.loaded.Pos(course.playerEntity).y);
    }
    CHECK_NEAR(highest, course.StandingHeight() + 1.1, 0.1);
    CHECK(course.player->IsGrounded());
    CHECK_NEAR(course.loaded.Pos(course.playerEntity).y, course.StandingHeight(), 0.05);
}

TEST_CASE("player: walks up a step, down again and stops at a wall")
{
    WalkingCourse course;
    course.loaded.Run(100);
    REQUIRE(course.player->IsGrounded());

    course.Action("InputAction_Move").value3 = { 0.0f, 1.0f, 0.0f };
    float highest = course.loaded.Pos(course.playerEntity).y;
    for (int step = 0; step < 300; ++step)
    {
        course.loaded.Run(1);
        highest = (std::max)(highest, course.loaded.Pos(course.playerEntity).y);
    }
    CHECK_NEAR(highest, course.StandingHeight() + 0.3, 0.05);
    CHECK(course.player->IsGrounded());
    CHECK_NEAR(course.loaded.Pos(course.playerEntity).y, course.StandingHeight(), 0.05);
    CHECK_NEAR(course.loaded.Pos(course.playerEntity).z, course.origin.z + 11.5 - 0.35, 0.05);
    CHECK_NEAR(course.loaded.Pos(course.playerEntity).x, course.origin.x, 0.01);
}

TEST_CASE("world: deferred map loads wait for their owner")
{
    LoadedWorld loaded;
    const uint64_t generation = loaded.world.GetLevelGeneration();
    REQUIRE(generation > 0);
    loaded.world.SetDeferMapLoads(true);
    loaded.world.QueueMapLoad("maps/startup.mapc");
    loaded.Run(3);
    CHECK(loaded.world.GetLevelGeneration() == generation);
    REQUIRE(loaded.world.HasPendingMapLoad());
    const std::string map = loaded.world.TakePendingMapLoad();
    CHECK(map == "maps/startup.mapc");
    CHECK(!loaded.world.HasPendingMapLoad());
    REQUIRE(loaded.world.LoadMap(map.c_str()));
    CHECK(loaded.world.GetLevelGeneration() == generation + 1);

    // A failed load keeps the level and its generation.
    CHECK(!loaded.world.LoadMap("maps/missing.mapc"));
    CHECK(loaded.world.GetLevelGeneration() == generation + 1);
    CHECK(!loaded.world.GetLastMapLoadError().empty());
}

TEST_CASE("world: LoadMap accepts a bare map name")
{
    LoadedWorld loaded;
    REQUIRE(loaded.world.LoadMap("startup"));
    CHECK(loaded.world.GetCurrentMapName() == "maps/startup.mapc");
    CHECK(loaded.world.GetLastMapLoadError().empty());
    CHECK(!loaded.world.LoadMap("missing"));
    CHECK(loaded.world.GetCurrentMapName() == "maps/startup.mapc");
}

TEST_CASE("world: a ragdoll node simulates the bone colliders and lets go when unused")
{
    LoadedWorld loaded;
    Vector3 start;
    const float surface = loaded.FindDropPoint(start);
    REQUIRE(surface > -1e8f);
    kestest::TempDir dir;

    KModelData model = MakeBenderModel();
    KModelCollider lower;
    lower.shape = KModelColliderShape::Capsule;
    lower.boneIndex = 0;
    lower.center[1] = 0.5f;
    lower.radius = 0.15f;
    lower.halfHeight = 0.3f;
    model.colliders.push_back(lower);
    const std::string modelPath = dir.File("ragdoll.mdl");
    REQUIRE(SaveKModelFile(modelPath.c_str(), model));

    AnimBlendTreeData tree;
    const auto node = [](int32_t id, const char* type, std::vector<std::pair<std::string, std::string>> values)
    {
        AnimBlendTreeNode n;
        n.id = id;
        n.type = type;
        n.values = std::move(values);
        return n;
    };
    AnimationClipData swing;
    swing.duration = 1.0f;
    AnimationNodeTrack track;
    track.nodeIndex = 2;
    track.rotationKeys = { { 0.0f, { 0.0f, 0.0f, 0.0f, 1.0f } }, { 0.5f, { 0.0f, 0.0f, 0.38268343f, 0.92387953f } },
        { 1.0f, { 0.0f, 0.0f, 0.0f, 1.0f } } };
    swing.tracks.push_back(track);
    const std::string clipPath = dir.File("swing.anim");
    REQUIRE(SaveAnimationClipFile(clipPath.c_str(), swing));

    tree.nodes = { node(1, "Clip", { { "Clip", clipPath } }), node(2, "Ragdoll", {}), node(3, "BoolParam", { { "Name", "Dead" } }),
        node(4, "SelectBool", { { "BlendTime", "0" } }), node(5, "Output", {}) };
    tree.links = { { 1, "Pose", 2, "Pose" }, { 2, "Pose", 4, "True" }, { 1, "Pose", 4, "False" }, { 3, "Value", 4, "Condition" },
        { 4, "Pose", 5, "Pose" } };
    const std::string graphPath = dir.File("ragdoll.ag");
    REQUIRE(SaveAnimBlendTreeFile(graphPath.c_str(), tree));

    loaded.world.GetGameContext().animationDebugEnabled = true;
    const EntityHandle doll = loaded.Spawn("SkinnedModelEntity");
    loaded.Set(doll, "Model", modelPath);
    loaded.Set(doll, "AnimGraph", graphPath);
    const float tilt = start.x > loaded.Pos(loaded.PlayerEntity()).x ? -0.3f : 0.3f;
    loaded.Entities().Get<TransformComponent>(doll)->rotation = { 0.0f, 0.0f, tilt };
    loaded.Teleport(doll, { start.x, surface + 0.05f, start.z });
    const auto upperHeight = [&]
    {
        const std::vector<float>& bones = loaded.Model(doll).GetDebugBoneWorldMatrices();
        return bones.size() >= 3 * 16 ? bones[2 * 16 + 13] : -1e9f;
    };

    loaded.RunFrames(60, 1.0f / 240.0f);
    CHECK(!loaded.Model(doll).IsRagdollActive());

    loaded.Model(doll).SetAnimBool("Dead", true);
    loaded.RunFrames(1, 1.0f / 240.0f);
    CHECK(loaded.Model(doll).IsRagdollActive());
    float highest = upperHeight();
    for (int frame = 0; frame < 960; ++frame)
    {
        loaded.RunFrames(1, 1.0f / 240.0f);
        highest = (std::max)(highest, upperHeight());
    }
    CHECK(highest < 1.1f);
    CHECK(upperHeight() < 0.6f);
    CHECK(loaded.Pos(doll).y == surface + 0.05f);

    loaded.Model(doll).SetAnimBool("Dead", false);
    loaded.Run(2);
    CHECK(!loaded.Model(doll).IsRagdollActive());
    CHECK_NEAR(upperHeight(), 1.0, 1e-3);
    RaycastHit hit;
    REQUIRE(loaded.Collision().Raycast({ loaded.Pos(doll) + Vector3{ 0.0f, 0.3f, 0.6f }, { 0.0f, 0.0f, -1.0f } }, hit));
    CHECK(loaded.Owns(doll, hit.other));

    loaded.Model(doll).SetAnimBool("Dead", true);
    loaded.Run(60);
    REQUIRE(loaded.Model(doll).IsRagdollActive());
    loaded.Model(doll).SetAnimationGraphPath("");
    loaded.Run(2);
    CHECK(!loaded.Model(doll).IsRagdollActive());
    CHECK_NEAR(upperHeight(), 1.0, 1e-3);
    REQUIRE(loaded.Collision().Raycast({ loaded.Pos(doll) + Vector3{ 0.0f, 0.3f, 0.6f }, { 0.0f, 0.0f, -1.0f } }, hit));
    CHECK(loaded.Owns(doll, hit.other));

    loaded.Model(doll).SetAnimationGraphPath(graphPath);
    loaded.Run(1);
    loaded.Model(doll).SetAnimBool("Dead", true);
    loaded.Run(60);
    REQUIRE(loaded.Model(doll).IsRagdollActive());
    model.colliders.clear();
    const std::string bareModelPath = dir.File("ragdoll_bare.mdl");
    REQUIRE(SaveKModelFile(bareModelPath.c_str(), model));
    loaded.Model(doll).SetModelPath(bareModelPath);
    loaded.Run(10);
    CHECK(!loaded.Model(doll).IsRagdollActive());
    const bool hitOld = loaded.Collision().Raycast({ loaded.Pos(doll) + Vector3{ 0.0f, 0.3f, 0.6f }, { 0.0f, 0.0f, -1.0f } }, hit) &&
        loaded.Owns(doll, hit.other);
    CHECK(!hitOld);
}

