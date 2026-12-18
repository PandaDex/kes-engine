#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "ecs_world.h"

struct GameContext;

enum class SystemPhase : uint8_t
{
    // fixed step; physics runs between PrePhysics and PostPhysics
    Think,
    Movement,
    PrePhysics,
    PostPhysics,
    Touch,
    // frame; MapScript is delivered between Animation and Transforms
    Update,
    Animation,
    Transforms,
    RenderSync,
    AudioSync,
    Count
};

struct SystemContext
{
    GameContext* game = nullptr;
    float dt = 0.0f;
    uint64_t tick = 0;
};

using SystemFunction = std::function<void(EcsWorld&, const SystemContext&)>;

struct SystemDesc
{
    std::string name;
    SystemPhase phase = SystemPhase::Update;
    SystemFunction run;
    std::vector<std::string> after;
    std::vector<std::string> before;
    std::optional<SystemAccess> access;
};

class SystemScheduler
{
public:
    bool Add(SystemDesc system);
    bool Remove(std::string_view name);
    bool Has(std::string_view name) const;
    void RunPhase(SystemPhase phase, EcsWorld& world, const SystemContext& context);
    std::vector<std::string> GetOrder(SystemPhase phase);

private:
    void Sort();

    std::vector<SystemDesc> systems;
    std::array<std::vector<size_t>, static_cast<size_t>(SystemPhase::Count)> order;
    bool dirty = false;
    bool running = false;
};
