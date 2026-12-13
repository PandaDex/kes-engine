#include "entity_manager.h"
#include <algorithm>
#include <typeinfo>
#include "profiler.h"

EntityManager::~EntityManager()
{
    DestroyAll();
}

void EntityManager::StartPending()
{
    KES_ZONE_FN(WORLD);
    // Start() may create entities; the list is swapped out first because CreateEntity appends to it.
    for (int guard = 0; !pendingStart.empty() && guard < 64; ++guard)
    {
        std::vector<Entity*> starting;
        starting.swap(pendingStart);
        for (Entity* entity : starting)
        {
            if (entity && !entity->IsPendingDestroy())
            {
                KES_ZONE(ENTITIES, "Entity::Start");
                KES_ZONE_TEXTF(ENTITIES, "%s", typeid(*entity).name());
                entity->Start();
            }
        }
    }
}

// Indexed with the count taken up front: Update may append to (and reallocate) `entities`.
void EntityManager::Update(float dt)
{
    KES_ZONE_FN(WORLD);
    updating = true;
    StartPending();

    const size_t count = entities.size();
    for (size_t i = 0; i < count; ++i)
    {
        Entity* entity = entities[i].get();
        if (!entity->IsPendingDestroy())
        {
            KES_ZONE(ENTITIES, "Entity::Update");
            KES_ZONE_TEXTF(ENTITIES, "%s", typeid(*entity).name());
            entity->Update(dt);
        }
    }
    updating = false;
}

void EntityManager::FixedUpdate(float fixedDt)
{
    KES_ZONE_FN(WORLD);
    updating = true;
    StartPending();

    const size_t count = entities.size();
    for (size_t i = 0; i < count; ++i)
    {
        Entity* entity = entities[i].get();
        if (!entity->IsPendingDestroy())
        {
            KES_ZONE(ENTITIES, "Entity::FixedUpdate");
            KES_ZONE_TEXTF(ENTITIES, "%s", typeid(*entity).name());
            entity->FixedUpdate(fixedDt);
            entity->RunBuiltinPhysics(fixedDt);
        }
    }
    updating = false;
}

void EntityManager::DestroyPending()
{
    KES_ZONE_FN(WORLD);
    updating = true;
    // OnDestroy may destroy or create others: indexed, repeated until a pass finds nothing new.
    for (bool ran = true; ran;)
    {
        ran = false;
        for (size_t i = 0; i < entities.size(); ++i)
        {
            Entity* entity = entities[i].get();
            if (entity->IsPendingDestroy() && !entity->destroyRan)
            {
                entity->destroyRan = true;
                entity->RunDestroy();
                ran = true;
            }
        }
    }
    updating = false;

    // After OnDestroy, which may have marked entities that haven't started yet.
    pendingStart.erase(
        std::remove_if(
            pendingStart.begin(),
            pendingStart.end(),
            [](Entity* entity)
            {
                return entity == nullptr || entity->IsPendingDestroy();
            }),
        pendingStart.end());

    for (const std::unique_ptr<Entity>& entity : entities)
    {
        if (entity->IsPendingDestroy())
            byGuid.erase(entity->guid);
    }
    entities.erase(
        std::remove_if(
            entities.begin(),
            entities.end(),
            [](const std::unique_ptr<Entity>& entity)
            {
                return entity->IsPendingDestroy();
            }),
        entities.end());
}

bool EntityManager::SetEntityGuid(Entity& entity, const Guid& guid)
{
    if (!guid.IsValid())
        return false;
    const auto it = byGuid.find(guid);
    if (it != byGuid.end())
        return it->second == &entity;
    byGuid.erase(entity.guid);
    entity.guid = guid;
    byGuid[guid] = &entity;
    return true;
}

void EntityManager::DestroyAll()
{
    KES_ZONE_FN(WORLD);
    pendingStart.clear();

    for (size_t i = 0; i < entities.size(); ++i)
    {
        Entity* entity = entities[i].get();
        if (!entity->destroyRan)
        {
            entity->destroyRan = true;
            entity->RunDestroy();
        }
    }

    entities.clear();
    byGuid.clear();
    pendingStart.clear(); // entities created by OnDestroy are dropped too
    // Ids are never reset, so an id kept across a map change can't name a different entity.
}
