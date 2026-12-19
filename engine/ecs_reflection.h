#pragma once
#include <algorithm>
#include <cmath>
#include <concepts>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include "ecs_world.h"
#include "reflection.h"
#include "text_parse_utils.h"

struct GameContext;

using EntityKeyValues = std::vector<std::pair<std::string, std::string>>;

struct EntityContext
{
    EcsWorld& world;
    GameContext* game = nullptr;
    EntityHandle self;

    template<EcsComponent T>
    T* Get() const
    {
        return world.Get<T>(self);
    }
};

struct EntityInput
{
    EcsWorld& world;
    GameContext* game = nullptr;
    EntityHandle self;
    EntityHandle caller;
    EntityHandle activator;
    std::string_view value;

    template<EcsComponent T>
    T* Get() const
    {
        return world.Get<T>(self);
    }
    EntityContext Context() const { return { world, game, self }; }
};

struct ComponentKey
{
    std::string_view name;
    bool (*apply)(void* component, const std::string& value) = nullptr;
};

struct ComponentInput
{
    std::string_view name;
    std::string_view type;
    void (*handle)(void* component, const EntityInput& input) = nullptr;
};

struct ComponentPort
{
    std::string_view name;
    std::string_view type;
};

struct ComponentType
{
    using Hook = void (*)(void* component, const EntityContext& context);

    ComponentId id = 0;
    std::string_view name;
    std::vector<ComponentKey> keys;
    std::vector<ComponentInput> inputs;
    std::vector<ComponentPort> outputs;
    // Applies the keys to a fresh component before adding it, so OnAdd hooks see the map's values.
    bool (*spawn)(EcsWorld& world, EntityHandle entity, const ComponentType& type, const EntityKeyValues& keys, std::vector<bool>& used) = nullptr;
    void* (*get)(EcsWorld& world, EntityHandle entity) = nullptr;
    bool (*applyOther)(void* component, std::string_view key, const std::string& value) = nullptr;
    Hook onSpawn = nullptr;
    Hook onTeleport = nullptr;
    Hook onKeysChanged = nullptr;
    // *game is read when the hook runs, not when it is installed.
    void (*installDestroyHook)(EcsWorld& world, GameContext* const* game) = nullptr;

    bool HasKey(std::string_view key) const;
    bool ApplyKey(void* component, std::string_view key, const std::string& value) const;

    template<EcsComponent T>
    static ComponentType Of()
    {
        ComponentType type;
        type.id = T::ComponentTypeId;
        type.name = T::ComponentName;
        type.spawn = [](EcsWorld& world, EntityHandle entity, const ComponentType& self, const EntityKeyValues& keys, std::vector<bool>& used)
        {
            T value{};
            for (size_t i = 0; i < keys.size(); ++i)
            {
                if (self.ApplyKey(&value, keys[i].first, keys[i].second))
                    used[i] = true;
            }
            return world.Add(entity, std::move(value)) != nullptr;
        };
        type.get = [](EcsWorld& world, EntityHandle entity) -> void*
        { return world.Get<T>(entity); };
        if constexpr (requires(T& c, std::string_view key, const std::string& value) {
                          { c.ApplyOtherKey(key, value) } -> std::convertible_to<bool>;
                      })
            type.applyOther = [](void* c, std::string_view key, const std::string& value)
            { return static_cast<T*>(c)->ApplyOtherKey(key, value); };
        if constexpr (requires(T& c, const EntityContext& context) { c.OnSpawn(context); })
            type.onSpawn = [](void* c, const EntityContext& context)
            { static_cast<T*>(c)->OnSpawn(context); };
        if constexpr (requires(T& c, const EntityContext& context) { c.OnTeleport(context); })
            type.onTeleport = [](void* c, const EntityContext& context)
            { static_cast<T*>(c)->OnTeleport(context); };
        if constexpr (requires(T& c, const EntityContext& context) { c.OnKeysChanged(context); })
            type.onKeysChanged = [](void* c, const EntityContext& context)
            { static_cast<T*>(c)->OnKeysChanged(context); };
        if constexpr (requires(T& c, const EntityContext& context) { c.OnDestroy(context); })
        {
            type.installDestroyHook = [](EcsWorld& world, GameContext* const* game)
            {
                world.OnRemove<T>([game](EcsWorld& ecs, EntityHandle entity, T& c)
                    { c.OnDestroy(EntityContext{ ecs, *game, entity }); });
            };
        }
        return type;
    }
};

namespace entitykeys
{
    inline constexpr double kNoMin = (std::numeric_limits<double>::lowest)();
    inline constexpr double kNoMax = (std::numeric_limits<double>::max)();

    template<std::floating_point T>
    bool ApplyFloat(T& out, const std::string& value, double min, double max)
    {
        double parsed = 0.0;
        if constexpr (std::is_same_v<T, float>)
            parsed = textparse::ParseFloat(value, out);
        else
            parsed = textparse::ParseDouble(value, static_cast<double>(out));
        out = static_cast<T>(std::clamp(parsed, min, max));
        return true;
    }

    inline long long IntBound(double bound)
    {
        if (!(bound > -9223372036854775808.0))
            return (std::numeric_limits<long long>::min)();
        if (bound >= 9223372036854775808.0)
            return (std::numeric_limits<long long>::max)();
        return static_cast<long long>(bound);
    }

    // Never through a double: 64-bit values above 2^53 would round.
    template<std::integral T>
    bool ApplyInt(T& out, const std::string& value, double min, double max)
    {
        long long parsed = 0;
        if (!textparse::TryParseInt(value, parsed))
            return true;
        long long low = IntBound(std::ceil(min));
        long long high = IntBound(std::floor(max));
        if constexpr (std::is_signed_v<T>)
            low = (std::max)(low, static_cast<long long>((std::numeric_limits<T>::lowest)()));
        else
            low = (std::max)(low, 0ll);
        if constexpr (sizeof(T) < sizeof(long long))
            high = (std::min)(high, static_cast<long long>((std::numeric_limits<T>::max)()));
        out = static_cast<T>((std::min)((std::max)(parsed, low), high));
        return true;
    }

    inline bool ApplyBool(bool& out, const std::string& value)
    {
        out = textparse::ParseBool(value, out);
        return true;
    }

    inline bool ApplyString(std::string& out, const std::string& value)
    {
        out = textparse::ParseString(value);
        return true;
    }

    inline bool ApplyVector(Vector3& out, const std::string& value)
    {
        out = textparse::ParseVector3(value, out);
        return true;
    }

    // An unknown value keeps the old one but still counts as used: the key belongs here.
    template<class E>
    bool ApplyEnum(E& out, const std::string& value, std::initializer_list<std::pair<std::string_view, E>> values)
    {
        const std::string cleaned = textparse::ParseString(value);
        for (const auto& [text, enumerator] : values)
        {
            if (text == cleaned)
            {
                out = enumerator;
                break;
            }
        }
        return true;
    }
}

struct EntityClass
{
    std::string name;
    bool solid = false;
    std::vector<std::string> components;
    EntityKeyValues defaults;
};

class EntityClassRegistry
{
public:
    template<EcsComponent T>
    ComponentType& AddComponent()
    {
        return AddComponentType(ComponentType::Of<T>());
    }
    ComponentType& AddComponentType(ComponentType type);
    void AddClass(EntityClass entityClass);
    void AddOptionalComponent(std::string_view name);
    void Clear();

    const ComponentType* FindComponent(std::string_view name) const;
    const ComponentType* FindComponent(ComponentId id) const;
    const EntityClass* FindClass(std::string_view name) const;
    size_t GetClassCount() const { return classes.size(); }
    size_t GetComponentCount() const { return components.size(); }
    const ComponentType& GetComponent(size_t index) const { return *components[index]; }

    bool Spawn(EcsWorld& world, EntityHandle entity, std::string_view className, const EntityKeyValues& keys,
        std::vector<std::string>* unusedKeys = nullptr) const;
    EntityHandle Spawn(EcsWorld& world, std::string_view className, const EntityKeyValues& keys,
        std::vector<std::string>* unusedKeys = nullptr) const;
    bool ApplyKey(EcsWorld& world, EntityHandle entity, std::string_view key, const std::string& value) const;

    int SendInput(std::string_view input, const EntityInput& call) const;
    bool HasInput(EcsWorld& world, EntityHandle entity, std::string_view input) const;
    bool HasOutput(EcsWorld& world, EntityHandle entity, std::string_view output) const;

private:
    std::vector<std::unique_ptr<ComponentType>> components;
    std::vector<EntityClass> classes;
    std::vector<std::string> optionalComponents;
};

using EntityTypeRegistration = void (*)(EntityClassRegistry& registry);

void RegisterEngineEntityTypes(EntityClassRegistry& registry);
// Games' generated code calls this before main().
void AddEntityTypeRegistration(EntityTypeRegistration registration);
void RegisterEntityTypes(EntityClassRegistry& registry);
