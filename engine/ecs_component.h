#pragma once
#include <concepts>
#include <cstdint>
#include <functional>
#include <string_view>
#include <type_traits>

struct EntityHandle
{
    uint32_t index = 0;
    uint32_t generation = 0;

    bool IsValid() const { return generation != 0; }
    uint64_t ToId() const { return (static_cast<uint64_t>(generation) << 32) | index; }
    static EntityHandle FromId(uint64_t id) { return { static_cast<uint32_t>(id), static_cast<uint32_t>(id >> 32) }; }

    friend bool operator==(const EntityHandle&, const EntityHandle&) = default;
};

template<>
struct std::hash<EntityHandle>
{
    size_t operator()(const EntityHandle& entity) const noexcept { return std::hash<uint64_t>{}(entity.ToId()); }
};

using ComponentId = uint64_t;

constexpr ComponentId HashComponentName(std::string_view name)
{
    uint64_t hash = 0xCBF29CE484222325ull;
    for (const char c : name)
        hash = (hash ^ static_cast<uint8_t>(c)) * 0x100000001B3ull;
    return hash;
}

// Hashed from the name: a counter or a template static would differ between engine.dll and the game.
#define K_COMPONENT(Name)                                    \
    static constexpr std::string_view ComponentName = #Name; \
    static constexpr ComponentId ComponentTypeId = HashComponentName(#Name);

template<typename T>
concept EcsComponent = requires {
    { std::remove_const_t<T>::ComponentTypeId } -> std::convertible_to<ComponentId>;
    { std::remove_const_t<T>::ComponentName } -> std::convertible_to<std::string_view>;
};
