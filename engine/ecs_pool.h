#pragma once
#include <algorithm>
#include <bit>
#include <cstddef>
#include <functional>
#include <memory>
#include <new>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>
#include "ecs_component.h"

class EcsWorld;

// Components sit in fixed pages and only move in Erase, so references last until the next flush.
class ComponentPoolBase
{
public:
    ComponentPoolBase(ComponentId componentId, std::string_view componentName, const std::type_info& componentType)
        : id(componentId), name(componentName), type(&componentType)
    {
    }
    virtual ~ComponentPoolBase() = default;
    ComponentPoolBase(const ComponentPoolBase&) = delete;
    ComponentPoolBase& operator=(const ComponentPoolBase&) = delete;

    ComponentId GetId() const { return id; }
    std::string_view GetName() const { return name; }
    const std::type_info& GetType() const { return *type; }

    bool Has(uint32_t index) const { return (Entry(index) & kHidden) == 0; }
    bool Stores(uint32_t index) const { return Entry(index) != kMissing; }
    uint32_t GetSlot(uint32_t index) const { return Entry(index) & kSlotMask; }
    bool FindVisibleSlot(uint32_t index, uint32_t& slot) const
    {
        const uint32_t entry = Entry(index);
        slot = entry & kSlotMask;
        return (entry & kHidden) == 0;
    }
    uint32_t GetSlotCount() const { return static_cast<uint32_t>(owners.size()); }
    EntityHandle GetOwner(uint32_t slot) const { return owners[slot]; }

    void Hide(uint32_t index)
    {
        if (!Has(index))
            return;
        owners[GetSlot(index)].generation = 0;
        sparse[index] |= kHidden;
    }
    bool IsReleased(uint32_t index) const { return Stores(index) && (Entry(index) & kReleased) != 0; }

    virtual void Release(EcsWorld& world, EntityHandle entity) = 0;
    virtual void Erase(uint32_t index) = 0;
    virtual void Clear() = 0;

protected:
    static constexpr uint32_t kMissing = 0xFFFFFFFFu;
    static constexpr uint32_t kHidden = 1u << 31;
    static constexpr uint32_t kReleased = 1u << 30;
    static constexpr uint32_t kSlotMask = kReleased - 1u;

    uint32_t Entry(uint32_t index) const { return index < sparse.size() ? sparse[index] : kMissing; }

    std::vector<uint32_t> sparse;
    std::vector<EntityHandle> owners;

private:
    ComponentId id;
    std::string_view name;
    const std::type_info* type;
};

template<EcsComponent T>
class ComponentPool final : public ComponentPoolBase
{
public:
    using Hook = std::function<void(EcsWorld&, EntityHandle, T&)>;

    static constexpr uint32_t kPageSize = std::bit_floor(std::clamp<uint32_t>(static_cast<uint32_t>(16384 / sizeof(T)), 8u, 1024u));

    ComponentPool()
        : ComponentPoolBase(T::ComponentTypeId, T::ComponentName, typeid(T))
    {
    }
    ~ComponentPool() override { Clear(); }

    T& At(uint32_t slot) { return *std::launder(reinterpret_cast<T*>(Address(slot))); }
    T& Get(uint32_t index) { return At(sparse[index] & kSlotMask); }

    T& Set(EcsWorld& world, EntityHandle entity, T&& value)
    {
        if (Stores(entity.index))
        {
            Release(world, entity);
            T& existing = Get(entity.index);
            existing.~T();
            T* replaced = new (static_cast<void*>(&existing)) T(std::move(value));
            sparse[entity.index] &= kSlotMask;
            owners[GetSlot(entity.index)] = entity;
            return *replaced;
        }

        const uint32_t slot = GetSlotCount();
        if (slot / kPageSize >= pages.size())
            pages.emplace_back(new Page);
        if (entity.index >= sparse.size())
            sparse.resize(static_cast<size_t>(entity.index) + 1, kMissing);
        T* added = new (static_cast<void*>(Address(slot))) T(std::move(value));
        owners.push_back(entity);
        sparse[entity.index] = slot;
        return *added;
    }

    void Release(EcsWorld& world, EntityHandle entity) override
    {
        if (!Stores(entity.index) || IsReleased(entity.index))
            return;
        sparse[entity.index] |= kReleased;
        T& component = Get(entity.index);
        for (size_t i = 0; i < removeHooks.size(); ++i)
            removeHooks[i](world, entity, component);
    }

    void Erase(uint32_t index) override
    {
        if (!Stores(index))
            return;
        const uint32_t slot = GetSlot(index);
        const uint32_t last = GetSlotCount() - 1;
        At(slot).~T();
        if (slot != last)
        {
            new (static_cast<void*>(Address(slot))) T(std::move(At(last)));
            At(last).~T();
            owners[slot] = owners[last];
            uint32_t& moved = sparse[owners[slot].index];
            moved = (moved & ~kSlotMask) | slot;
        }
        owners.pop_back();
        sparse[index] = kMissing;
    }

    void Clear() override
    {
        for (uint32_t slot = 0; slot < GetSlotCount(); ++slot)
            At(slot).~T();
        owners.clear();
        sparse.clear();
        pages.clear();
    }

    void RunAddHooks(EcsWorld& world, EntityHandle entity, T& component)
    {
        for (size_t i = 0; i < addHooks.size(); ++i)
            addHooks[i](world, entity, component);
    }

    void AddAddHook(Hook hook) { addHooks.push_back(std::move(hook)); }
    void AddRemoveHook(Hook hook) { removeHooks.push_back(std::move(hook)); }

private:
    struct Page
    {
        alignas(T) std::byte bytes[sizeof(T) * kPageSize];
    };

    std::byte* Address(uint32_t slot) { return pages[slot / kPageSize]->bytes + sizeof(T) * (slot % kPageSize); }

    std::vector<std::unique_ptr<Page>> pages;
    std::vector<Hook> addHooks;
    std::vector<Hook> removeHooks;
};
