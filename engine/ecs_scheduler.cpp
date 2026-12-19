#include "ecs_scheduler.h"
#include <algorithm>
#include "logger.h"
#include "profiler.h"

bool SystemScheduler::Add(SystemDesc system)
{
    if (running || system.name.empty() || !system.run || system.phase >= SystemPhase::Count)
    {
        EngineLogf("ECS: system \"%s\" not added%s.", system.name.c_str(), running ? " while systems run" : ": it needs a name, a phase and a function");
        return false;
    }
    dirty = true;
    const auto existing = std::find_if(systems.begin(), systems.end(), [&](const SystemDesc& s)
        { return s.name == system.name; });
    if (existing != systems.end())
        *existing = std::move(system);
    else
        systems.push_back(std::move(system));
    return true;
}

bool SystemScheduler::Remove(std::string_view name)
{
    if (running)
        return false;
    dirty = true;
    return std::erase_if(systems, [&](const SystemDesc& s)
               { return s.name == name; }) > 0;
}

bool SystemScheduler::Has(std::string_view name) const
{
    return std::any_of(systems.begin(), systems.end(), [&](const SystemDesc& s)
        { return s.name == name; });
}

void SystemScheduler::RunPhase(SystemPhase phase, EcsWorld& world, const SystemContext& context)
{
    if (running || phase >= SystemPhase::Count)
        return;
    if (dirty)
        Sort();
    // Put back on the way out, also when a system throws or this runs inside another scheduler's system.
    struct Restore
    {
        bool& running;
        EcsWorld& world;
        const char* system = world.activeSystem;
        const SystemAccess* access = world.activeAccess;
        ~Restore()
        {
            running = false;
            world.activeSystem = system;
            world.activeAccess = access;
        }
    } restore{ running, world };
    running = true;
    for (const size_t index : order[static_cast<size_t>(phase)])
    {
        const SystemDesc& system = systems[index];
        KES_ZONE(ENTITIES, "System");
        KES_ZONE_TEXTF(ENTITIES, "%s", system.name.c_str());
        world.activeSystem = system.name.c_str();
        world.activeAccess = system.access ? &*system.access : nullptr;
        system.run(world, context);
    }
}

std::vector<std::string> SystemScheduler::GetOrder(SystemPhase phase)
{
    if (phase >= SystemPhase::Count)
        return {};
    if (dirty)
        Sort();
    std::vector<std::string> names;
    for (const size_t index : order[static_cast<size_t>(phase)])
        names.push_back(systems[index].name);
    return names;
}

void SystemScheduler::Sort()
{
    dirty = false;
    for (size_t phase = 0; phase < order.size(); ++phase)
    {
        std::vector<size_t> left;
        for (size_t i = 0; i < systems.size(); ++i)
        {
            if (static_cast<size_t>(systems[i].phase) == phase)
                left.push_back(i);
        }

        for (const size_t i : left)
        {
            for (const std::vector<std::string>* names : { &systems[i].after, &systems[i].before })
            {
                for (const std::string& name : *names)
                {
                    if (std::none_of(left.begin(), left.end(), [&](size_t other)
                            { return systems[other].name == name; }))
                        EngineLogf("ECS: system %s is ordered against %s, which is not in its phase.", systems[i].name.c_str(), name.c_str());
                }
            }
        }

        auto mustFollow = [&](size_t system, size_t other)
        {
            const std::vector<std::string>& after = systems[system].after;
            const std::vector<std::string>& before = systems[other].before;
            return std::find(after.begin(), after.end(), systems[other].name) != after.end() ||
                std::find(before.begin(), before.end(), systems[system].name) != before.end();
        };

        std::vector<size_t>& sorted = order[phase];
        sorted.clear();
        while (!left.empty())
        {
            auto next = std::find_if(left.begin(), left.end(), [&](size_t candidate)
                { return std::none_of(left.begin(), left.end(), [&](size_t other)
                      { return other != candidate && mustFollow(candidate, other); }); });
            if (next == left.end())
            {
                EngineLogf("ECS: the order of system %s is circular; using registration order.", systems[left.front()].name.c_str());
                next = left.begin();
            }
            sorted.push_back(*next);
            left.erase(next);
        }
    }
}
