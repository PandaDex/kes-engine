#pragma once
#include <string>
#include <string_view>
#include <unordered_set>
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "entity_components.h"

struct TriggerComponent
{
    K_COMPONENT(Trigger)
    K_KEY(Filter, string, Label = "Filter Tag", Default = "Player", Help = "Tag an entity needs to count; empty = every entity.")
    K_KEY(OnEntityEnter, string, Label = "On Enter", Help = "Engine command, e.g. map maps/level2.mapc")
    K_KEY(OnEntityExit, string, Label = "On Exit", Help = "Engine command.")
    K_KEY(StartDisabled, boolean, Hidden = 1)
    K_KEY(Size, vector, Hidden = 1, Aliases = "Scale")
    K_INPUT(Enable, Hidden = 1)
    K_INPUT(Disable, Hidden = 1)
    K_INPUT(Toggle, Hidden = 1)
    K_OUTPUT(OnStartTouch, Help = "An entity entered. Activator = that entity.")
    K_OUTPUT(OnEndTouch, Help = "An entity left. Activator = that entity.")

    Vector3 size = { 1.0f, 1.0f, 1.0f };
    std::string onEntityEnter;
    std::string onEntityExit;
    std::string filterTag = kPlayerTag;
    bool enabled = true;
    std::unordered_set<EntityHandle> inside;

    bool ApplyKey(std::string_view key, const std::string& value);
    void InputEnable(const EntityInput&) { SetEnabled(true); }
    void InputDisable(const EntityInput&) { SetEnabled(false); }
    void InputToggle(const EntityInput&) { SetEnabled(!enabled); }
    void SetEnabled(bool value);
    size_t GetOverlapCount() const { return inside.size(); }
};

K_ENTITY(Solid, Name = "TriggerEntity", Bases = "Targetname, EnableDisable, Kill", Color = "255 120 0",
    Description = "Fires outputs (and runs engine commands) when entities enter or leave the volume.", Components = "Trigger")

void RegisterTriggerSystems(SystemScheduler& systems);
