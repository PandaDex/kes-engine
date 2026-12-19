#include "test_framework.h"
#include "camera.h"
#include "entity_world.h"
#include "file_paths.h"
#include "input.h"
#include "map_writer.h"
#include "world.h"

// Checks only scene, physics and camera, so it survives entity rewrites.
namespace
{
    using kestest::MapBuilder;

    constexpr float kDt = 1.0f / 50.0f;
    constexpr float kDegToRad = 3.14159265358979f / 180.0f;

    struct MapWorld
    {
        kestest::TempDir dir;
        Camera camera;
        InputState input;
        World world;

        explicit MapWorld(const MapBuilder& map)
        {
            SetAssetRootOverride(dir.Root().string().c_str());
            kestest::WriteBytes(dir.File("test.mapc"), map.Build());
            REQUIRE(world.Init(&camera, &input));
            REQUIRE(world.LoadMap(dir.File("test.mapc").c_str()));
        }

        ~MapWorld()
        {
            world.Shutdown();
            SetAssetRootOverride("");
        }

        void Run(int frames)
        {
            for (int i = 0; i < frames; ++i)
            {
                world.FixedUpdate(kDt);
                world.Update(kDt);
            }
        }

        void MovePlayer(const Vector3& position)
        {
            EntityWorld& entities = world.GetEntities();
            entities.Teleport(entities.FindByTag(kPlayerTag), position);
        }

        Scene& GetScene() { return world.GetScene(); }

        float LightIntensity()
        {
            REQUIRE(GetScene().GetLights().size() == 1);
            return GetScene().GetLights()[0].intensity;
        }

        bool BlockedBelow(const Vector3& from, float distance)
        {
            RaycastQuery query;
            query.maxDistance = distance;
            RaycastHit hit;
            return world.GetGameContext().collision->Raycast({ from, { 0.0f, -1.0f, 0.0f } }, hit, query);
        }
    };

    MapBuilder MakeRoom()
    {
        MapBuilder map;
        map.AddWorldBox({ 0.0f, -0.5f, 0.0f }, { 40.0f, 1.0f, 40.0f });
        map.Add({ "PlayerStartEntity", "", { 0.0f, 1.0f, 0.0f }, { 0.0f, 90.0f, 0.0f }, {}, {}, {} });
        return map;
    }
}

TEST_CASE("behavior: every map class reaches the scene")
{
    MapBuilder map = MakeRoom();
    map.Add({ "LightEntity", "", { 1.0f, 2.0f, 3.0f }, {}, {}, {}, {} });
    map.Add({ "SkyboxEntity", "", {}, {}, {}, { { "Active", "1" } }, {} });
    map.Add({ "DecalEntity", "", { 2.0f, 0.0f, 0.0f }, {}, {}, {}, {} });
    map.Add({ "FogVolumeEntity", "", { 0.0f, 2.0f, 0.0f }, {}, { 8.0f, 8.0f, 8.0f }, { { "Near", "3" } }, {} });
    map.Add({ "PostProcessVolumeEntity", "", { 0.0f, 2.0f, 0.0f }, {}, { 8.0f, 8.0f, 8.0f }, { { "VignetteIntensity", "0.5" } }, {} });
    map.Add({ "WaterVolumeEntity", "", { 12.0f, 1.0f, 0.0f }, {}, { 4.0f, 2.0f, 4.0f }, {}, {} });
    map.Add({ "TriggerEntity", "", { -12.0f, 1.0f, 0.0f }, {}, { 2.0f, 2.0f, 2.0f }, {}, {} });

    MapWorld w(map);
    w.Run(2);

    Scene& scene = w.GetScene();
    REQUIRE(scene.GetLights().size() == 1);
    CHECK_NEAR(scene.GetLights()[0].transform.position.x, 1.0, 1e-4);
    CHECK_NEAR(scene.GetLights()[0].transform.position.y, 2.0, 1e-4);
    CHECK_NEAR(scene.GetLights()[0].transform.position.z, 3.0, 1e-4);
    CHECK(scene.GetSky().active);
    CHECK(scene.GetDecals().size() == 1);
    CHECK(scene.GetFog().active);
    CHECK_NEAR(scene.GetFog().nearDistance, 3.0, 1e-5);
    CHECK_NEAR(scene.GetPostProcess().vignetteIntensity, 0.5, 1e-5);
    const WaterSample water = w.world.GetGameContext().collision->SampleWater({ 12.0f, 1.0f, 0.0f });
    CHECK(water.inside);
    CHECK_NEAR(water.surfaceHeight, 2.0, 0.05);
}

TEST_CASE("behavior: models and brushes create and remove scene objects")
{
    const size_t empty = []
    {
        MapWorld w(MakeRoom());
        return w.GetScene().GetObjects().size();
    }();

    MapBuilder map = MakeRoom();
    map.Add({ "StaticMeshEntity", "", { 1.0f, 1.0f, 0.0f }, {}, {}, {}, {} });
    map.Add({ "SkinnedModelEntity", "", { 2.0f, 1.0f, 0.0f }, {}, {}, {}, {} });
    const size_t brush = map.Add({ "BrushEntity", "", { 4.0f, 1.0f, 0.0f }, {}, { 1.0f, 1.0f, 1.0f }, {}, {} });
    const size_t autoStart = map.Add({ "LogicAutoEntity", "", {}, {}, {}, {}, {} });
    map.Connect(autoStart, { "OnMapSpawn", brush, "Kill", "", 0.5f, false });

    MapWorld w(map);
    w.Run(2);
    CHECK(w.GetScene().GetObjects().size() == empty + 3);
    CHECK(w.BlockedBelow({ 4.0f, 3.0f, 0.0f }, 2.0f));

    w.Run(30);
    CHECK(w.GetScene().GetObjects().size() == empty + 2);
    CHECK(!w.BlockedBelow({ 4.0f, 3.0f, 0.0f }, 2.0f));
}

TEST_CASE("behavior: light keys and shadow defaults")
{
    MapBuilder map = MakeRoom();
    map.Add({ "LightEntity", "", {}, {}, {}, { { "Type", "Point" }, { "Color", "1 0.5 0.25" }, { "Intensity", "3" }, { "Range", "7" } }, {} });
    map.Add({ "LightEntity", "", {}, { -90.0f, 0.0f, 0.0f }, {}, { { "Type", "Spot" }, { "SpotAngle", "30" }, { "CastShadows", "" } }, {} });
    map.Add({ "LightEntity", "", {}, {}, {}, { { "Type", "Directional" }, { "CastShadows", "0" } }, {} });
    map.Add({ "LightEntity", "", {}, {}, {}, { { "Type", "Point" }, { "CastShadows", "1" } }, {} });

    MapWorld w(map);
    w.Run(1);
    const std::vector<Light>& lights = w.GetScene().GetLights();
    REQUIRE(lights.size() == 4);
    auto find = [&](LightType type, bool shadows) -> const Light*
    {
        for (const Light& light : lights)
        {
            if (light.type == type && light.castShadows == shadows)
                return &light;
        }
        return nullptr;
    };

    const Light* point = find(LightType::Point, false);
    REQUIRE(point != nullptr);
    CHECK_NEAR(point->color[1], 0.5, 1e-5);
    CHECK_NEAR(point->intensity, 3.0, 1e-5);
    CHECK_NEAR(point->range, 7.0, 1e-5);
    const Light* spot = find(LightType::Spot, true);
    REQUIRE(spot != nullptr);
    CHECK_NEAR(spot->spotAngle, 30.0, 1e-5);
    CHECK_NEAR(spot->transform.rotation.x, 90.0f * kDegToRad, 1e-4);
    CHECK(find(LightType::Directional, false) != nullptr);
    CHECK(find(LightType::Point, true) != nullptr);
}

TEST_CASE("behavior: a trigger fires once on enter and once on leave")
{
    MapBuilder map = MakeRoom();
    const size_t light = map.Add({ "LightEntity", "", {}, {}, {}, {}, {} });
    const size_t trigger = map.Add({ "TriggerEntity", "", { 10.0f, 1.0f, 0.0f }, {}, { 4.0f, 4.0f, 4.0f }, {}, {} });
    map.Connect(trigger, { "OnStartTouch", light, "SetIntensity", "5", 0.0f, false });
    map.Connect(trigger, { "OnEndTouch", light, "SetIntensity", "2", 0.0f, false });

    MapWorld w(map);
    w.Run(5);
    CHECK_NEAR(w.LightIntensity(), 1.0, 1e-5);

    w.MovePlayer({ 10.0f, 1.0f, 0.0f });
    w.Run(3);
    CHECK_NEAR(w.LightIntensity(), 5.0, 1e-5);

    w.MovePlayer({ 0.0f, 1.0f, 0.0f });
    w.Run(3);
    CHECK_NEAR(w.LightIntensity(), 2.0, 1e-5);
}

TEST_CASE("behavior: trigger filters, disabled triggers and commands")
{
    MapBuilder map = MakeRoom();
    const size_t light = map.Add({ "LightEntity", "", {}, {}, {}, { { "Intensity", "0" } }, {} });
    map.Add({ "StaticMeshEntity", "crate", { 10.0f, 1.0f, 0.0f }, {}, {}, {}, {} });
    const size_t crates = map.Add({ "TriggerEntity", "", { 10.0f, 1.0f, 0.0f }, {}, { 2.0f, 2.0f, 2.0f }, { { "Filter", "crate" } }, {} });
    const size_t missing = map.Add({ "TriggerEntity", "", { 10.0f, 1.0f, 0.0f }, {}, { 2.0f, 2.0f, 2.0f }, { { "Filter", "barrel" } }, {} });
    const size_t disabled = map.Add({ "TriggerEntity", "", { 0.0f, 1.0f, 0.0f }, {}, { 4.0f, 4.0f, 4.0f }, { { "StartDisabled", "1" } }, {} });
    map.Add({ "TriggerEntity", "", { -10.0f, 1.0f, 0.0f }, {}, { 4.0f, 4.0f, 4.0f }, { { "OnEntityEnter", "game.LoadMap(\"maps/next.mapc\")" } }, {} });
    const size_t autoStart = map.Add({ "LogicAutoEntity", "", {}, {}, {}, {}, {} });
    map.Connect(crates, { "OnStartTouch", light, "SetIntensity", "1", 0.0f, false });
    map.Connect(missing, { "OnStartTouch", light, "SetIntensity", "100", 0.0f, false });
    map.Connect(disabled, { "OnStartTouch", light, "SetIntensity", "2", 0.0f, false });
    map.Connect(autoStart, { "OnMapSpawn", disabled, "Enable", "", 0.5f, false });

    MapWorld w(map);
    w.world.SetDeferMapLoads(true);
    w.Run(10);
    CHECK_NEAR(w.LightIntensity(), 1.0, 1e-5);
    w.Run(30);
    CHECK_NEAR(w.LightIntensity(), 2.0, 1e-5);

    CHECK(!w.world.HasPendingMapLoad());
    w.MovePlayer({ -10.0f, 1.0f, 0.0f });
    w.Run(2);
    REQUIRE(w.world.HasPendingMapLoad());
    CHECK(w.world.TakePendingMapLoad() == "maps/next.mapc");
}

TEST_CASE("behavior: relays chain, delay, fire once and can be switched off")
{
    MapBuilder map = MakeRoom();
    const size_t light = map.Add({ "LightEntity", "", {}, {}, {}, { { "Intensity", "0" } }, {} });
    const size_t autoStart = map.Add({ "LogicAutoEntity", "", {}, {}, {}, {}, {} });
    const size_t relay = map.Add({ "LogicRelayEntity", "", {}, {}, {}, {}, {} });
    const size_t off = map.Add({ "LogicRelayEntity", "", {}, {}, {}, { { "StartDisabled", "1" } }, {} });
    map.Connect(autoStart, { "OnMapSpawn", relay, "Trigger", "", 0.0f, false });
    map.Connect(autoStart, { "OnMapSpawn", off, "Trigger", "", 0.0f, false });
    map.Connect(autoStart, { "OnMapSpawn", relay, "Trigger", "", 1.0f, false });
    map.Connect(relay, { "OnTrigger", light, "SetIntensity", "4", 0.0f, true });
    map.Connect(relay, { "OnTrigger", light, "SetIntensity", "6", 0.4f, false });
    map.Connect(off, { "OnTrigger", light, "SetIntensity", "100", 0.0f, false });

    MapWorld w(map);
    w.Run(5);
    CHECK_NEAR(w.LightIntensity(), 4.0, 1e-5);
    w.Run(25);
    CHECK_NEAR(w.LightIntensity(), 6.0, 1e-5);
    w.Run(25);
    CHECK_NEAR(w.LightIntensity(), 6.0, 1e-5);
}

TEST_CASE("behavior: brush inputs hide it and stop its collision")
{
    MapBuilder map = MakeRoom();
    const size_t brush = map.Add({ "BrushEntity", "", { 4.0f, 1.0f, 0.0f }, {}, { 1.0f, 1.0f, 1.0f }, {}, {} });
    const size_t autoStart = map.Add({ "LogicAutoEntity", "", {}, {}, {}, {}, {} });
    map.Connect(autoStart, { "OnMapSpawn", brush, "Hide", "", 0.2f, false });
    map.Connect(autoStart, { "OnMapSpawn", brush, "DisableCollision", "", 0.4f, false });
    map.Connect(autoStart, { "OnMapSpawn", brush, "Toggle", "", 0.6f, false });

    MapWorld w(map);
    auto visible = [&]
    {
        size_t count = 0;
        for (const SceneObject& object : w.GetScene().GetObjects())
            count += object.active ? 1 : 0;
        return count;
    };
    const Vector3 above = { 4.0f, 3.0f, 0.0f };

    w.Run(2);
    const size_t shown = visible();
    CHECK(w.BlockedBelow(above, 2.0f));
    w.Run(13);
    CHECK(visible() == shown - 1);
    CHECK(w.BlockedBelow(above, 2.0f));
    w.Run(10);
    CHECK(!w.BlockedBelow(above, 2.0f));
    w.Run(10);
    CHECK(visible() == shown);
    CHECK(w.BlockedBelow(above, 2.0f));
}

TEST_CASE("behavior: the player starts at the player start and drives the camera")
{
    MapWorld w(MakeRoom());
    w.Run(100);
    CHECK_NEAR(w.camera.x, 0.0, 1e-3);
    CHECK_NEAR(w.camera.y, 1.6, 0.05);
    CHECK_NEAR(w.camera.z, 0.0, 1e-3);
    CHECK_NEAR(w.camera.yaw, 0.0, 1e-4);

    w.input.actionStates["InputAction_Move"].value3 = { 0.0f, 1.0f, 0.0f };
    w.Run(50);
    CHECK(w.camera.z > 3.0f);
}

TEST_CASE("behavior: map cameras take over and hand back")
{
    MapBuilder map = MakeRoom();
    const size_t first = map.Add({ "CameraEntity", "", { 1.0f, 5.0f, 1.0f }, { 0.0f, 90.0f, 0.0f }, {}, { { "Active", "1" } }, {} });
    const size_t second = map.Add({ "CameraEntity", "", { 2.0f, 6.0f, 2.0f }, { 0.0f, 0.0f, 0.0f }, {}, { { "Active", "0" } }, {} });
    const size_t autoStart = map.Add({ "LogicAutoEntity", "", {}, {}, {}, {}, {} });
    map.Connect(autoStart, { "OnMapSpawn", second, "Activate", "", 0.5f, false });
    map.Connect(autoStart, { "OnMapSpawn", second, "Deactivate", "", 1.0f, false });
    map.Connect(autoStart, { "OnMapSpawn", first, "Kill", "", 1.0f, false });

    MapWorld w(map);
    w.Run(5);
    CHECK_NEAR(w.camera.x, 1.0, 1e-4);
    CHECK_NEAR(w.camera.y, 5.0, 1e-4);
    w.Run(25);
    CHECK_NEAR(w.camera.x, 2.0, 1e-4);
    CHECK_NEAR(w.camera.yaw, 90.0f * kDegToRad, 1e-4);
    w.Run(50);
    CHECK(w.camera.y < 4.0f);
}

TEST_CASE("behavior: a live Active key switches cameras, other keys don't")
{
    MapBuilder map = MakeRoom();
    map.Add({ "CameraEntity", "first", { 1.0f, 5.0f, 1.0f }, {}, {}, { { "Active", "1" } }, {} });
    map.Add({ "CameraEntity", "second", { 2.0f, 6.0f, 2.0f }, {}, {}, { { "Active", "0" } }, {} });

    MapWorld w(map);
    EntityWorld& entities = w.world.GetEntities();
    const EntityHandle first = entities.FindByTag("first");
    const EntityHandle second = entities.FindByTag("second");
    w.Run(5);
    CHECK_NEAR(w.camera.y, 5.0, 1e-4);

    CHECK(entities.ApplyKey(first, "Active", "0"));
    w.Run(5);
    CHECK(w.camera.y < 4.0f);

    CHECK(entities.ApplyKey(second, "Enabled", "1"));
    w.Run(5);
    CHECK_NEAR(w.camera.y, 6.0, 1e-4);

    CHECK(entities.ApplyKey(first, "Active", "1"));
    CHECK(entities.ApplyKey(second, "PlayerControlled", "0"));
    w.Run(5);
    CHECK_NEAR(w.camera.y, 5.0, 1e-4);
}

TEST_CASE("behavior: fog picks priority, then the smaller volume, and survives a pause")
{
    MapBuilder map = MakeRoom();
    const Vector3 center = { 0.0f, 2.0f, 0.0f };
    map.Add({ "FogVolumeEntity", "", center, {}, { 20.0f, 20.0f, 20.0f }, { { "Near", "1" } }, {} });
    map.Add({ "FogVolumeEntity", "", center, {}, { 6.0f, 6.0f, 6.0f }, { { "Near", "2" } }, {} });
    const size_t top = map.Add({ "FogVolumeEntity", "", center, {}, { 10.0f, 10.0f, 10.0f }, { { "Near", "3" }, { "Priority", "1" } }, {} });
    const size_t autoStart = map.Add({ "LogicAutoEntity", "", {}, {}, {}, {}, {} });
    map.Connect(autoStart, { "OnMapSpawn", top, "Disable", "", 0.5f, false });

    MapWorld w(map);
    w.Run(5);
    CHECK_NEAR(w.GetScene().GetFog().nearDistance, 3.0, 1e-5);
    w.Run(30);
    CHECK_NEAR(w.GetScene().GetFog().nearDistance, 2.0, 1e-5);

    w.world.SetPaused(true);
    w.Run(3);
    CHECK(w.GetScene().GetFog().active);
    w.world.SetPaused(false);

    w.MovePlayer({ 15.0f, 1.0f, 0.0f });
    w.Run(3);
    CHECK(!w.GetScene().GetFog().active);
}

TEST_CASE("behavior: post-process volumes blend with distance")
{
    MapBuilder map = MakeRoom();
    map.Add({ "PostProcessVolumeEntity", "", { 10.0f, 2.0f, 0.0f }, {}, { 4.0f, 8.0f, 4.0f },
        { { "VignetteIntensity", "1" }, { "BlendDistance", "4" } }, {} });

    MapWorld w(map);
    w.Run(3);
    CHECK_NEAR(w.GetScene().GetPostProcess().vignetteIntensity, 0.0, 1e-5);
    w.MovePlayer({ 6.0f, 1.0f, 0.0f });
    w.Run(3);
    CHECK_NEAR(w.GetScene().GetPostProcess().vignetteIntensity, 0.5, 0.01);
    w.MovePlayer({ 10.0f, 1.0f, 0.0f });
    w.Run(3);
    CHECK_NEAR(w.GetScene().GetPostProcess().vignetteIntensity, 1.0, 1e-5);
}

TEST_CASE("behavior: UseGravity drops an entity onto the floor")
{
    MapBuilder map = MakeRoom();
    map.Add({ "DecalEntity", "", { 5.0f, 4.0f, 5.0f }, {}, {}, { { "UseGravity", "1" } }, {} });

    MapWorld w(map);
    w.Run(1);
    REQUIRE(w.GetScene().GetDecals().size() == 1);
    CHECK(w.GetScene().GetDecals()[0].transform.position.y > 3.5f);
    w.Run(100);
    CHECK_NEAR(w.GetScene().GetDecals()[0].transform.position.y, 0.0, 0.06);
}

TEST_CASE("behavior: unknown classes are skipped and a reload starts clean")
{
    MapBuilder map = MakeRoom();
    map.Add({ "NoSuchEntity", "", {}, {}, {}, {}, {} });
    const size_t light = map.Add({ "LightEntity", "", {}, {}, {}, {}, {} });
    const size_t autoStart = map.Add({ "LogicAutoEntity", "", {}, {}, {}, {}, {} });
    map.Connect(autoStart, { "OnMapSpawn", light, "SetIntensity", "9", 0.5f, false });

    MapWorld w(map);
    w.Run(40);
    CHECK_NEAR(w.LightIntensity(), 9.0, 1e-5);
    const size_t objects = w.GetScene().GetObjects().size();

    REQUIRE(w.world.LoadMap(w.dir.File("test.mapc").c_str()));
    w.Run(5);
    CHECK_NEAR(w.LightIntensity(), 1.0, 1e-5);
    CHECK(w.GetScene().GetObjects().size() == objects);
    w.Run(40);
    CHECK_NEAR(w.LightIntensity(), 9.0, 1e-5);
}
