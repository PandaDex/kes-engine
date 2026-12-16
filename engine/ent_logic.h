#pragma once
#include "entity.h"
#include "map_script.h"

// MapScript relay: forwards Trigger to OnTrigger, so one event can drive many links and be
// switched off as a group.
// Properties: StartDisabled
K_ENTITY(Point, Bases = "Targetname, EnableDisable, Kill", Color = "0 220 160", Size = "-8 -8 -8, 8 8 8",
    Description = "Trigger fires OnTrigger, so one event can drive many links.")
class LogicRelayEntity : public Entity
    , public IMapScriptable
{
    K_INPUT(Trigger, Help = "Fire OnTrigger (when enabled).")
    K_OUTPUT(OnTrigger, Help = "Fired by the Trigger input.")

public:
    bool ApplyProperty(const std::string& name, const std::string& value) override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

    bool IsEnabled() const { return enabled; }

private:
    bool enabled = true;
};

// Fires OnMapSpawn once when the map has started.
K_ENTITY(Point, Bases = "Targetname, Kill", Color = "0 220 160", Size = "-8 -8 -8, 8 8 8", Description = "Fires OnMapSpawn once when the map starts.")
class LogicAutoEntity : public Entity
    , public IMapScriptable
{
    K_OUTPUT(OnMapSpawn, Help = "Fired after every map entity has started.")

public:
    void Start() override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;
};
