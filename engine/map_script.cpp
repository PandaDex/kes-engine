#include "map_script.h"
#include <algorithm>
#include "entity_world.h"
#include "game_context.h"
#include "logger.h"
#include "profiler.h"

void MapScriptSystem::Clear()
{
    links.clear();
    pending.clear();
    time = 0.0;
    nextOrder = 0;
    ++generation;
}

void MapScriptSystem::AddLink(const Guid& source, MapScriptLink link)
{
    if (!source.IsValid() || !link.target.IsValid() || link.output.empty() || link.input.empty())
        return;
    link.delay = std::max(link.delay, 0.0f);
    links[source].push_back(std::move(link));
}

size_t MapScriptSystem::GetLinkCount() const
{
    size_t count = 0;
    for (const auto& [source, list] : links)
        count += list.size();
    return count;
}

const std::vector<MapScriptLink>* MapScriptSystem::GetLinks(const Guid& source) const
{
    const auto it = links.find(source);
    return it == links.end() ? nullptr : &it->second;
}

void MapScriptSystem::FireOutput(EntityHandle source, std::string_view output, EntityHandle activator, std::string_view value)
{
    EntityWorld* entities = game ? game->entities : nullptr;
    if (!entities)
        return;
    const Guid sourceGuid = entities->GetGuidEvenIfDying(source);
    const auto it = links.find(sourceGuid);
    if (it == links.end())
        return;

    std::vector<MapScriptLink>& list = it->second;
    for (MapScriptLink& link : list)
    {
        if (link.output != output)
            continue;
        Event event;
        event.dueTime = time + link.delay;
        event.order = nextOrder++;
        event.target = link.target;
        event.caller = sourceGuid;
        event.activator = entities->GetGuid(activator);
        event.input = link.input;
        event.value = link.parameter.empty() ? std::string(value) : link.parameter;
        pending.push_back(std::move(event));
    }
    list.erase(std::remove_if(list.begin(), list.end(), [&](const MapScriptLink& link)
                   { return link.once && link.output == output; }),
        list.end());
}

bool MapScriptSystem::SendInput(EntityHandle target, std::string_view input, EntityHandle caller, EntityHandle activator,
    std::string_view value)
{
    EntityWorld* entities = game ? game->entities : nullptr;
    if (!entities || !entities->IsAlive(target))
        return false;
    if (input == "Kill")
    {
        entities->Destroy(target);
        return true;
    }
    const EntityInput call = { entities->GetEcs(), game, target, caller, activator, value };
    if (entities->GetClasses().SendInput(input, call) > 0)
        return true;
    EngineLogf("MapScript: %s (%s) does not handle input \"%.*s\".", entities->GetName(target),
        entities->GetGuid(target).ToString().c_str(), static_cast<int>(input.size()), input.data());
    return false;
}

void MapScriptSystem::Update(float dt)
{
    KES_ZONE_FN(WORLD);
    time += dt;
    if (pending.empty())
        return;

    std::vector<Event> due;
    auto split = std::stable_partition(pending.begin(), pending.end(), [&](const Event& e)
        { return e.dueTime > time; });
    due.assign(std::make_move_iterator(split), std::make_move_iterator(pending.end()));
    pending.erase(split, pending.end());
    std::sort(due.begin(), due.end(), [](const Event& a, const Event& b)
        { return a.dueTime != b.dueTime ? a.dueTime < b.dueTime : a.order < b.order; });

    const uint64_t startGeneration = generation;
    dispatching = true;
    for (const Event& event : due)
    {
        if (generation != startGeneration)
            break;
        const EntityHandle target = Find(event.target);
        if (!target.IsValid())
            continue;
        SendInput(target, event.input, Find(event.caller), Find(event.activator), event.value);
    }
    dispatching = false;
}

EntityHandle MapScriptSystem::Find(const Guid& guid) const
{
    if (!guid.IsValid() || !game || !game->entities)
        return {};
    return game->entities->FindByGuid(guid);
}
