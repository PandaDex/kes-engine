#pragma once
#include <array>
#include <cstddef>
#include <iterator>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>
#include "ecs_pool.h"

template<EcsComponent... Cs>
struct With
{
};

template<EcsComponent... Cs>
struct Without
{
};

template<size_t WithCount, size_t WithoutCount, typename... Cs>
class EcsQuery
{
public:
    using Pools = std::tuple<ComponentPool<std::remove_const_t<Cs>>*...>;
    using WithPools = std::array<const ComponentPoolBase*, WithCount>;
    using WithoutPools = std::array<const ComponentPoolBase*, WithoutCount>;

    class Iterator
    {
    public:
        using value_type = std::tuple<EntityHandle, Cs&...>;
        using difference_type = std::ptrdiff_t;

        explicit Iterator(const EcsQuery* queryOwner)
            : query(queryOwner)
        {
            SkipMisses();
        }

        value_type operator*() const { return Read(std::index_sequence_for<Cs...>{}); }
        Iterator& operator++()
        {
            ++slot;
            SkipMisses();
            return *this;
        }
        bool operator==(std::default_sentinel_t) const { return slot >= query->count; }

    private:
        template<size_t... I>
        value_type Read(std::index_sequence<I...>) const
        {
            return { entity, std::get<I>(query->pools)->At(poolSlots[I])... };
        }

        template<size_t... I>
        bool Match(std::index_sequence<I...>)
        {
            return entity.IsValid() &&
                ((query->driverIndex == I ? (poolSlots[I] = slot, true) : std::get<I>(query->pools)->FindVisibleSlot(entity.index, poolSlots[I])) && ...) &&
                query->PassesFilters(entity.index);
        }

        void SkipMisses()
        {
            for (; slot < query->count; ++slot)
            {
                entity = query->driver->GetOwner(slot);
                if (Match(std::index_sequence_for<Cs...>{}))
                    return;
            }
        }

        const EcsQuery* query;
        uint32_t slot = 0;
        EntityHandle entity;
        std::array<uint32_t, sizeof...(Cs)> poolSlots = {};
    };

    EcsQuery(const Pools& componentPools, const WithPools& withPools, const WithoutPools& withoutPools,
        const std::vector<uint8_t>* suspendedFlags = nullptr)
        : pools(componentPools), with(withPools), without(withoutPools), suspended(suspendedFlags)
    {
        std::array<const ComponentPoolBase*, sizeof...(Cs) + WithCount> required = {};
        size_t filled = 0;
        std::apply([&](auto*... pool)
            { ((required[filled++] = pool), ...); }, pools);
        for (const ComponentPoolBase* pool : with)
            required[filled++] = pool;

        for (size_t i = 0; i < required.size(); ++i)
        {
            if (!required[i])
            {
                count = 0;
                return;
            }
            if (!driver || required[i]->GetSlotCount() < count)
            {
                driver = required[i];
                driverIndex = i;
                count = driver->GetSlotCount();
            }
        }
    }

    Iterator begin() const { return Iterator(this); }
    std::default_sentinel_t end() const { return {}; }

private:
    bool PassesFilters(uint32_t index) const
    {
        if (suspended && index < suspended->size() && (*suspended)[index] != 0)
            return false;
        for (const ComponentPoolBase* pool : with)
        {
            if (!pool->Has(index))
                return false;
        }
        for (const ComponentPoolBase* pool : without)
        {
            if (pool && pool->Has(index))
                return false;
        }
        return true;
    }

    Pools pools;
    WithPools with;
    WithoutPools without;
    const std::vector<uint8_t>* suspended;
    const ComponentPoolBase* driver = nullptr;
    size_t driverIndex = 0;
    uint32_t count = 0; // taken up front: components added while iterating are not visited
};
