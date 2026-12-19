#include "ecs_world.h"
#include <algorithm>
#include <cstdlib>
#include "logger.h"
#include "profiler.h"

bool SystemAccess::CanRead(ComponentId id) const
{
    return std::find(reads.begin(), reads.end(), id) != reads.end() || CanWrite(id);
}

bool SystemAccess::CanWrite(ComponentId id) const
{
    return std::find(writes.begin(), writes.end(), id) != writes.end();
}

EcsWorld::~EcsWorld()
{
    DestroyAll();
}

EntityHandle EcsWorld::Create()
{
    uint32_t index = 0;
    if (!freeIndices.empty())
    {
        index = freeIndices.back();
        freeIndices.pop_back();
    }
    else
    {
        index = static_cast<uint32_t>(records.size());
        records.emplace_back();
    }
    EntityRecord& record = records[index];
    record.exists = true;
    record.destroying = false;
    ++aliveCount;
    return { index, record.generation };
}

bool EcsWorld::Exists(EntityHandle entity) const
{
    return entity.IsValid() && entity.index < records.size() && records[entity.index].exists &&
        records[entity.index].generation == entity.generation;
}

bool EcsWorld::IsAlive(EntityHandle entity) const
{
    return Exists(entity) && !records[entity.index].destroying;
}

void EcsWorld::Destroy(EntityHandle entity)
{
    if (!IsAlive(entity))
        return;
    records[entity.index].destroying = true;
    --aliveCount;
    for (const std::unique_ptr<ComponentPoolBase>& pool : pools)
        pool->Hide(entity.index);
    pendingDestroys.push_back(entity);
}

bool EcsWorld::QueueRemove(ComponentPoolBase* pool, EntityHandle entity)
{
    if (!pool || !pool->Has(entity.index))
        return false;
    pool->Hide(entity.index);
    pendingRemoves.push_back({ pool, entity });
    return true;
}

void EcsWorld::Flush()
{
    if (activeSystem)
    {
        EngineLogf("ECS: system %s called Flush; ignored.", activeSystem);
        return;
    }
    if (flushing || hookDepth > 0)
        return;
    Drain(SIZE_MAX);
}

bool EcsWorld::Drain(size_t maxRounds)
{
    KES_ZONE_FN(ENTITIES);
    flushing = true;
    std::vector<PendingRemove> removes;
    std::vector<EntityHandle> destroys;
    try
    {
        // Every hook of a round runs before anything is erased, so hooks can still read dying siblings.
        for (size_t round = 0; round < maxRounds && (!pendingRemoves.empty() || !pendingDestroys.empty()); ++round)
        {
            removes.swap(pendingRemoves);
            destroys.swap(pendingDestroys);

            for (const PendingRemove& remove : removes)
            {
                // Added again in the meantime: the slot is in use.
                if (Exists(remove.entity) && !remove.pool->Has(remove.entity.index))
                    remove.pool->Release(*this, remove.entity);
            }
            for (const EntityHandle entity : destroys)
            {
                for (size_t i = 0; i < pools.size(); ++i)
                    pools[i]->Release(*this, entity);
            }

            for (const PendingRemove& remove : removes)
            {
                if (Exists(remove.entity) && remove.pool->IsReleased(remove.entity.index))
                    remove.pool->Erase(remove.entity.index);
            }
            for (const EntityHandle entity : destroys)
            {
                for (const std::unique_ptr<ComponentPoolBase>& pool : pools)
                    pool->Erase(entity.index);
                FreeEntity(entity.index);
            }
            removes.clear();
            destroys.clear();
        }
    }
    catch (...)
    {
        // Only hooks throw, so nothing of the batch is erased yet. Released slots skip their hooks next time.
        pendingRemoves.insert(pendingRemoves.begin(), removes.begin(), removes.end());
        pendingDestroys.insert(pendingDestroys.begin(), destroys.begin(), destroys.end());
        flushing = false;
        throw;
    }
    flushing = false;
    return pendingRemoves.empty() && pendingDestroys.empty();
}

void EcsWorld::Suspend(EntityHandle entity)
{
    if (!IsAlive(entity))
        return;
    if (entity.index >= suspended.size())
        suspended.resize(static_cast<size_t>(entity.index) + 1, 0);
    suspended[entity.index] = 1;
}

void EcsWorld::Resume(EntityHandle entity)
{
    if (Exists(entity) && entity.index < suspended.size())
        suspended[entity.index] = 0;
}

bool EcsWorld::IsSuspended(EntityHandle entity) const
{
    return Exists(entity) && entity.index < suspended.size() && suspended[entity.index] != 0;
}

void EcsWorld::FreeEntity(uint32_t index)
{
    if (index < suspended.size())
        suspended[index] = 0;
    EntityRecord& record = records[index];
    record.exists = false;
    record.destroying = false;
    // An index whose generations ran out is never used again.
    if (record.generation != UINT32_MAX)
    {
        ++record.generation;
        freeIndices.push_back(index);
    }
}

bool EcsWorld::DestroyAll()
{
    if (activeSystem || flushing || hookDepth > 0)
    {
        EngineLogf("ECS: DestroyAll called from %s; ignored.", activeSystem ? activeSystem : "a component hook");
        return false;
    }
    KES_ZONE_FN(ENTITIES);
    // One batch of hooks per round, so a hook that keeps creating and destroying entities can't stall teardown.
    constexpr int kMaxRounds = 64;
    for (int round = 0;; ++round)
    {
        for (uint32_t index = 0; index < records.size(); ++index)
        {
            if (records[index].exists)
                Destroy({ index, records[index].generation });
        }
        if (pendingDestroys.empty() && pendingRemoves.empty())
            return true;
        if (round == kMaxRounds)
            break;
        Drain(1);
    }

    EngineLogf("ECS: remove hooks keep creating entities; dropped %zu without running their hooks.", aliveCount);
    for (const std::unique_ptr<ComponentPoolBase>& pool : pools)
        pool->Clear();
    for (uint32_t index = 0; index < records.size(); ++index)
    {
        if (records[index].exists)
            FreeEntity(index);
    }
    pendingDestroys.clear();
    pendingRemoves.clear();
    aliveCount = 0;
    return true;
}

ComponentPoolBase* EcsWorld::FindPool(ComponentId id) const
{
    if (poolTable.empty())
        return nullptr;
    const size_t mask = poolTable.size() - 1;
    for (size_t i = static_cast<size_t>(id) & mask; poolTable[i].pool; i = (i + 1) & mask)
    {
        if (poolTable[i].id == id)
            return poolTable[i].pool;
    }
    return nullptr;
}

ComponentPoolBase* EcsWorld::InsertPool(std::unique_ptr<ComponentPoolBase> pool)
{
    ComponentPoolBase* added = pool.get();
    pools.push_back(std::move(pool));

    size_t size = std::max<size_t>(poolTable.size(), 64);
    while (pools.size() * 2 > size)
        size *= 2;
    poolTable.assign(size, {});
    for (const std::unique_ptr<ComponentPoolBase>& entry : pools)
    {
        size_t i = static_cast<size_t>(entry->GetId()) & (size - 1);
        while (poolTable[i].pool)
            i = (i + 1) & (size - 1);
        poolTable[i] = { entry->GetId(), entry.get() };
    }
    return added;
}

void EcsWorld::ReportTypeConflict(const ComponentPoolBase& pool, std::string_view name, const std::type_info& type) const
{
    EngineLogf("ECS: components %s and %s share the name \"%.*s\". Rename one of them.",
        pool.GetType().name(), type.name(), static_cast<int>(name.size()), name.data());
    std::abort();
}

void EcsWorld::LogReplacedInRemoveHook(std::string_view name) const
{
    EngineLogf("ECS: %.*s added while its remove hooks run; ignored.", static_cast<int>(name.size()), name.data());
}

void EcsWorld::VerifyAccess(ComponentId id, std::string_view name, bool write) const
{
    if (write ? activeAccess->CanWrite(id) : activeAccess->CanRead(id))
        return;
    if (accessViolations++ < 32)
        EngineLogf("ECS: system %s %s %.*s without declaring it.", activeSystem ? activeSystem : "?",
            write ? "writes" : "reads", static_cast<int>(name.size()), name.data());
}
