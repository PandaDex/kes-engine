#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "guid.h"

class Entity;
struct GameContext;

// Editor output -> input links. Implement IMapScriptable next to Entity; links target entities by GUID; ports should match the .dec.

struct MapScriptPort
{
    std::string name;
    std::string type = "void";
};

struct MapScriptPorts
{
    std::vector<MapScriptPort> inputs;
    std::vector<MapScriptPort> outputs;

    bool HasInput(std::string_view name) const;
    bool HasOutput(std::string_view name) const;
};

// Entities may be null: they can be gone by the time a delayed link arrives.
struct MapScriptCall
{
    Entity* caller = nullptr;
    Entity* activator = nullptr;
    std::string value;
};

class IMapScriptable
{
public:
    virtual ~IMapScriptable() = default;
    virtual const MapScriptPorts& GetMapScriptPorts() const = 0;
    // Return false for inputs the entity doesn't handle (logged as a warning).
    virtual bool AcceptInput(const std::string& input, const MapScriptCall& call) = 0;
};

struct MapScriptLink
{
    std::string output;
    Guid target;
    std::string input;
    std::string parameter; // "" = pass the output's value through
    float delay = 0.0f;
    bool once = false; // removed after it fires
};

// Outputs are delivered in Update(), never inside the code that fired them, so link loops can't hang a frame.
class MapScriptSystem
{
public:
    void SetGameContext(GameContext* ctx) { game = ctx; }
    void Clear();

    void AddLink(const Guid& source, MapScriptLink link);
    size_t GetLinkCount() const;
    const std::vector<MapScriptLink>* GetLinks(const Guid& source) const;

    void FireOutput(Entity& source, std::string_view output, Entity* activator = nullptr, std::string_view value = {});
    bool SendInput(Entity& target, const std::string& input, Entity* caller = nullptr,
        Entity* activator = nullptr, const std::string& value = {});

    void Update(float dt);
    size_t GetPendingEventCount() const { return pending.size(); }
    // World::LoadMap queues the load meanwhile.
    bool IsDispatching() const { return dispatching; }
    double GetTime() const { return time; }

private:
    struct Event
    {
        double dueTime = 0.0;
        uint64_t order = 0; // keeps events due at the same time in firing order
        Guid target;
        Guid caller;
        Guid activator;
        std::string input;
        std::string value;
    };

    Entity* Find(const Guid& guid) const;

    GameContext* game = nullptr;
    std::unordered_map<Guid, std::vector<MapScriptLink>, GuidHash> links;
    std::vector<Event> pending;
    double time = 0.0;
    uint64_t nextOrder = 0;
    uint64_t generation = 0; // bumped by Clear(), ends a delivery the level was cleared in
    bool dispatching = false;
};
