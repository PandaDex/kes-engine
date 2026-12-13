#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include "test_framework.h"
#include "collision_world.h"
#include "material_file.h"
#include "render_common.h"
#include "scene.h"

namespace
{
    constexpr float kDt = 1.0f / 60.0f;

    WaterVolumeDesc Pool()
    {
        WaterVolumeDesc water;
        water.boundsMin = { -20.0f, -10.0f, -20.0f };
        water.boundsMax = { 20.0f, 0.0f, 20.0f };
        return water;
    }

    void Run(CollisionWorld& world, int steps)
    {
        for (int step = 0; step < steps; ++step)
            world.Step(kDt);
    }

    Vector3 PositionOf(const CollisionWorld& world, ColliderHandle handle)
    {
        Vector3 position, rotation;
        REQUIRE(world.GetBodyPose(handle, 1.0f, position, rotation));
        return position;
    }
}

TEST_CASE("water: a box half as dense as water floats half under")
{
    CollisionWorld world;
    world.AddWaterVolume(Pool());
    RigidBodyDesc desc;
    desc.position = { 0.0f, 2.0f, 0.0f };
    desc.density = 500.0f;
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    Run(world, 900);
    CHECK_NEAR(PositionOf(world, box).y, 0.0, 0.03);
    CHECK_NEAR(world.GetSubmergedFraction(box), 0.5, 0.03);
    CHECK_NEAR(world.GetLinearVelocity(box).y, 0.0, 0.05);
}

TEST_CASE("water: a turned box floats at the same draft")
{
    CollisionWorld world;
    world.AddWaterVolume(Pool());
    RigidBodyDesc desc;
    desc.position = { 0.0f, 2.0f, 0.0f };
    desc.rotation = { 0.4f, 0.7f, 0.2f };
    desc.density = 300.0f;
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.3f, 0.8f }, {}, desc);

    Run(world, 1200);
    CHECK_NEAR(world.GetSubmergedFraction(box), 0.3, 0.03);
}

TEST_CASE("water: spheres and capsules float by their density")
{
    CollisionWorld world;
    world.AddWaterVolume(Pool());
    RigidBodyDesc desc;
    desc.density = 250.0f;
    desc.position = { -3.0f, 2.0f, 0.0f };
    const ColliderHandle sphere = world.AddRigidSphere(0.5f, {}, desc);

    RigidShape capsuleShape;
    capsuleShape.type = ColliderType::Capsule;
    capsuleShape.radius = 0.3f;
    capsuleShape.halfHeight = 0.6f;
    desc.density = 700.0f;
    desc.position = { 3.0f, 2.0f, 0.0f };
    const ColliderHandle capsule = world.AddRigidShapes({ capsuleShape }, desc);

    Run(world, 1200);
    CHECK_NEAR(world.GetSubmergedFraction(sphere), 0.25, 0.03);
    CHECK(PositionOf(world, sphere).y > 0.0f);
    CHECK_NEAR(world.GetSubmergedFraction(capsule), 0.7, 0.05);
}

TEST_CASE("water: dense bodies and zero buoyancy sink")
{
    CollisionWorld world;
    world.AddBox({ 0.0f, -11.0f, 0.0f }, { 20.0f, 1.0f, 20.0f });
    world.AddWaterVolume(Pool());
    RigidBodyDesc desc;
    desc.position = { -2.0f, 1.0f, 0.0f };
    desc.density = 2500.0f;
    const ColliderHandle stone = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);
    desc.position = { 2.0f, 1.0f, 0.0f };
    desc.density = 200.0f;
    desc.buoyancy = 0.0f;
    const ColliderHandle anchor = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    Run(world, 900);
    CHECK_NEAR(PositionOf(world, stone).y, -9.5, 0.05);
    CHECK_NEAR(PositionOf(world, anchor).y, -9.5, 0.05);
    CHECK_NEAR(world.GetSubmergedFraction(stone), 1.0, 1e-3);
}

TEST_CASE("water: drag slows a sinking body below free fall")
{
    CollisionWorld world;
    WaterVolumeDesc water = Pool();
    water.boundsMin.y = -100.0f;
    water.linearDrag = 3.0f;
    world.AddWaterVolume(water);
    RigidBodyDesc desc;
    desc.position = { 0.0f, -1.0f, 0.0f };
    desc.density = 2000.0f;
    const ColliderHandle stone = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    Run(world, 240);
    // Terminal speed: (2000 - 1000) g / (drag * 1000) = 3.27 m/s.
    CHECK_NEAR(world.GetLinearVelocity(stone).y, -3.27, 0.05);
}

TEST_CASE("water: drag on a body of several shapes is capped as one")
{
    CollisionWorld world;
    WaterVolumeDesc water = Pool();
    water.linearDrag = 1.0e4f;
    world.AddWaterVolume(water);

    std::vector<RigidShape> shapes(4);
    for (size_t i = 0; i < shapes.size(); ++i)
    {
        shapes[i].type = ColliderType::Sphere;
        shapes[i].radius = 0.25f;
        shapes[i].center = { static_cast<float>(i) * 0.6f, 0.0f, 0.0f };
    }
    RigidBodyDesc desc;
    desc.position = { 0.0f, -5.0f, 0.0f };
    desc.density = 1000.0f;
    desc.gravityScale = 0.0f;
    const ColliderHandle body = world.AddRigidShapes(shapes, desc);
    world.SetLinearVelocity(body, { 10.0f, 0.0f, 0.0f });

    world.Step(kDt);
    const float speed = world.GetLinearVelocity(body).x;
    CHECK(speed > 4.0f);
    CHECK(speed < 10.0f);
}

TEST_CASE("water: only the part of a shape inside the volume displaces water")
{
    CollisionWorld world;
    world.AddWaterVolume(Pool());
    RigidBodyDesc desc;
    desc.gravityScale = 0.0f;
    desc.position = { 0.0f, -10.0f, 0.0f };
    const ColliderHandle low = world.AddRigidSphere(0.5f, {}, desc);
    desc.position = { 3.0f, -5.0f, 0.0f };
    const ColliderHandle inside = world.AddRigidSphere(0.5f, {}, desc);
    desc.position = { 6.0f, -10.25f, 0.0f };
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    world.Step(kDt);
    CHECK_NEAR(world.GetSubmergedFraction(low), 0.5, 0.02);
    CHECK_NEAR(world.GetSubmergedFraction(inside), 1.0, 1e-4);
    CHECK_NEAR(world.GetSubmergedFraction(box), 0.25, 0.02);
}

TEST_CASE("water: a shape overlapping a neighbouring volume's edge still floats in its own")
{
    CollisionWorld world;
    WaterVolumeDesc a;
    a.boundsMin = { -10.0f, -10.0f, -10.0f };
    a.boundsMax = { 0.0f, 0.0f, 10.0f };
    WaterVolumeDesc b = a;
    b.boundsMin.x = 0.0f;
    b.boundsMax.x = 10.0f;
    world.AddWaterVolume(a);
    world.AddWaterVolume(b);
    RigidBodyDesc desc;
    desc.gravityScale = 0.0f;
    desc.position = { 0.3f, -5.0f, 0.0f };
    const ColliderHandle sphere = world.AddRigidSphere(0.5f, {}, desc);
    world.Step(kDt);
    CHECK_NEAR(world.GetSubmergedFraction(sphere), 1.0, 1e-4);
}

TEST_CASE("water: the current carries a floating body")
{
    CollisionWorld world;
    WaterVolumeDesc water = Pool();
    water.flow = { 1.5f, 0.0f, 0.0f };
    world.AddWaterVolume(water);
    RigidBodyDesc desc;
    desc.position = { 0.0f, 0.0f, 0.0f };
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);
    desc.position = { 0.0f, 0.0f, 5.0f };
    desc.waterDrag = 0.0f;
    const ColliderHandle slick = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    Run(world, 600);
    CHECK_NEAR(world.GetLinearVelocity(box).x, 1.5, 0.1);
    CHECK(PositionOf(world, box).x > 8.0f);
    CHECK_NEAR(PositionOf(world, slick).x, 0.0, 0.01);
}

TEST_CASE("water: sampling reports depth, flow and moving waves")
{
    CollisionWorld world;
    WaterVolumeDesc water = Pool();
    water.flow = { 0.0f, 0.0f, 2.0f };
    const WaterHandle handle = world.AddWaterVolume(water);

    WaterSample sample = world.SampleWater({ 1.0f, -3.0f, 1.0f });
    CHECK(sample.inside);
    CHECK(sample.water == handle);
    CHECK_NEAR(sample.depth, 3.0, 1e-4);
    CHECK_NEAR(sample.flow.z, 2.0, 1e-4);
    CHECK(!world.SampleWater({ 1.0f, 0.5f, 1.0f }).inside);
    CHECK(!world.SampleWater({ 30.0f, -3.0f, 1.0f }).inside);
    CHECK(!world.SampleWater({ 1.0f, -11.0f, 1.0f }).inside);

    water.waveHeight = 1.0f;
    water.waveLength = 4.0f;
    world.SetWaterVolume(handle, water);
    float lowest = 1.0f, highest = -1.0f;
    for (int step = 0; step < 240; ++step)
    {
        const float surface = world.SampleWater({ 0.0f, -5.0f, 0.0f }).surfaceHeight;
        lowest = std::min(lowest, surface);
        highest = std::max(highest, surface);
        world.Step(kDt);
    }
    CHECK_NEAR(lowest, -0.5, 0.02);
    CHECK_NEAR(highest, 0.5, 0.02);

    world.SetWaterVolumeActive(handle, false);
    CHECK(!world.SampleWater({ 1.0f, -3.0f, 1.0f }).inside);
    CHECK(world.RemoveWaterVolume(handle));
    CHECK(!world.RemoveWaterVolume(handle));
}

TEST_CASE("water: waves keep a floating body bobbing")
{
    CollisionWorld world;
    WaterVolumeDesc water = Pool();
    water.waveHeight = 0.6f;
    water.waveLength = 10.0f;
    water.waveSpeed = 2.0f;
    world.AddWaterVolume(water);
    RigidBodyDesc desc;
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    Run(world, 300);
    float lowest = 10.0f, highest = -10.0f;
    for (int step = 0; step < 300; ++step)
    {
        world.Step(kDt);
        lowest = std::min(lowest, PositionOf(world, box).y);
        highest = std::max(highest, PositionOf(world, box).y);
    }
    CHECK(highest - lowest > 0.3f);
    CHECK(highest < 0.6f);
}

TEST_CASE("locks: locked axes and fixed rotation hold")
{
    CollisionWorld world;
    world.AddBox({ 0.0f, -1.0f, 0.0f }, { 20.0f, 1.0f, 20.0f });
    RigidBodyDesc desc;
    desc.position = { 0.0f, 2.0f, 0.0f };
    desc.lockX = true;
    desc.rotationLock = RotationLock::Fixed;
    desc.rotation = { 0.3f, 0.0f, 0.0f };
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);
    world.SetLinearVelocity(box, { 4.0f, 0.0f, 2.0f });

    Run(world, 120);
    Vector3 position, rotation;
    REQUIRE(world.GetBodyPose(box, 1.0f, position, rotation));
    CHECK_NEAR(position.x, 0.0, 0.01);
    CHECK(position.z > 0.5f);
    CHECK_NEAR(rotation.x, 0.3, 1e-3);

    world.SetPosition(box, { 5.0f, 2.0f, 0.0f });
    Run(world, 60);
    REQUIRE(world.GetBodyPose(box, 1.0f, position, rotation));
    CHECK_NEAR(position.x, 5.0, 0.01);
}

TEST_CASE("locks: a yaw-only body can't tip over")
{
    CollisionWorld world;
    world.AddBox({ 0.0f, -1.0f, 0.0f }, { 20.0f, 1.0f, 20.0f });
    RigidBodyDesc desc;
    desc.position = { 0.0f, 1.5f, 0.0f };
    desc.rotationLock = RotationLock::SpinY;
    const ColliderHandle pole = world.AddRigidBox({ 0.1f, 1.0f, 0.1f }, {}, desc);
    world.SetLinearVelocity(pole, { 3.0f, 0.0f, 0.0f });

    Run(world, 180);
    Vector3 position, rotation;
    REQUIRE(world.GetBodyPose(pole, 1.0f, position, rotation));
    CHECK_NEAR(rotation.x, 0.0, 0.01);
    CHECK_NEAR(rotation.z, 0.0, 0.01);
    CHECK_NEAR(position.y, 1.0, 0.03);
}

TEST_CASE("physics: worker threads simulate the same as one thread")
{
    const auto simulate = [](int workers)
    {
        CollisionWorld::SetDefaultWorkerCount(workers);
        CollisionWorld world;
        CHECK(world.GetWorkerCount() == workers);
        world.AddBox({ 0.0f, -11.0f, 0.0f }, { 20.0f, 1.0f, 20.0f });
        world.AddWaterVolume(Pool());
        std::vector<ColliderHandle> bodies;
        RigidBodyDesc desc;
        for (int i = 0; i < 64; ++i)
        {
            desc.position = { static_cast<float>(i % 8) - 4.0f, 2.0f + static_cast<float>(i / 8), 0.3f * static_cast<float>(i % 3) };
            desc.density = 200.0f + 40.0f * static_cast<float>(i % 7);
            bodies.push_back(world.AddRigidBox({ 0.4f, 0.4f, 0.4f }, {}, desc));
        }
        Run(world, 200);
        std::vector<Vector3> positions;
        for (ColliderHandle body : bodies)
            positions.push_back(PositionOf(world, body));
        return positions;
    };

    const std::vector<Vector3> single = simulate(1);
    const std::vector<Vector3> threaded = simulate(4);
    CollisionWorld::SetDefaultWorkerCount(0);
    REQUIRE(single.size() == threaded.size());
    bool same = true;
    for (size_t i = 0; i < single.size(); ++i)
        same = same && single[i].x == threaded[i].x && single[i].y == threaded[i].y && single[i].z == threaded[i].z;
    CHECK(same);
}

TEST_CASE("water events: a falling box enters, a lifted one leaves, a pushed one leaves a wake")
{
    CollisionWorld world;
    const WaterHandle water = world.AddWaterVolume(Pool());
    RigidBodyDesc desc;
    desc.position = { 2.0f, 3.0f, 1.0f };
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    std::vector<WaterEvent> events;
    int enters = 0;
    for (int step = 0; step < 120; ++step)
    {
        world.Step(kDt);
        world.DrainWaterEvents(water, events);
        for (const WaterEvent& event : events)
        {
            if (event.type != WaterEventType::Enter)
                continue;
            ++enters;
            CHECK(event.body == box);
            CHECK_NEAR(event.position.x, 2.0, 0.05);
            CHECK_NEAR(event.position.y, 0.0, 1e-4);
            CHECK(event.velocity.y < -5.0f);
            CHECK_NEAR(event.size, 1.0, 0.05);
        }
    }
    CHECK(enters == 1);
    CHECK(world.DrainWaterEvents(water, events) == 0);

    Run(world, 300);
    world.DrainWaterEvents(water, events);
    world.SetLinearVelocity(box, { 3.0f, 0.0f, 0.0f });
    Run(world, 30);
    world.DrainWaterEvents(water, events);
    CHECK(std::any_of(events.begin(), events.end(), [](const WaterEvent& e) { return e.type == WaterEventType::Wake; }));
    CHECK(events.size() < 10);

    world.SetPosition(box, { 2.0f, 5.0f, 1.0f });
    world.Step(kDt);
    world.DrainWaterEvents(water, events);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == WaterEventType::Exit);
}

TEST_CASE("water events: moving straight from one volume into another leaves one and enters the other")
{
    CollisionWorld world;
    WaterVolumeDesc a;
    a.boundsMin = { -10.0f, -5.0f, -10.0f };
    a.boundsMax = { -2.0f, 0.0f, 10.0f };
    WaterVolumeDesc b = a;
    b.boundsMin.x = 2.0f;
    b.boundsMax.x = 10.0f;
    const WaterHandle first = world.AddWaterVolume(a);
    const WaterHandle second = world.AddWaterVolume(b);
    RigidBodyDesc desc;
    desc.position = { -5.0f, -2.0f, 0.0f };
    const ColliderHandle box = world.AddRigidBox({ 0.5f, 0.5f, 0.5f }, {}, desc);

    std::vector<WaterEvent> events;
    world.Step(kDt);
    world.DrainWaterEvents(first, events);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == WaterEventType::Enter);

    world.SetPosition(box, { 5.0f, -2.0f, 0.0f });
    world.Step(kDt);
    world.DrainWaterEvents(first, events);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == WaterEventType::Exit);
    CHECK(events[0].body == box);
    world.DrainWaterEvents(second, events);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == WaterEventType::Enter);

    world.Step(kDt);
    world.DrainWaterEvents(first, events);
    CHECK(events.empty());
    world.DrainWaterEvents(second, events);
    for (const WaterEvent& event : events)
        CHECK(event.type != WaterEventType::Enter);
}

TEST_CASE("water events: a kinematic character wading through raises events without being pushed")
{
    CollisionWorld world;
    const WaterHandle water = world.AddWaterVolume(Pool());
    const ColliderHandle character = world.AddCapsule({ -5.0f, 2.0f, 0.0f }, 0.4f, 0.5f, false, {}, ColliderMotion::Kinematic);

    std::vector<WaterEvent> all, events;
    Vector3 position = { -5.0f, 2.0f, 0.0f };
    for (int step = 0; step < 120; ++step)
    {
        position.y = std::max(position.y - 0.05f, -0.2f);
        position.x += 0.05f;
        world.SetTargetPosition(character, position, kDt);
        world.Step(kDt);
        world.DrainWaterEvents(water, events);
        all.insert(all.end(), events.begin(), events.end());
    }
    CHECK(std::count_if(all.begin(), all.end(), [](const WaterEvent& e) { return e.type == WaterEventType::Enter; }) == 1);
    CHECK(std::any_of(all.begin(), all.end(), [](const WaterEvent& e) { return e.type == WaterEventType::Wake; }));
    CHECK_NEAR(world.GetWorldPosition(character).y, -0.2, 0.02);
    CHECK(world.GetSubmergedFraction(character) > 0.1f);
}

TEST_CASE("water ripples: age out, cap at the limit and fill the scene constants")
{
    Scene scene;
    WaterRipple ripple;
    ripple.position = { 1.0f, 2.0f, 3.0f };
    ripple.lifetime = 1.0f;
    for (size_t i = 0; i < kMaxWaterRipples + 10; ++i)
        scene.AddWaterRipple(ripple);
    CHECK(scene.GetWaterRipples().size() == kMaxWaterRipples);

    WaterSurfaceWaves waves;
    waves.boundsMin = { -1.0f, 0.0f, -2.0f };
    waves.boundsMax = { 1.0f, 2.0f, 2.0f };
    waves.direction = { 0.0f, 0.0f, 3.0f };
    waves.height = 0.5f;
    waves.time = 4.0f;
    waves.clarity = 6.0f;
    waves.caustics = 0.5f;
    for (size_t i = 0; i < kMaxWaterSurfaces + 2; ++i)
        scene.SubmitWaterSurface(waves);
    CHECK(scene.GetWaterSurfaces().size() == kMaxWaterSurfaces);

    scene.UpdateWaterRipples(0.5f);
    render::SceneCBData cb = {};
    render::FillWaterConstants(cb, scene);
    CHECK(cb.waterParams[0] == static_cast<float>(kMaxWaterRipples));
    CHECK(cb.waterParams[1] == static_cast<float>(kMaxWaterSurfaces));
    CHECK(cb.waterRipples[5][0] == 1.0f);
    CHECK(cb.waterRipples[5][1] == 3.0f);
    CHECK_NEAR(cb.waterRipples[5][2], 0.5, 1e-6);
    CHECK(cb.waterRippleShapes[5][3] == 2.0f);
    CHECK(cb.waterSurfaceWaves[0][1] == 1.0f);
    CHECK(cb.waterSurfaceParams[0][1] == 4.0f);
    CHECK(cb.waterSurfaceParams[0][2] == 2.0f);
    CHECK(cb.waterSurfaceLook[0][0] == 1.0f);
    CHECK(cb.waterSurfaceLook[0][1] == 6.0f);
    CHECK(cb.waterSurfaceLook[0][2] == 0.5f);
    CHECK(cb.waterParams[2] == 0.0f);
    render::SetRefractionAvailability(cb, true, false);
    CHECK(cb.waterParams[2] == 1.0f);
    CHECK(cb.waterParams[3] == 0.0f);

    scene.UpdateWaterRipples(0.6f);
    CHECK(scene.GetWaterRipples().empty());
    scene.ClearSubmittedWaterSurfaces();
    CHECK(scene.GetWaterSurfaces().empty());
}

TEST_CASE("water: a light box dropped from high plunges to the floor and comes back up")
{
    CollisionWorld world;
    world.AddBox({ 0.0f, -5.0f, 0.0f }, { 20.0f, 1.0f, 20.0f });
    WaterVolumeDesc water = Pool();
    water.boundsMin.y = -4.0f;
    world.AddWaterVolume(water);
    std::vector<ConvexCollider> hulls(1);
    hulls[0].planes = {
        { { 1.0f, 0.0f, 0.0f }, 0.5f }, { { -1.0f, 0.0f, 0.0f }, 0.5f },
        { { 0.0f, 1.0f, 0.0f }, 0.5f }, { { 0.0f, -1.0f, 0.0f }, 0.5f },
        { { 0.0f, 0.0f, 1.0f }, 0.5f }, { { 0.0f, 0.0f, -1.0f }, 0.5f },
    };
    hulls[0].boundsMin = { -0.5f, -0.5f, -0.5f };
    hulls[0].boundsMax = { 0.5f, 0.5f, 0.5f };
    RigidBodyDesc desc;
    desc.position = { 0.0f, 6.0f, 0.0f };
    desc.density = 700.0f;
    const ColliderHandle crate = world.AddRigidHulls(hulls, desc);

    float lowest = 10.0f;
    for (int step = 0; step < 900; ++step)
    {
        world.Step(kDt);
        lowest = std::min(lowest, PositionOf(world, crate).y);
    }
    CHECK(lowest < -2.0f);
    CHECK_NEAR(world.GetSubmergedFraction(crate), 0.7, 0.03);
}

TEST_CASE("water: the Refraction material key sets the flag the renderer copies the scene for")
{
    MaterialFileData file;
    const std::string roots = KES_TEST_CONTENT_DIRS;
    const std::string path = roots.substr(roots.find('|') + 1) + "/engine/materials/water.mat";
    REQUIRE(LoadMaterialFile(path.c_str(), file));
    CHECK((file.material.flags & MaterialFlag_Refraction) != 0);
    CHECK((file.material.flags & MaterialFlag_Transparent) != 0);

    struct Item { const MaterialData* material; };
    MaterialData plain;
    std::vector<Item> items = { { &plain }, { nullptr } };
    CHECK(!render::AnyRefractiveDraw(items));
    items.push_back({ &file.material });
    CHECK(render::AnyRefractiveDraw(items));
}
