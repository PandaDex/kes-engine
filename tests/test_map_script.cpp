#include "test_framework.h"
#include "ecs_test_components.h"
#include "ent_camera.h"
#include "entity_world.h"
#include "game_context.h"
#include "map_script.h"

void TestReceiverComponent::InputTurnOn(const EntityInput& input)
{
    received.push_back({ "TurnOn", std::string(input.value), input.caller, input.activator });
    if (input.game && input.game->entities)
        input.game->entities->FireOutput(input.self, "OnLit", input.activator, "lit");
}

namespace
{
    struct Fixture
    {
        GameContext context;
        MapScriptSystem script;
        EntityWorld entities;

        Fixture()
        {
            context.entities = &entities;
            context.mapScript = &script;
            entities.SetGameContext(&context);
            script.SetGameContext(&context);
            RegisterTestEntityTypes(entities.GetClasses());
        }

        EntityHandle Receiver()
        {
            EntitySpawnDesc desc;
            desc.className = "TestReceiverEntity";
            const EntityHandle entity = entities.Spawn(desc);
            entities.StartPending();
            return entity;
        }

        std::vector<TestReceiverComponent::Received>& Got(EntityHandle entity)
        {
            return entities.Get<TestReceiverComponent>(entity)->received;
        }

        void Link(EntityHandle from, const char* output, EntityHandle to, const char* input, const char* parameter = "",
            float delay = 0.0f, bool once = false)
        {
            MapScriptLink link;
            link.output = output;
            link.target = entities.GetGuid(to);
            link.input = input;
            link.parameter = parameter;
            link.delay = delay;
            link.once = once;
            script.AddLink(entities.GetGuid(from), link);
        }
    };
}

TEST_CASE("guid: round trips through text and bytes")
{
    Guid parsed;
    REQUIRE(Guid::Parse("{0123abcd-4567-89ef-0123-456789abcdef}", parsed));
    CHECK(parsed.ToString() == "0123abcd-4567-89ef-0123-456789abcdef");

    const uint8_t bytes[16] = { 0x01, 0x23, 0xab, 0xcd, 0x45, 0x67, 0x89, 0xef,
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef };
    CHECK(Guid::FromBytes(bytes) == parsed);

    Guid bad;
    CHECK(!Guid::Parse("0123abcd-4567-89ef-0123", bad));
    CHECK(!Guid::Parse("0123abcd_4567-89ef-0123-456789abcdef", bad));
    CHECK(!Guid::Parse("0123abcd-4567-89ef-0123-456789abcdeg", bad));
}

TEST_CASE("guid: generated guids are valid version 4 and distinct")
{
    const Guid a = Guid::Generate();
    const Guid b = Guid::Generate();
    CHECK(a.IsValid());
    CHECK(a != b);
    CHECK(a.ToString()[14] == '4');
}

TEST_CASE("entities: runtime entities get unique guids, map guids can be assigned")
{
    EntityWorld entities;
    const EntityHandle a = entities.Create();
    const EntityHandle b = entities.Create();
    CHECK(entities.GetGuid(a).IsValid());
    CHECK(entities.GetGuid(a) != entities.GetGuid(b));
    CHECK(entities.FindByGuid(entities.GetGuid(a)) == a);

    Guid saved;
    REQUIRE(Guid::Parse("11111111-2222-4333-8444-555555555555", saved));
    const Guid old = entities.GetGuid(a);
    CHECK(entities.SetGuid(a, saved));
    CHECK(entities.FindByGuid(saved) == a);
    CHECK(!entities.FindByGuid(old).IsValid());
    CHECK(!entities.SetGuid(b, saved)); // taken
    CHECK(entities.GetGuid(b) != saved);

    entities.Destroy(a);
    CHECK(!entities.FindByGuid(saved).IsValid());
    entities.Flush();
    CHECK(entities.SetGuid(b, saved)); // free again
}

TEST_CASE("entities: systems skip a spawned entity until it starts, lookups find it at once")
{
    Fixture f;
    int seen = 0;
    f.entities.GetSystems().Add({ "CountReceivers", SystemPhase::Update, [&seen](EcsWorld& ecs, const SystemContext&)
        {
            for (auto [entity, receiver] : ecs.Query<const TestReceiverComponent>())
            {
                (void)entity;
                (void)receiver;
                ++seen;
            }
        } });

    EntitySpawnDesc desc;
    desc.className = "TestReceiverEntity";
    desc.name = "receiver";
    const EntityHandle entity = f.entities.Spawn(desc);
    f.entities.RunPhase(SystemPhase::Update, 0.0f);
    CHECK(seen == 0);
    CHECK(f.entities.FindByTag("receiver") == entity);
    CHECK(f.entities.FindFirst<TestReceiverComponent>() == entity);

    f.entities.StartPending();
    f.entities.RunPhase(SystemPhase::Update, 0.0f);
    CHECK(seen == 1);
}

TEST_CASE("entities: keys set on a started entity reach every component's OnKeysChanged")
{
    Fixture f;
    EntitySpawnDesc desc;
    desc.className = "TestLampEntity";
    const EntityHandle lamp = f.entities.Spawn(desc);
    CHECK(f.entities.ApplyKey(lamp, "Style", "early"));
    CHECK(f.entities.Get<TestLampComponent>(lamp)->keysChanged == 0);

    f.entities.StartPending();
    CHECK(f.entities.ApplyKey(lamp, "Style", "warm"));
    CHECK(f.entities.Get<TestLampComponent>(lamp)->style == "warm");
    CHECK(f.entities.Get<TestLampComponent>(lamp)->keysChanged == 1);
    CHECK(!f.entities.ApplyKey(lamp, "NoSuchKey", "1"));
    CHECK(f.entities.ApplyKeys(lamp, { { "Brightness", "3" }, { "StartOn", "1" } }));
    CHECK(f.entities.Get<TestLampComponent>(lamp)->keysChanged == 2);
    CHECK(f.entities.Get<TestSwitchComponent>(lamp)->startOn);
}

TEST_CASE("mapscript: an output delivers the linked input on the next update")
{
    Fixture f;
    const EntityHandle source = f.Receiver();
    const EntityHandle target = f.Receiver();
    const EntityHandle player = f.entities.Create();
    f.Link(source, "OnLit", target, "SetLevel");

    f.entities.FireOutput(source, "OnLit", player, "0.5");
    CHECK(f.Got(target).empty()); // queued, not delivered inside FireOutput
    f.script.Update(0.0f);
    REQUIRE(f.Got(target).size() == 1);
    CHECK(f.Got(target)[0].input == "SetLevel");
    CHECK(f.Got(target)[0].value == "0.5");
    CHECK(f.Got(target)[0].caller == source);
    CHECK(f.Got(target)[0].activator == player);
}

TEST_CASE("mapscript: a link parameter overrides the output value")
{
    Fixture f;
    const EntityHandle source = f.Receiver();
    const EntityHandle target = f.Receiver();
    f.Link(source, "OnLit", target, "SetLevel", "2");

    f.entities.FireOutput(source, "OnLit", {}, "0.5");
    f.script.Update(0.0f);
    REQUIRE(f.Got(target).size() == 1);
    CHECK(f.Got(target)[0].value == "2");
}

TEST_CASE("mapscript: delays and once")
{
    Fixture f;
    const EntityHandle source = f.Receiver();
    const EntityHandle target = f.Receiver();
    f.Link(source, "OnLit", target, "TurnOn", "", 1.0f, true);

    f.entities.FireOutput(source, "OnLit");
    f.entities.FireOutput(source, "OnLit"); // the once link is gone after the first firing
    CHECK(f.script.GetLinkCount() == 0);
    f.script.Update(0.5f);
    CHECK(f.Got(target).empty());
    f.script.Update(0.6f);
    CHECK(f.Got(target).size() == 1);
    f.script.Update(5.0f);
    CHECK(f.Got(target).size() == 1);
}

TEST_CASE("mapscript: chains advance one step per update")
{
    Fixture f;
    const EntityHandle a = f.Receiver();
    const EntityHandle b = f.Receiver();
    f.Link(a, "OnLit", b, "TurnOn");
    f.Link(b, "OnLit", a, "TurnOn"); // a loop must not hang the frame

    f.entities.FireOutput(a, "OnLit");
    f.script.Update(0.0f);
    CHECK(f.Got(b).size() == 1);
    CHECK(f.Got(a).empty());
    f.script.Update(0.0f);
    CHECK(f.Got(a).size() == 1);
    CHECK(f.script.GetPendingEventCount() == 1);
}

TEST_CASE("mapscript: Kill, missing targets and targets without the input")
{
    Fixture f;
    const EntityHandle source = f.Receiver();
    const EntityHandle victim = f.Receiver();
    const EntityHandle plain = f.entities.Create();
    f.Link(source, "OnLit", victim, "Kill");
    f.Link(source, "OnLit", plain, "TurnOn");

    f.entities.FireOutput(source, "OnLit");
    f.script.Update(0.0f);
    CHECK(!f.entities.IsAlive(victim));
    CHECK(f.entities.IsAlive(plain));

    f.entities.Flush();
    f.entities.FireOutput(source, "OnLit"); // the victim is gone: nothing to deliver to, no crash
    f.script.Update(0.0f);
    CHECK(f.script.GetPendingEventCount() == 0);

    CHECK(!f.script.SendInput(source, "Unknown"));
    CHECK(f.script.SendInput(source, "SetLevel", {}, {}, "3"));
    CHECK(f.Got(source).back().value == "3");
}

TEST_CASE("mapscript: ports come from the entity's components")
{
    Fixture f;
    const EntityHandle lamp = f.Receiver();
    const EntityClassRegistry& classes = f.entities.GetClasses();
    CHECK(classes.HasInput(f.entities.GetEcs(), lamp, "TurnOn"));
    CHECK(classes.HasInput(f.entities.GetEcs(), lamp, "SetLevel"));
    CHECK(!classes.HasInput(f.entities.GetEcs(), lamp, "OnLit"));
    CHECK(classes.HasOutput(f.entities.GetEcs(), lamp, "OnLit"));
}

namespace
{
    struct TestOrderComponent
    {
        K_COMPONENT(TestOrder)

        std::string target;
        int value = 0;
        bool spawned = false;
        bool keysBeforeSpawn = false;

        void OnSpawn(const EntityContext& context)
        {
            spawned = true;
            if (!target.empty())
                context.game->entities->ApplyKey(context.game->entities->FindByTag(target), "Value", "5");
        }
        void OnKeysChanged(const EntityContext&) { keysBeforeSpawn = keysBeforeSpawn || !spawned; }
    };

    void AddOrderClass(EntityWorld& entities)
    {
        ComponentType& type = entities.GetClasses().AddComponent<TestOrderComponent>();
        type.keys = {
            { "Target", [](void* p, const std::string& v)
                { static_cast<TestOrderComponent*>(p)->target = v; return true; } },
            { "Value", [](void* p, const std::string& v)
                { static_cast<TestOrderComponent*>(p)->value = std::stoi(v); return true; } },
        };
        entities.AddClass({ "TestOrderEntity", false, { "TestOrder" }, {} });
    }
}

TEST_CASE("entities: class default Tags apply unless the map sets its own")
{
    Fixture f;
    f.entities.AddClass({ "TestTagged", false, { "TestReceiver" }, { { "Tags", "checkpoint, start" } } });
    EntitySpawnDesc desc;
    desc.className = "TestTagged";
    desc.name = "gate";
    const EntityHandle tagged = f.entities.Spawn(desc);
    desc.name.clear();
    desc.keys = { { "Tags", "boss" } };
    const EntityHandle own = f.entities.Spawn(desc);

    CHECK(f.entities.FindByTag("checkpoint") == tagged);
    CHECK(f.entities.HasTag(tagged, "start"));
    CHECK(std::string(f.entities.GetName(tagged)) == "gate");
    CHECK(f.entities.FindByTag("boss") == own);
    CHECK(!f.entities.HasTag(own, "checkpoint"));
}

TEST_CASE("entities: a class with an unregistered component doesn't spawn")
{
    Fixture f;
    f.entities.AddClass({ "TestBroken", false, { "TestReceiver", "Playre" }, {} });
    int received = 0;
    f.entities.GetEcs().OnAdd<TestReceiverComponent>([&](EcsWorld&, EntityHandle, TestReceiverComponent&)
        { ++received; });
    EntitySpawnDesc desc;
    desc.className = "TestBroken";
    desc.guid = Guid::Generate();
    CHECK(!f.entities.Spawn(desc).IsValid());
    CHECK(received == 0);
    CHECK(!f.entities.HasPendingStart());
    f.entities.Flush();
    CHECK(f.entities.GetEntityCount() == 0);

    desc.className = "TestReceiverEntity";
    const EntityHandle valid = f.entities.Spawn(desc);
    CHECK(f.entities.FindByGuid(desc.guid) == valid);
}

TEST_CASE("entities: a key set from another OnSpawn doesn't fire OnKeysChanged early")
{
    Fixture f;
    AddOrderClass(f.entities);
    EntitySpawnDesc setter;
    setter.className = "TestOrderEntity";
    setter.keys = { { "Target", "late" } };
    EntitySpawnDesc late;
    late.className = "TestOrderEntity";
    late.name = "late";
    f.entities.Spawn(setter);
    const EntityHandle target = f.entities.Spawn(late);
    f.entities.StartPending();

    const TestOrderComponent* order = f.entities.Get<TestOrderComponent>(target);
    REQUIRE(order != nullptr);
    CHECK(order->value == 5);
    CHECK(order->spawned);
    CHECK(!order->keysBeforeSpawn);
    CHECK(!f.entities.GetEcs().IsSuspended(target));

    f.entities.ApplyKey(target, "Value", "7");
    CHECK(f.entities.Get<TestOrderComponent>(target)->value == 7);
}

TEST_CASE("entities: DestroyAll inside a system leaves the world as it was")
{
    Fixture f;
    EntitySpawnDesc desc;
    desc.className = "TestReceiverEntity";
    desc.guid = Guid::Generate();
    const EntityHandle started = f.entities.Spawn(desc);
    f.entities.StartPending();
    desc.guid = Guid::Generate();
    const EntityHandle pending = f.entities.Spawn(desc);

    SystemDesc teardown;
    teardown.name = "Teardown";
    teardown.phase = SystemPhase::Update;
    teardown.run = [](EcsWorld&, const SystemContext& context)
    { context.game->entities->DestroyAll(); };
    f.entities.GetSystems().Add(teardown);
    f.entities.RunPhase(SystemPhase::Update, 0.0f);

    CHECK(f.entities.IsAlive(started));
    CHECK(f.entities.FindByGuid(f.entities.GetGuid(started)) == started);
    CHECK(f.entities.HasPendingStart());
    CHECK(f.entities.FindByGuid(desc.guid) == pending);

    f.entities.DestroyAll();
    CHECK(f.entities.GetEntityCount() == 0);
    CHECK(!f.entities.HasPendingStart());
    CHECK(!f.entities.FindByGuid(desc.guid).IsValid());
}

TEST_CASE("mapscript: an output fired while its source is destroyed still reaches its links")
{
    Fixture f;
    const EntityHandle source = f.Receiver();
    const EntityHandle target = f.Receiver();
    f.Link(source, "OnLit", target, "TurnOn");
    f.entities.GetEcs().OnRemove<TestReceiverComponent>([&](EcsWorld&, EntityHandle entity, TestReceiverComponent&)
        {
            if (entity == source)
                f.entities.FireOutput(entity, "OnLit", {}, "bye"); });
    f.entities.Destroy(source);
    f.entities.Flush();
    f.script.Update(0.1f);
    REQUIRE(f.Got(target).size() == 1);
    CHECK(f.Got(target)[0].value == "bye");
    CHECK(!f.entities.FindByGuid(f.entities.GetGuidEvenIfDying(source)).IsValid());
}

TEST_CASE("entities: a camera without a transform can't be or stay the active one")
{
    Fixture f;
    EcsWorld& ecs = f.entities.GetEcs();
    const EntityHandle first = f.entities.Create();
    ecs.Add(first, CameraComponent{});
    const EntityHandle second = f.entities.Create();
    ecs.Add(second, CameraComponent{});
    CHECK(f.context.SetActiveCamera(first));
    CHECK(f.context.GetActiveCamera() == first);

    ecs.Remove<TransformComponent>(second);
    CHECK(!f.context.SetActiveCamera(second));
    CHECK(f.context.GetActiveCamera() == first);

    ecs.Remove<TransformComponent>(first);
    f.entities.Flush();
    CHECK(!f.context.GetActiveCamera().IsValid());
}
