#include "ecs_reflection.h"
#include <algorithm>
#include "logger.h"

namespace
{
    std::vector<EntityTypeRegistration>& Registrations()
    {
        static std::vector<EntityTypeRegistration> registrations;
        return registrations;
    }
}

void AddEntityTypeRegistration(EntityTypeRegistration registration)
{
    std::vector<EntityTypeRegistration>& list = Registrations();
    if (registration && std::find(list.begin(), list.end(), registration) == list.end())
        list.push_back(registration);
}

void RegisterEntityTypes(EntityClassRegistry& registry)
{
    RegisterEngineEntityTypes(registry);
    for (const EntityTypeRegistration registration : Registrations())
        registration(registry);
}

bool ComponentType::HasKey(std::string_view key) const
{
    return std::any_of(keys.begin(), keys.end(), [&](const ComponentKey& k)
        { return k.name == key; });
}

bool ComponentType::ApplyKey(void* component, std::string_view key, const std::string& value) const
{
    for (const ComponentKey& k : keys)
    {
        if (k.name == key)
            return k.apply(component, value);
    }
    return applyOther && applyOther(component, key, value);
}

ComponentType& EntityClassRegistry::AddComponentType(ComponentType type)
{
    for (std::unique_ptr<ComponentType>& existing : components)
    {
        if (existing->id == type.id || existing->name == type.name)
        {
            *existing = std::move(type);
            return *existing;
        }
    }
    components.push_back(std::make_unique<ComponentType>(std::move(type)));
    return *components.back();
}

void EntityClassRegistry::AddClass(EntityClass entityClass)
{
    for (EntityClass& existing : classes)
    {
        if (existing.name == entityClass.name)
        {
            existing = std::move(entityClass);
            return;
        }
    }
    classes.push_back(std::move(entityClass));
}

void EntityClassRegistry::AddOptionalComponent(std::string_view name)
{
    if (std::find(optionalComponents.begin(), optionalComponents.end(), name) == optionalComponents.end())
        optionalComponents.emplace_back(name);
}

void EntityClassRegistry::Clear()
{
    components.clear();
    classes.clear();
    optionalComponents.clear();
}

const ComponentType* EntityClassRegistry::FindComponent(std::string_view name) const
{
    for (const std::unique_ptr<ComponentType>& type : components)
    {
        if (type->name == name)
            return type.get();
    }
    return nullptr;
}

const ComponentType* EntityClassRegistry::FindComponent(ComponentId id) const
{
    for (const std::unique_ptr<ComponentType>& type : components)
    {
        if (type->id == id)
            return type.get();
    }
    return nullptr;
}

const EntityClass* EntityClassRegistry::FindClass(std::string_view name) const
{
    for (const EntityClass& entityClass : classes)
    {
        if (entityClass.name == name)
            return &entityClass;
    }
    return nullptr;
}

bool EntityClassRegistry::Spawn(EcsWorld& world, EntityHandle entity, std::string_view className, const EntityKeyValues& keys,
    std::vector<std::string>* unusedKeys) const
{
    const EntityClass* entityClass = FindClass(className);
    if (!entityClass || !world.IsAlive(entity))
        return false;

    // Checked before anything is added, so a misspelled class adds nothing and the caller can fall back.
    std::vector<const ComponentType*> required;
    for (const std::string& name : entityClass->components)
    {
        const ComponentType* type = FindComponent(name);
        if (!type)
        {
            EngineLogf("ECS: class %s uses component %s, which is not registered; not spawned.", entityClass->name.c_str(), name.c_str());
            return false;
        }
        required.push_back(type);
    }

    EntityKeyValues all = entityClass->defaults;
    all.insert(all.end(), keys.begin(), keys.end());
    std::vector<bool> used(all.size(), false);

    bool complete = true;
    for (const ComponentType* type : required)
        complete = type->spawn(world, entity, *type, all, used) && complete;
    for (const std::string& name : optionalComponents)
    {
        const ComponentType* type = FindComponent(name);
        if (!type || std::find(entityClass->components.begin(), entityClass->components.end(), name) != entityClass->components.end())
            continue;
        if (std::any_of(all.begin(), all.end(), [&](const auto& key)
                { return type->HasKey(key.first); }))
            complete = type->spawn(world, entity, *type, all, used) && complete;
    }
    if (!complete)
        return false;

    if (unusedKeys)
    {
        for (size_t i = entityClass->defaults.size(); i < all.size(); ++i)
        {
            if (!used[i])
                unusedKeys->push_back(all[i].first);
        }
    }
    return true;
}

EntityHandle EntityClassRegistry::Spawn(EcsWorld& world, std::string_view className, const EntityKeyValues& keys,
    std::vector<std::string>* unusedKeys) const
{
    if (!FindClass(className))
        return {};
    const EntityHandle entity = world.Create();
    if (!Spawn(world, entity, className, keys, unusedKeys))
    {
        world.Destroy(entity);
        return {};
    }
    return entity;
}

bool EntityClassRegistry::ApplyKey(EcsWorld& world, EntityHandle entity, std::string_view key, const std::string& value) const
{
    bool applied = false;
    for (const std::unique_ptr<ComponentType>& type : components)
    {
        if (!type->HasKey(key) && !type->applyOther)
            continue;
        if (void* component = type->get(world, entity))
            applied = type->ApplyKey(component, key, value) || applied;
    }
    // Like Spawn: the first key of a missing optional component adds it, with the key already applied.
    for (const std::string& name : optionalComponents)
    {
        const ComponentType* type = FindComponent(name);
        if (!type || !type->HasKey(key) || type->get(world, entity))
            continue;
        std::vector<bool> used(1, false);
        applied = type->spawn(world, entity, *type, { { std::string(key), value } }, used) || applied;
    }
    return applied;
}

int EntityClassRegistry::SendInput(std::string_view input, const EntityInput& call) const
{
    int handled = 0;
    for (const std::unique_ptr<ComponentType>& type : components)
    {
        for (const ComponentInput& candidate : type->inputs)
        {
            if (candidate.name != input)
                continue;
            // Looked up again for each component: an earlier handler may have added or removed some.
            if (void* component = type->get(call.world, call.self))
            {
                candidate.handle(component, call);
                ++handled;
            }
            break;
        }
    }
    return handled;
}

bool EntityClassRegistry::HasInput(EcsWorld& world, EntityHandle entity, std::string_view input) const
{
    for (const std::unique_ptr<ComponentType>& type : components)
    {
        for (const ComponentInput& candidate : type->inputs)
        {
            if (candidate.name == input && type->get(world, entity))
                return true;
        }
    }
    return false;
}

bool EntityClassRegistry::HasOutput(EcsWorld& world, EntityHandle entity, std::string_view output) const
{
    for (const std::unique_ptr<ComponentType>& type : components)
    {
        for (const ComponentPort& candidate : type->outputs)
        {
            if (candidate.name == output && type->get(world, entity))
                return true;
        }
    }
    return false;
}
