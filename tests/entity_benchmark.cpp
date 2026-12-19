#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "ecs_world.h"
#include "entity_world.h"
#include "game_context.h"
#include "scene.h"

namespace
{
    struct BenchTransform
    {
        K_COMPONENT(BenchTransform)
        Vector3 position;
    };

    struct BenchVelocity
    {
        K_COMPONENT(BenchVelocity)
        Vector3 value;
    };

    struct BenchTarget
    {
        K_COMPONENT(BenchTarget)
    };

    volatile float g_sink = 0.0f;

    template<typename Fn>
    double Measure(Fn&& fn, int repeat = 1)
    {
        std::vector<double> times;
        for (int run = 0; run < 21; ++run)
        {
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < repeat; ++i)
                fn();
            times.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / repeat);
        }
        std::sort(times.begin(), times.end());
        return times[times.size() / 2];
    }

    void Report(const char* name, double microseconds)
    {
        std::printf("  %-28s %12.2f us\n", name, microseconds);
    }
}

int main(int argc, char** argv)
{
    const int count = argc > 1 ? std::max(std::atoi(argv[1]), 1) : 5000;
    std::printf("%d entities\n", count);

    Report("spawn and destroy", Measure([&]
                                    {
            EcsWorld ecs;
            for (int i = 0; i < count; ++i)
            {
                const EntityHandle e = ecs.Create();
                ecs.Add<BenchTransform>(e);
                ecs.Add<BenchVelocity>(e);
            }
            ecs.DestroyAll(); }));

    EcsWorld ecs;
    std::vector<EntityHandle> handles;
    for (int i = 0; i < count; ++i)
    {
        const EntityHandle e = ecs.Create();
        ecs.Add<BenchTransform>(e);
        ecs.Add(e, BenchVelocity{ { 1.0f, 0.0f, 0.0f } });
        if (i == count - 1)
            ecs.Add<BenchTarget>(e);
        handles.push_back(e);
    }

    Report("move every entity", Measure([&]
                                    {
            for (auto [entity, transform, velocity] : ecs.Query<BenchTransform, const BenchVelocity>())
                transform.position += velocity.value * 0.001f; }, 100));
    Report("find one by component", Measure([&]
                                        {
            for (auto [entity, transform] : ecs.Query<const BenchTransform>(With<BenchTarget>{}))
                g_sink = g_sink + transform.position.x; }, 100));
    Report("1000 lookups by handle", Measure([&]
                                         {
            for (int i = 0; i < 1000; ++i)
                g_sink = g_sink + ecs.Get<const BenchTransform>(handles[static_cast<size_t>(i * 7919 % count)])->position.x; }));

    GameContext game;
    Scene scene;
    EntityWorld entities;
    game.scene = &scene;
    game.entities = &entities;
    entities.SetGameContext(&game);
    EntitySpawnDesc light;
    light.className = "LightEntity";
    for (int i = 0; i < count; ++i)
        entities.Spawn(light);
    entities.StartPending();
    const auto frame = [&]
    {
        entities.RunPhase(SystemPhase::Touch, 0.001f);
        entities.RunPhase(SystemPhase::RenderSync, 0.001f);
    };
    Report("frame, lights only", Measure(frame));
    EntitySpawnDesc trigger;
    trigger.className = "TriggerEntity";
    for (int i = 0; i < 50; ++i)
        entities.Spawn(trigger);
    entities.StartPending();
    Report("frame, plus 50 triggers", Measure(frame));
    return 0;
}
