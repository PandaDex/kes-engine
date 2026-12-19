#include "test_framework.h"
#include <algorithm>
#include "ecs_test_components.h"

namespace
{
    EntityClassRegistry MakeRegistry()
    {
        EntityClassRegistry registry;
        RegisterTestEntityTypes(registry);
        return registry;
    }
}

TEST_CASE("ECS reflection: generated tables register components and classes")
{
    const EntityClassRegistry registry = MakeRegistry();
    REQUIRE(registry.GetClassCount() == 3);
    const EntityClass* lamp = registry.FindClass("TestLampEntity");
    REQUIRE(lamp != nullptr);
    CHECK(!lamp->solid);
    CHECK((lamp->components == std::vector<std::string>{ "TestLamp", "TestSwitch" }));
    const EntityClass* bare = registry.FindClass("TestBareLamp");
    REQUIRE(bare != nullptr);
    CHECK(bare->solid);
    CHECK(registry.FindClass("Nope") == nullptr);

    const ComponentType* type = registry.FindComponent("TestLamp");
    REQUIRE(type != nullptr);
    CHECK(type == registry.FindComponent(TestLampComponent::ComponentTypeId));
    CHECK(type->keys.size() == 9);
    CHECK(type->inputs.size() == 2);
    REQUIRE(type->outputs.size() == 1);
    CHECK(type->outputs[0].name == "OnLit");
}

TEST_CASE("ECS reflection: spawning applies defaults, then map keys, before OnAdd")
{
    const EntityClassRegistry registry = MakeRegistry();
    EcsWorld world;
    float brightnessOnAdd = -1.0f;
    world.OnAdd<TestLampComponent>([&](EcsWorld&, EntityHandle, TestLampComponent& lamp)
        { brightnessOnAdd = lamp.brightness; });

    std::vector<std::string> unused;
    const EntityHandle e = registry.Spawn(world, "TestLampEntity",
        { { "Power", "20" }, { "Steps", "12" }, { "Enabled", "0" }, { "Label", "hall" }, { "Color", "0.5 0.25 1" },
            { "Mode", "Pulse" }, { "StartOn", "1" }, { "Bogus", "x" } },
        &unused);
    REQUIRE(world.IsAlive(e));
    const TestLampComponent* lamp = world.Get<TestLampComponent>(e);
    REQUIRE(lamp != nullptr);
    CHECK(lamp->brightness == 10.0f);
    CHECK(brightnessOnAdd == 10.0f);
    CHECK(lamp->steps == 8);
    CHECK(!lamp->enabled);
    CHECK(lamp->label == "hall");
    CHECK(lamp->color.y == 0.25f);
    CHECK(lamp->mode == TestLampMode::Pulse);
    CHECK(lamp->style == "neon");
    REQUIRE(world.Get<TestSwitchComponent>(e) != nullptr);
    CHECK(world.Get<TestSwitchComponent>(e)->startOn);
    CHECK((unused == std::vector<std::string>{ "Bogus" }));

    const EntityHandle plain = registry.Spawn(world, "TestLampEntity", { { "Mode", "1" }, { "Steps", "0" }, { "Style", "plain" } });
    CHECK(world.Get<TestLampComponent>(plain)->brightness == 2.0f);
    CHECK(world.Get<TestLampComponent>(plain)->mode == TestLampMode::Flicker);
    CHECK(world.Get<TestLampComponent>(plain)->steps == 1);
    CHECK(world.Get<TestLampComponent>(plain)->style == "plain");

    const EntityHandle bare = registry.Spawn(world, "TestBareLamp", { { "Mode", "nonsense" } });
    CHECK(world.Get<TestLampComponent>(bare)->brightness == 1.0f);
    CHECK(world.Get<TestLampComponent>(bare)->mode == TestLampMode::Steady);
    CHECK(world.Get<TestSwitchComponent>(bare) == nullptr);

    const size_t count = world.GetEntityCount();
    CHECK(!registry.Spawn(world, "Nope", {}).IsValid());
    CHECK(world.GetEntityCount() == count);
}

TEST_CASE("ECS reflection: a live key adds a missing optional component once")
{
    EntityClassRegistry registry = MakeRegistry();
    registry.AddOptionalComponent("TestSwitch");
    EcsWorld world;
    int added = 0;
    world.OnAdd<TestSwitchComponent>([&](EcsWorld&, EntityHandle, TestSwitchComponent& sw)
        { added += sw.startOn ? 1 : 0; });

    const EntityHandle bare = registry.Spawn(world, "TestBareLamp", {});
    REQUIRE(world.Get<TestSwitchComponent>(bare) == nullptr);
    CHECK(registry.ApplyKey(world, bare, "StartOn", "1"));
    REQUIRE(world.Get<TestSwitchComponent>(bare) != nullptr);
    CHECK(world.Get<TestSwitchComponent>(bare)->startOn);
    CHECK(added == 1);
    CHECK(registry.ApplyKey(world, bare, "StartOn", "0"));
    CHECK(!world.Get<TestSwitchComponent>(bare)->startOn);
    CHECK(added == 1);
    CHECK(!registry.ApplyKey(world, bare, "Bogus", "1"));
}

TEST_CASE("ECS reflection: number keys keep the precision of their member")
{
    double wide = 1.0;
    CHECK(entitykeys::ApplyFloat(wide, "16777217", entitykeys::kNoMin, entitykeys::kNoMax));
    CHECK(wide == 16777217.0);
    CHECK(entitykeys::ApplyFloat(wide, "invalid", entitykeys::kNoMin, entitykeys::kNoMax));
    CHECK(wide == 16777217.0);
    float narrow = 0.0f;
    entitykeys::ApplyFloat(narrow, "20", 0.0, 10.0);
    CHECK(narrow == 10.0f);

    int64_t big = 9007199254740993;
    CHECK(entitykeys::ApplyInt(big, "invalid", entitykeys::kNoMin, entitykeys::kNoMax));
    CHECK(big == 9007199254740993);
    entitykeys::ApplyInt(big, "9007199254740995", entitykeys::kNoMin, entitykeys::kNoMax);
    CHECK(big == 9007199254740995);
    uint64_t huge = 18446744073709551615ull;
    entitykeys::ApplyInt(huge, "", entitykeys::kNoMin, entitykeys::kNoMax);
    CHECK(huge == 18446744073709551615ull);
    entitykeys::ApplyInt(huge, "-5", entitykeys::kNoMin, entitykeys::kNoMax);
    CHECK(huge == 0);

    int steps = 4;
    entitykeys::ApplyInt(steps, "2.9", 1.0, 8.0);
    CHECK(steps == 2);
    entitykeys::ApplyInt(steps, "1e1", 1.0, 8.0);
    CHECK(steps == 8);
    entitykeys::ApplyInt(steps, "-3", 1.0, 8.0);
    CHECK(steps == 1);
    uint8_t small = 0;
    entitykeys::ApplyInt(small, "300", entitykeys::kNoMin, entitykeys::kNoMax);
    CHECK(small == 255);
}

TEST_CASE("ECS reflection: inputs go to every component that has them")
{
    const EntityClassRegistry registry = MakeRegistry();
    EcsWorld world;
    const EntityHandle e = registry.Spawn(world, "TestLampEntity", { { "Enabled", "0" } });
    const EntityHandle activator = world.Create();
    CHECK(registry.HasInput(world, e, "TurnOn"));
    CHECK(registry.HasInput(world, e, "Detach"));
    CHECK(!registry.HasInput(world, e, "Explode"));
    CHECK(registry.HasOutput(world, e, "OnLit"));
    CHECK(!registry.HasOutput(world, e, "TurnOn"));

    CHECK(registry.SendInput("TurnOn", { world, nullptr, e, activator, activator, "bright" }) == 2);
    CHECK(world.Get<TestLampComponent>(e)->enabled);
    CHECK(world.Get<TestLampComponent>(e)->lastValue == "bright");
    CHECK(world.Get<TestLampComponent>(e)->turnedOn == 1);
    CHECK(world.Get<TestSwitchComponent>(e)->turnedOn == 1);
    CHECK(registry.SendInput("Explode", { world, nullptr, e, {}, {}, {} }) == 0);

    CHECK(registry.SendInput("Detach", { world, nullptr, e, {}, {}, {} }) == 1);
    CHECK(registry.SendInput("TurnOn", { world, nullptr, e, {}, {}, {} }) == 1);
    world.Flush();
    CHECK(!registry.HasInput(world, e, "Detach"));
    CHECK(world.Get<TestLampComponent>(e)->turnedOn == 2);

    world.Destroy(e);
    CHECK(registry.SendInput("TurnOn", { world, nullptr, e, {}, {}, {} }) == 0);
}
