#pragma once
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include "ecs_component.h"
#include "ecs_pool.h"
#include "ecs_query.h"

struct SystemAccess
{
    std::vector<ComponentId> reads;
    std::vector<ComponentId> writes;

    bool CanRead(ComponentId id) const;
    bool CanWrite(ComponentId id) const;
};

template<EcsComponent... Cs>
SystemAccess MakeSystemAccess()
{
    SystemAccess access;
    ((std::is_const_v<Cs> ? access.reads : access.writes).push_back(Cs::ComponentTypeId), ...);
    return access;
}

// Destroy and Remove hide at once and free in Flush, so references taken this frame stay valid.
class EcsWorld
{
public:
    EcsWorld() = default;
    ~EcsWorld();
    EcsWorld(const EcsWorld&) = delete;
    EcsWorld& operator=(const EcsWorld&) = delete;

    EntityHandle Create();
    void Destroy(EntityHandle entity);
    bool IsAlive(EntityHandle entity) const;
    size_t GetEntityCount() const { return aliveCount; }

    template<EcsComponent T>
    T* Add(EntityHandle entity, T value = {})
    {
        CheckAccess(T::ComponentTypeId, T::ComponentName, true);
        if (!IsAlive(entity))
            return nullptr;
        ComponentPool<T>& pool = GetOrCreatePool<T>();
        const HookScope scope(*this);
        T* component = pool.Set(*this, entity, std::move(value));
        if (!component)
        {
            LogReplacedInRemoveHook(T::ComponentName);
            return nullptr;
        }
        if (!IsAlive(entity)) // destroyed by the replaced component's remove hook
        {
            pool.Hide(entity.index);
            return nullptr;
        }
        pool.RunAddHooks(*this, entity, *component);
        return IsAlive(entity) && pool.Has(entity.index) ? component : nullptr;
    }

    template<EcsComponent T>
    bool Remove(EntityHandle entity)
    {
        CheckAccess(T::ComponentTypeId, T::ComponentName, true);
        return IsAlive(entity) && QueueRemove(FindPool<T>(), entity);
    }

    template<EcsComponent T>
    T* Get(EntityHandle entity)
    {
        CheckAccess(T::ComponentTypeId, T::ComponentName, !std::is_const_v<T>);
        ComponentPool<std::remove_const_t<T>>* pool = FindPool<T>();
        return pool && IsAlive(entity) && pool->Has(entity.index) ? &pool->Get(entity.index) : nullptr;
    }

    template<EcsComponent T>
    const T* Get(EntityHandle entity) const
    {
        return const_cast<EcsWorld*>(this)->Get<const T>(entity);
    }

    template<EcsComponent T>
    T* GetDying(EntityHandle entity)
    {
        ComponentPool<std::remove_const_t<T>>* pool = FindPool<T>();
        return pool && Exists(entity) && pool->Stores(entity.index) ? &pool->Get(entity.index) : nullptr;
    }

    template<EcsComponent T>
    bool Has(EntityHandle entity) const
    {
        const ComponentPoolBase* pool = FindPool<T>();
        return pool && IsAlive(entity) && pool->Has(entity.index);
    }

    template<EcsComponent... Cs>
    auto Query()
    {
        return MakeQuery<Cs...>(With<>{}, Without<>{});
    }
    template<EcsComponent... Cs, EcsComponent... Ws>
    auto Query(With<Ws...> with)
    {
        return MakeQuery<Cs...>(with, Without<>{});
    }
    template<EcsComponent... Cs, EcsComponent... Xs>
    auto Query(Without<Xs...> without)
    {
        return MakeQuery<Cs...>(With<>{}, without);
    }
    template<EcsComponent... Cs, EcsComponent... Ws, EcsComponent... Xs>
    auto Query(With<Ws...> with, Without<Xs...> without)
    {
        return MakeQuery<Cs...>(with, without);
    }

    template<EcsComponent... Cs>
    auto QueryAll()
    {
        return MakeQuery<Cs...>(With<>{}, Without<>{}, true);
    }

    // Queries skip a suspended entity; Get, Has and QueryAll still find it.
    void Suspend(EntityHandle entity);
    void Resume(EntityHandle entity);
    bool IsSuspended(EntityHandle entity) const;

    template<EcsComponent T>
    void OnAdd(typename ComponentPool<T>::Hook hook)
    {
        GetOrCreatePool<T>().AddAddHook(std::move(hook));
    }
    template<EcsComponent T>
    void OnRemove(typename ComponentPool<T>::Hook hook)
    {
        GetOrCreatePool<T>().AddRemoveHook(std::move(hook));
    }

    // Ignored inside a system or a component hook; DestroyAll then returns false.
    void Flush();
    bool DestroyAll();

    size_t GetAccessViolationCount() const { return accessViolations; }

private:
    friend class SystemScheduler;

    struct EntityRecord
    {
        uint32_t generation = 1;
        bool exists = false;
        bool destroying = false;
    };

    struct PendingRemove
    {
        ComponentPoolBase* pool = nullptr;
        EntityHandle entity;
    };

    struct PoolEntry
    {
        ComponentId id = 0;
        ComponentPoolBase* pool = nullptr;
    };

    // Component hooks hold references into the pools, so Flush and DestroyAll wait until they return.
    struct HookScope
    {
        EcsWorld& world;
        explicit HookScope(EcsWorld& owner)
            : world(owner)
        {
            ++world.hookDepth;
        }
        ~HookScope() { --world.hookDepth; }
        HookScope(const HookScope&) = delete;
        HookScope& operator=(const HookScope&) = delete;
    };

    template<EcsComponent... Cs, EcsComponent... Ws, EcsComponent... Xs>
    auto MakeQuery(With<Ws...>, Without<Xs...>, bool includeSuspended = false)
    {
        static_assert(sizeof...(Cs) + sizeof...(Ws) > 0, "A query needs a component to iterate");
        (CheckAccess(Cs::ComponentTypeId, Cs::ComponentName, !std::is_const_v<Cs>), ...);
        using Result = EcsQuery<sizeof...(Ws), sizeof...(Xs), Cs...>;
        // Excluded pools are created up front, so a component added while iterating still excludes its entity.
        return Result(typename Result::Pools{ FindPool<Cs>()... }, typename Result::WithPools{ FindPool<Ws>()... },
            typename Result::WithoutPools{ &GetOrCreatePool<std::remove_const_t<Xs>>()... },
            includeSuspended ? nullptr : &suspended);
    }

    template<EcsComponent T>
    ComponentPool<std::remove_const_t<T>>* FindPool() const
    {
        using Type = std::remove_const_t<T>;
        ComponentPoolBase* pool = FindPool(Type::ComponentTypeId);
        if (pool && !pool->IsType(typeid(Type)))
            ReportTypeConflict(*pool, Type::ComponentName, typeid(Type));
        return static_cast<ComponentPool<Type>*>(pool);
    }

    template<EcsComponent T>
    ComponentPool<T>& GetOrCreatePool()
    {
        if (ComponentPool<T>* pool = FindPool<T>())
            return *pool;
        return *static_cast<ComponentPool<T>*>(InsertPool(std::make_unique<ComponentPool<T>>()));
    }

    void CheckAccess(ComponentId id, std::string_view name, bool write) const
    {
#ifndef NDEBUG
        if (activeAccess)
            VerifyAccess(id, name, write);
#else
        (void)id;
        (void)name;
        (void)write;
#endif
    }

    bool Exists(EntityHandle entity) const;
    ComponentPoolBase* FindPool(ComponentId id) const;
    ComponentPoolBase* InsertPool(std::unique_ptr<ComponentPoolBase> pool);
    [[noreturn]] void ReportTypeConflict(const ComponentPoolBase& pool, std::string_view name, const std::type_info& type) const;
    void LogReplacedInRemoveHook(std::string_view name) const;
    bool QueueRemove(ComponentPoolBase* pool, EntityHandle entity);
    bool Drain(size_t maxRounds);
    void VerifyAccess(ComponentId id, std::string_view name, bool write) const;
    void FreeEntity(uint32_t index);

    std::vector<EntityRecord> records;
    std::vector<uint32_t> freeIndices;
    std::vector<std::unique_ptr<ComponentPoolBase>> pools;
    std::vector<PoolEntry> poolTable;
    std::vector<PendingRemove> pendingRemoves;
    std::vector<EntityHandle> pendingDestroys;
    std::vector<uint8_t> suspended;
    size_t aliveCount = 0;
    int hookDepth = 0;
    bool flushing = false;

    const char* activeSystem = nullptr;
    const SystemAccess* activeAccess = nullptr;
    mutable size_t accessViolations = 0;
};
