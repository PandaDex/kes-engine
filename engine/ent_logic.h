#pragma once
#include <string>
#include <string_view>
#include "ecs_reflection.h"

struct LogicRelayComponent
{
    K_COMPONENT(LogicRelay)
    K_KEY(StartDisabled, boolean, Hidden = 1)
    K_INPUT(Trigger, Help = "Fire OnTrigger (when enabled).")
    K_INPUT(Enable, Hidden = 1)
    K_INPUT(Disable, Hidden = 1)
    K_INPUT(Toggle, Hidden = 1)
    K_OUTPUT(OnTrigger, Help = "Fired by the Trigger input.")

    bool enabled = true;

    bool ApplyKey(std::string_view key, const std::string& value);
    void InputTrigger(const EntityInput& input);
    void InputEnable(const EntityInput&) { enabled = true; }
    void InputDisable(const EntityInput&) { enabled = false; }
    void InputToggle(const EntityInput&) { enabled = !enabled; }
};

// MapScript relay: forwards Trigger to OnTrigger, so one event can drive many links and be switched off as a group.
K_ENTITY(Point, Name = "LogicRelayEntity", Bases = "Targetname, EnableDisable, Kill", Color = "0 220 160", Size = "-8 -8 -8, 8 8 8",
    Description = "Trigger fires OnTrigger, so one event can drive many links.", Components = "LogicRelay")

struct LogicAutoComponent
{
    K_COMPONENT(LogicAuto)
    K_OUTPUT(OnMapSpawn, Help = "Fired after every map entity has started.")

    void OnSpawn(const EntityContext& context);
};

K_ENTITY(Point, Name = "LogicAutoEntity", Bases = "Targetname, Kill", Color = "0 220 160", Size = "-8 -8 -8, 8 8 8",
    Description = "Fires OnMapSpawn once when the map starts.", Components = "LogicAuto")
