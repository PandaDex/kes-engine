#include "test_framework.h"
#include <algorithm>
#include <memory>
#include <set>
#include "ecs_scheduler.h"
#include "ecs_world.h"

namespace
{
    struct PositionComponent
    {
        K_COMPONENT(TestPosition)
        float x = 0.0f;
    };

    struct VelocityComponent
    {
        K_COMPONENT(TestVelocity)
        float x = 0.0f;
    };

    struct FrozenTag
    {
        K_COMPONENT(TestFrozen)
    };

    struct OwnedComponent
    {
        K_COMPONENT(TestOwned)
        std::unique_ptr<int> value;
        std::string text = "a string too long for the small buffer";
    };

    struct alignas(64) WideComponent
    {
        K_COMPONENT(TestWide)
        float values[16] = {};
    };

    size_t CountPositions(EcsWorld& ecs)
    {
        size_t count = 0;
        for (auto [entity, position] : ecs.Query<const PositionComponent>())
            count += entity.IsValid() && position.x >= 0.0f ? 1 : 0;
        return count;
    }
}

TEST_CASE("ecs: handles go stale when their entity is gone")
{
    EcsWorld ecs;
    CHECK(!ecs.IsAlive({}));
    const EntityHandle a = ecs.Create();
    CHECK(ecs.IsAlive(a));
    CHECK(EntityHandle::FromId(a.ToId()) == a);
    ecs.Add(a, PositionComponent{ 1.0f });

    ecs.Destroy(a);
    CHECK(!ecs.IsAlive(a));
    CHECK(ecs.Get<PositionComponent>(a) == nullptr);
    ecs.Flush();

    const EntityHandle b = ecs.Create();
    CHECK(b.index == a.index);
    CHECK(b != a);
    CHECK(!ecs.IsAlive(a));
    CHECK(!ecs.Has<PositionComponent>(b));
    ecs.Destroy(a);
    CHECK(ecs.IsAlive(b));
    CHECK(ecs.Add(a, PositionComponent{}) == nullptr);
}

TEST_CASE("ecs: handles stay unique across DestroyAll")
{
    EcsWorld ecs;
    const EntityHandle a = ecs.Create();
    ecs.DestroyAll();
    CHECK(ecs.GetEntityCount() == 0);
    const EntityHandle b = ecs.Create();
    CHECK(a.ToId() != b.ToId());
    CHECK(!ecs.IsAlive(a));
}

TEST_CASE("ecs: components are added, replaced and removed")
{
    EcsWorld ecs;
    const EntityHandle e = ecs.Create();
    CHECK(!ecs.Remove<PositionComponent>(e));
    REQUIRE(ecs.Add(e, PositionComponent{ 2.0f }) != nullptr);
    CHECK(ecs.Has<PositionComponent>(e));
    CHECK(!ecs.Has<VelocityComponent>(e));
    ecs.Add(e, PositionComponent{ 3.0f });
    CHECK_NEAR(ecs.Get<PositionComponent>(e)->x, 3.0, 1e-6);
    CHECK(CountPositions(ecs) == 1);

    CHECK(ecs.Remove<PositionComponent>(e));
    CHECK(!ecs.Remove<PositionComponent>(e));
    CHECK(ecs.Get<PositionComponent>(e) == nullptr);
    CHECK(CountPositions(ecs) == 0);

    ecs.Add(e, PositionComponent{ 4.0f });
    ecs.Flush();
    REQUIRE(ecs.Get<PositionComponent>(e) != nullptr);
    CHECK_NEAR(ecs.Get<PositionComponent>(e)->x, 4.0, 1e-6);

    const EcsWorld& constant = ecs;
    CHECK(constant.Get<PositionComponent>(e) == ecs.Get<PositionComponent>(e));
}

TEST_CASE("ecs: queries match, filter and write")
{
    EcsWorld ecs;
    std::set<uint64_t> moving;
    for (int i = 0; i < 100; ++i)
    {
        const EntityHandle e = ecs.Create();
        ecs.Add(e, PositionComponent{ static_cast<float>(i) });
        if (i % 2 == 0)
            ecs.Add(e, VelocityComponent{ 1.0f });
        if (i % 10 == 0)
            ecs.Add(e, FrozenTag{});
        if (i % 2 == 0 && i % 10 != 0)
            moving.insert(e.ToId());
    }

    std::set<uint64_t> seen;
    for (auto [entity, position, velocity] : ecs.Query<PositionComponent, const VelocityComponent>(Without<FrozenTag>{}))
    {
        seen.insert(entity.ToId());
        position.x += velocity.x * 1000.0f;
    }
    CHECK(seen == moving);

    size_t frozen = 0, moved = 0;
    for (auto [entity, position] : ecs.Query<const PositionComponent>(With<FrozenTag>{}))
        frozen += position.x < 1000.0f ? 1 : 0;
    for (auto [entity, position] : ecs.Query<const PositionComponent>(With<VelocityComponent>{}, Without<FrozenTag>{}))
        moved += position.x >= 1000.0f ? 1 : 0;
    CHECK(frozen == 10);
    CHECK(moved == moving.size());

    size_t unused = 0;
    for (auto [entity, position, wide] : ecs.Query<PositionComponent, WideComponent>())
        unused += entity.IsValid() ? 1 : 0;
    CHECK(unused == 0);
}

TEST_CASE("ecs: references survive adding and removing until the flush")
{
    EcsWorld ecs;
    const EntityHandle first = ecs.Create();
    OwnedComponent* component = ecs.Add(first, OwnedComponent{ std::make_unique<int>(7) });
    std::vector<EntityHandle> others;
    for (int i = 0; i < 5000; ++i)
    {
        others.push_back(ecs.Create());
        ecs.Add(others.back(), OwnedComponent{ std::make_unique<int>(i) });
    }
    CHECK(ecs.Get<OwnedComponent>(first) == component);

    ecs.Destroy(first);
    CHECK(*component->value == 7);

    for (size_t i = 0; i < others.size(); i += 2)
        ecs.Destroy(others[i]);
    ecs.Flush();
    CHECK(ecs.GetEntityCount() == 2500);
    bool intact = true;
    for (size_t i = 1; i < others.size(); i += 2)
    {
        const OwnedComponent* left = ecs.Get<OwnedComponent>(others[i]);
        intact = intact && left && *left->value == static_cast<int>(i) && left->text.size() > 30;
    }
    CHECK(intact);
}

TEST_CASE("ecs: creating and destroying while iterating is safe")
{
    EcsWorld ecs;
    for (int i = 0; i < 300; ++i)
        ecs.Add(ecs.Create(), PositionComponent{ static_cast<float>(i) });

    int visited = 0;
    for (auto [entity, position] : ecs.Query<PositionComponent>())
    {
        ++visited;
        ecs.Add(ecs.Create(), PositionComponent{ 1000.0f });
        if (static_cast<int>(position.x) % 3 == 0)
            ecs.Destroy(entity);
    }
    CHECK(visited == 300);
    CHECK(CountPositions(ecs) == 500);
    ecs.Flush();
    CHECK(CountPositions(ecs) == 500);
    CHECK(ecs.GetEntityCount() == 500);
}

TEST_CASE("ecs: destroying a later entity while iterating skips it")
{
    EcsWorld ecs;
    const EntityHandle first = ecs.Create(), second = ecs.Create();
    ecs.Add(first, PositionComponent{});
    ecs.Add(second, PositionComponent{});
    int visited = 0;
    for (auto [entity, position] : ecs.Query<PositionComponent>())
    {
        ++visited;
        ecs.Destroy(entity == first ? second : first);
    }
    CHECK(visited == 1);
}

TEST_CASE("ecs: over-aligned components stay aligned")
{
    EcsWorld ecs;
    bool aligned = true;
    for (int i = 0; i < 100; ++i)
    {
        const WideComponent* wide = ecs.Add<WideComponent>(ecs.Create());
        aligned = aligned && reinterpret_cast<uintptr_t>(wide) % 64 == 0;
    }
    CHECK(aligned);
}

TEST_CASE("ecs: hooks run once per component")
{
    EcsWorld ecs;
    int added = 0, removed = 0;
    float lastRemoved = 0.0f;
    ecs.OnAdd<PositionComponent>([&](EcsWorld&, EntityHandle, PositionComponent&)
        { ++added; });
    ecs.OnRemove<PositionComponent>([&](EcsWorld&, EntityHandle, PositionComponent& position)
        {
            ++removed;
            lastRemoved = position.x; });

    const EntityHandle a = ecs.Create(), b = ecs.Create();
    ecs.Add(a, PositionComponent{ 1.0f });
    ecs.Add(a, PositionComponent{ 2.0f });
    CHECK(added == 2);
    CHECK(removed == 1);
    CHECK_NEAR(lastRemoved, 1.0, 1e-6);

    ecs.Remove<PositionComponent>(a);
    CHECK(removed == 1);
    ecs.Destroy(a);
    ecs.Destroy(a);
    ecs.Flush();
    ecs.Flush();
    CHECK(removed == 2);
    CHECK_NEAR(lastRemoved, 2.0, 1e-6);

    ecs.Add(b, PositionComponent{ 3.0f });
    ecs.Remove<PositionComponent>(b);
    ecs.Add(b, PositionComponent{ 4.0f });
    CHECK(removed == 3);
    ecs.Flush();
    CHECK(removed == 3);
    ecs.DestroyAll();
    CHECK(removed == 4);
    CHECK(added == 4);
}

TEST_CASE("ecs: remove hooks see dying siblings and may create or destroy")
{
    EcsWorld ecs;
    const EntityHandle parent = ecs.Create(), child = ecs.Create();
    EntityHandle debris;
    float sibling = 0.0f;
    ecs.OnRemove<PositionComponent>([&](EcsWorld& world, EntityHandle entity, PositionComponent&)
        {
            if (entity != parent)
                return;
            if (const VelocityComponent* velocity = world.GetDying<VelocityComponent>(entity))
                sibling = velocity->x;
            world.Destroy(child);
            debris = world.Create();
            world.Add(debris, PositionComponent{ 9.0f }); });
    ecs.Add(parent, VelocityComponent{ 5.0f });
    ecs.Add(parent, PositionComponent{});
    ecs.Add(child, PositionComponent{});

    ecs.Destroy(parent);
    ecs.Flush();
    CHECK_NEAR(sibling, 5.0, 1e-6);
    CHECK(!ecs.IsAlive(child));
    REQUIRE(ecs.IsAlive(debris));
    CHECK(ecs.GetEntityCount() == 1);
    CHECK(CountPositions(ecs) == 1);
}

TEST_CASE("ecs: a query inside a replace hook still reads the old component")
{
    EcsWorld ecs;
    float seen = 0.0f;
    ecs.OnRemove<PositionComponent>([&](EcsWorld& world, EntityHandle, PositionComponent&)
        {
            for (auto [entity, velocity, position] : world.Query<VelocityComponent, PositionComponent>())
                seen += position.x; });
    const EntityHandle e = ecs.Create();
    ecs.Add(e, VelocityComponent{});
    ecs.Add(e, PositionComponent{ 3.0f });
    ecs.Add(e, PositionComponent{ 4.0f });
    CHECK_NEAR(seen, 3.0, 1e-6);
    CHECK_NEAR(ecs.Get<PositionComponent>(e)->x, 4.0, 1e-6);
}

TEST_CASE("ecs: DestroyAll ends even when a hook keeps spawning")
{
    EcsWorld ecs;
    ecs.OnRemove<PositionComponent>([](EcsWorld& world, EntityHandle, PositionComponent&)
        { world.Add(world.Create(), PositionComponent{}); });
    const EntityHandle first = ecs.Create();
    ecs.Add(first, PositionComponent{});
    ecs.DestroyAll();
    CHECK(ecs.GetEntityCount() == 0);
    CHECK(CountPositions(ecs) == 0);
    CHECK(!ecs.IsAlive(first));
    ecs.Add(ecs.Create(), PositionComponent{});
    CHECK(CountPositions(ecs) == 1);
}

TEST_CASE("ecs: DestroyAll ends when a hook keeps creating and destroying successors")
{
    EcsWorld ecs;
    ecs.OnRemove<PositionComponent>([](EcsWorld& world, EntityHandle, PositionComponent&)
        {
            const EntityHandle successor = world.Create();
            world.Add(successor, PositionComponent{});
            world.Destroy(successor); });
    ecs.Add(ecs.Create(), PositionComponent{});
    ecs.DestroyAll();
    CHECK(ecs.GetEntityCount() == 0);
    CHECK(CountPositions(ecs) == 0);
}

TEST_CASE("ecs: a remove hook cannot replace the component it is removing")
{
    EcsWorld ecs;
    const EntityHandle e = ecs.Create();
    int removed = 0;
    PositionComponent sentinel;
    PositionComponent* nested = &sentinel;
    ecs.OnRemove<PositionComponent>([&](EcsWorld& world, EntityHandle entity, PositionComponent& position)
        {
            ++removed;
            nested = world.Add(entity, PositionComponent{ 99.0f });
            position.x += 0.5f; });
    ecs.Add(e, PositionComponent{ 1.0f });
    ecs.Add(e, PositionComponent{ 2.0f });
    CHECK(nested == nullptr);
    CHECK(removed == 1);
    CHECK_NEAR(ecs.Get<PositionComponent>(e)->x, 2.0, 1e-6);

    ecs.Remove<PositionComponent>(e);
    ecs.Flush();
    CHECK(removed == 2);
    CHECK(nested == nullptr);
    CHECK(ecs.Get<PositionComponent>(e) == nullptr);
}

TEST_CASE("ecs: a remove hook may re-add a sibling's component in the same flush")
{
    EcsWorld ecs;
    const EntityHandle a = ecs.Create(), b = ecs.Create();
    ecs.Add(a, PositionComponent{ 1.0f });
    ecs.Add(b, PositionComponent{ 2.0f });
    ecs.OnRemove<PositionComponent>([&](EcsWorld& world, EntityHandle entity, PositionComponent&)
        {
            if (entity == a)
                world.Add(b, PositionComponent{ 5.0f }); });
    ecs.Remove<PositionComponent>(b);
    ecs.Remove<PositionComponent>(a);
    ecs.Flush();
    CHECK(ecs.Get<PositionComponent>(a) == nullptr);
    REQUIRE(ecs.Get<PositionComponent>(b) != nullptr);
    CHECK_NEAR(ecs.Get<PositionComponent>(b)->x, 5.0, 1e-6);
}

TEST_CASE("ecs: hooks cannot flush the slot an Add is still using")
{
    EcsWorld ecs;
    const EntityHandle e = ecs.Create();
    ecs.Add(e, OwnedComponent{ std::make_unique<int>(1) });
    ecs.OnRemove<OwnedComponent>([](EcsWorld& world, EntityHandle entity, OwnedComponent&)
        {
            world.Destroy(entity);
            world.Flush();
            world.DestroyAll(); });
    CHECK(ecs.Add(e, OwnedComponent{ std::make_unique<int>(2) }) == nullptr);
    CHECK(!ecs.IsAlive(e));
    ecs.Flush();
    CHECK(ecs.GetEntityCount() == 0);

    EcsWorld other;
    other.OnAdd<PositionComponent>([](EcsWorld& world, EntityHandle entity, PositionComponent&)
        {
            world.Destroy(entity);
            world.Flush(); });
    int laterHooks = 0;
    other.OnAdd<PositionComponent>([&](EcsWorld&, EntityHandle, PositionComponent& position)
        { laterHooks += position.x == 3.0f ? 1 : 0; });
    const EntityHandle f = other.Create();
    CHECK(other.Add(f, PositionComponent{ 3.0f }) == nullptr);
    CHECK(laterHooks == 1);
    other.Flush();
    CHECK(other.GetEntityCount() == 0);
}

TEST_CASE("ecs: a hook registered during dispatch waits for the next one")
{
    EcsWorld ecs;
    int extra = 0;
    std::string capture = "a capture too long for the small buffer of std::function";
    ecs.OnRemove<PositionComponent>([&, capture](EcsWorld& world, EntityHandle, PositionComponent&)
        {
            for (int i = 0; i < 64; ++i)
                world.OnRemove<PositionComponent>([&](EcsWorld&, EntityHandle, PositionComponent&)
                    { ++extra; });
            CHECK(capture.size() > 40); });
    const EntityHandle e = ecs.Create();
    ecs.Add(e, PositionComponent{});
    ecs.Destroy(e);
    ecs.Flush();
    CHECK(extra == 0);

    const EntityHandle f = ecs.Create();
    ecs.Add(f, PositionComponent{});
    ecs.Destroy(f);
    ecs.Flush();
    CHECK(extra == 64);
}

TEST_CASE("ecs: a throwing remove hook leaves the rest of the flush for later")
{
    EcsWorld ecs;
    const EntityHandle a = ecs.Create(), b = ecs.Create();
    ecs.Add(a, PositionComponent{ 1.0f });
    ecs.Add(b, PositionComponent{ 2.0f });
    int calls = 0;
    bool throwOnce = true;
    ecs.OnRemove<PositionComponent>([&](EcsWorld&, EntityHandle entity, PositionComponent&)
        {
            ++calls;
            if (entity == a && throwOnce)
            {
                throwOnce = false;
                throw 7;
            } });
    ecs.Destroy(a);
    ecs.Destroy(b);
    bool threw = false;
    try
    {
        ecs.Flush();
    }
    catch (int)
    {
        threw = true;
    }
    CHECK(threw);
    CHECK(calls == 1);
    ecs.Flush();
    CHECK(calls == 2);
    CHECK(ecs.GetEntityCount() == 0);
    CHECK(CountPositions(ecs) == 0);
    ecs.Add(ecs.Create(), PositionComponent{});
    CHECK(CountPositions(ecs) == 1);
}

TEST_CASE("ecs: Without sees a pool created while iterating")
{
    EcsWorld ecs;
    const EntityHandle first = ecs.Create(), second = ecs.Create();
    ecs.Add(first, PositionComponent{});
    ecs.Add(second, PositionComponent{});
    int visited = 0;
    for (auto [entity, position] : ecs.Query<PositionComponent>(Without<FrozenTag>{}))
    {
        ++visited;
        ecs.Add(entity == first ? second : first, FrozenTag{});
    }
    CHECK(visited == 1);
}

TEST_CASE("ecs: suspending while iterating skips the entity even if none were suspended")
{
    EcsWorld ecs;
    const EntityHandle first = ecs.Create(), second = ecs.Create();
    ecs.Add(first, PositionComponent{});
    ecs.Add(second, PositionComponent{});
    int visited = 0;
    for (auto [entity, position] : ecs.Query<PositionComponent>())
    {
        ++visited;
        ecs.Suspend(entity == first ? second : first);
    }
    CHECK(visited == 1);
}

TEST_CASE("ecs: systems run in phase order, then by constraint, then by registration")
{
    EcsWorld ecs;
    SystemScheduler scheduler;
    std::vector<std::string> ran;
    auto add = [&](const char* name, SystemPhase phase, std::vector<std::string> after = {}, std::vector<std::string> before = {})
    {
        SystemDesc desc;
        desc.name = name;
        desc.phase = phase;
        desc.run = [&ran, name](EcsWorld&, const SystemContext&)
        { ran.push_back(name); };
        desc.after = std::move(after);
        desc.before = std::move(before);
        return scheduler.Add(std::move(desc));
    };
    CHECK(add("c", SystemPhase::Update, { "b" }));
    CHECK(add("a", SystemPhase::Update));
    CHECK(add("b", SystemPhase::Update));
    CHECK(add("first", SystemPhase::Update, {}, { "a", "b" }));
    CHECK(add("sync", SystemPhase::RenderSync));
    CHECK(!add("", SystemPhase::Update));

    scheduler.RunPhase(SystemPhase::Update, ecs, {});
    CHECK((ran == std::vector<std::string>{ "first", "a", "b", "c" }));
    ran.clear();
    scheduler.RunPhase(SystemPhase::RenderSync, ecs, {});
    CHECK((ran == std::vector<std::string>{ "sync" }));

    CHECK(add("a", SystemPhase::RenderSync));
    CHECK(scheduler.Remove("first"));
    CHECK(!scheduler.Remove("first"));
    CHECK((scheduler.GetOrder(SystemPhase::Update) == std::vector<std::string>{ "b", "c" }));
    CHECK((scheduler.GetOrder(SystemPhase::RenderSync) == std::vector<std::string>{ "a", "sync" }));

    CHECK(add("x", SystemPhase::Touch, { "y" }));
    CHECK(add("y", SystemPhase::Touch, { "x" }));
    CHECK(scheduler.GetOrder(SystemPhase::Touch).size() == 2);
}

TEST_CASE("ecs: a system gets its context and cannot flush")
{
    EcsWorld ecs;
    SystemScheduler scheduler;
    for (int i = 0; i < 4; ++i)
        ecs.Add(ecs.Create(), PositionComponent{ static_cast<float>(i) });

    float dt = 0.0f;
    size_t visited = 0;
    SystemDesc desc;
    desc.name = "sweep";
    desc.run = [&](EcsWorld& world, const SystemContext& context)
    {
        dt = context.dt;
        for (auto [entity, position] : world.Query<PositionComponent>())
        {
            ++visited;
            world.Destroy(entity);
            world.Flush();
            world.DestroyAll();
        }
    };
    scheduler.Add(desc);
    SystemContext context;
    context.dt = 0.5f;
    scheduler.RunPhase(SystemPhase::Update, ecs, context);
    CHECK(visited == 4);
    CHECK_NEAR(dt, 0.5, 1e-6);
    ecs.Flush();
    CHECK(ecs.GetEntityCount() == 0);
}

TEST_CASE("ecs: a nested scheduler or a throwing system leaves the outer context intact")
{
    EcsWorld ecs;
    const EntityHandle doomed = ecs.Create();
    ecs.Add(doomed, PositionComponent{});
    SystemScheduler outer, inner;
    inner.Add({ "inner", SystemPhase::Update, [](EcsWorld&, const SystemContext&) {} });
    outer.Add({ "outer", SystemPhase::Update, [&](EcsWorld& world, const SystemContext& context)
        {
            inner.RunPhase(SystemPhase::Update, world, context);
            world.Destroy(doomed);
            world.Flush();
            CHECK(world.GetDying<PositionComponent>(doomed) != nullptr); } });
    outer.RunPhase(SystemPhase::Update, ecs, {});
    ecs.Flush();
    CHECK(ecs.GetEntityCount() == 0);

    int ran = 0;
    SystemScheduler throwing;
    throwing.Add({ "throws", SystemPhase::Update, [&](EcsWorld&, const SystemContext&)
        {
            if (++ran == 1)
                throw 1; } });
    bool threw = false;
    try
    {
        throwing.RunPhase(SystemPhase::Update, ecs, {});
    }
    catch (int)
    {
        threw = true;
    }
    CHECK(threw);
    throwing.RunPhase(SystemPhase::Update, ecs, {});
    CHECK(ran == 2);
    const EntityHandle e = ecs.Create();
    ecs.Destroy(e);
    ecs.Flush();
    CHECK(ecs.Create().index == e.index);
    CHECK(throwing.GetOrder(SystemPhase::Count).empty());
}

#ifndef NDEBUG
TEST_CASE("ecs: undeclared component access is reported in debug builds")
{
    EcsWorld ecs;
    SystemScheduler scheduler;
    const EntityHandle e = ecs.Create();
    ecs.Add(e, PositionComponent{});
    ecs.Add(e, VelocityComponent{});

    SystemDesc desc;
    desc.name = "move";
    desc.access = MakeSystemAccess<PositionComponent, const VelocityComponent>();
    desc.run = [](EcsWorld& world, const SystemContext&)
    {
        for (auto [entity, position, velocity] : world.Query<PositionComponent, const VelocityComponent>())
            position.x += velocity.x;
    };
    scheduler.Add(desc);
    scheduler.RunPhase(SystemPhase::Update, ecs, {});
    CHECK(ecs.GetAccessViolationCount() == 0);

    desc.run = [e](EcsWorld& world, const SystemContext&)
    {
        world.Get<VelocityComponent>(e)->x = 1.0f;
        world.Add(e, FrozenTag{});
    };
    scheduler.Add(desc);
    scheduler.RunPhase(SystemPhase::Update, ecs, {});
    CHECK(ecs.GetAccessViolationCount() == 2);
    CHECK(ecs.Get<VelocityComponent>(e) != nullptr);
    CHECK(ecs.GetAccessViolationCount() == 2);
}
#endif

TEST_CASE("ecs: queries skip suspended entities until they resume")
{
    EcsWorld ecs;
    const EntityHandle awake = ecs.Create();
    const EntityHandle asleep = ecs.Create();
    ecs.Add(awake, PositionComponent{ 1.0f });
    ecs.Add(asleep, PositionComponent{ 2.0f });
    ecs.Suspend(asleep);

    CHECK(ecs.IsSuspended(asleep));
    CHECK(!ecs.IsSuspended(awake));
    CHECK(CountPositions(ecs) == 1);
    size_t all = 0;
    for (auto [entity, position] : ecs.QueryAll<const PositionComponent>())
        all += entity == asleep || entity == awake ? 1 : 0;
    CHECK(all == 2);
    CHECK(ecs.Get<PositionComponent>(asleep) != nullptr);

    ecs.Resume(asleep);
    CHECK(CountPositions(ecs) == 2);

    ecs.Suspend(asleep);
    ecs.Destroy(asleep);
    ecs.Flush();
    const EntityHandle reused = ecs.Create();
    ecs.Add(reused, PositionComponent{ 3.0f });
    CHECK(!ecs.IsSuspended(reused));
    CHECK(CountPositions(ecs) == 2);
}
