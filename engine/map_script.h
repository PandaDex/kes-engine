#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "ecs_component.h"
#include "guid.h"

struct GameContext;

struct MapScriptLink
{
    std::string output;
    Guid target;
    std::string input;
    std::string parameter;
    float delay = 0.0f;
    bool once = false;
};

class MapScriptSystem
{
public:
    void SetGameContext(GameContext* ctx) { game = ctx; }
    void Clear();

    void AddLink(const Guid& source, MapScriptLink link);
    size_t GetLinkCount() const;
    const std::vector<MapScriptLink>* GetLinks(const Guid& source) const;

    void FireOutput(EntityHandle source, std::string_view output, EntityHandle activator = {}, std::string_view value = {});
    bool SendInput(EntityHandle target, std::string_view input, EntityHandle caller = {}, EntityHandle activator = {},
        std::string_view value = {});

    void Update(float dt);
    size_t GetPendingEventCount() const { return pending.size(); }
    bool IsDispatching() const { return dispatching; }
    double GetTime() const { return time; }

private:
    struct Event
    {
        double dueTime = 0.0;
        uint64_t order = 0;
        Guid target;
        Guid caller;
        Guid activator;
        std::string input;
        std::string value;
    };

    EntityHandle Find(const Guid& guid) const;

    GameContext* game = nullptr;
    std::unordered_map<Guid, std::vector<MapScriptLink>, GuidHash> links;
    std::vector<Event> pending;
    double time = 0.0;
    uint64_t nextOrder = 0;
    uint64_t generation = 0;
    bool dispatching = false;
};
