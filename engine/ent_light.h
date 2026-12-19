#pragma once
#include <string>
#include <string_view>
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "scene.h"

struct LightComponent
{
    K_COMPONENT(Light)
    K_KEY(Type, choices, Label = "Type", Default = "Point", Choices = { "Point" : "Point", "Spot" : "Spot", "Directional" : "Directional" })
    K_KEY(Color, vector, Label = "Color (0-1)", Default = "1 1 1")
    K_KEY(Intensity, float, Label = "Intensity", Default = 1)
    K_KEY(Range, float, Label = "Range (m)", Default = 10, Help = "Point/spot reach.")
    K_KEY(SpotAngle, float, Label = "Spot Angle", Default = 45, Help = "Full cone angle in degrees.")
    K_KEY(CastShadows, choices, Label = "Cast Shadows", Default = "", Help = "Default: spot and directional lights cast shadows, point lights don't.",
        Choices = { "" : "Default", "1" : "Yes", "0" : "No" })
    K_INPUT(TurnOn, Help = "Turn the light on.")
    K_INPUT(TurnOff, Help = "Turn the light off.")
    K_INPUT(Toggle, Help = "Toggle the light.")
    K_INPUT(SetIntensity, float, Help = "Set the brightness multiplier.")

    Light data;
    bool castShadowsSet = false;
    uint32_t sceneLight = 0;

    bool ApplyKey(std::string_view key, const std::string& value);
    void OnSpawn(const EntityContext& context);
    void OnKeysChanged(const EntityContext& context);
    void OnDestroy(const EntityContext& context);
    void InputTurnOn(const EntityInput&) { data.active = true; }
    void InputTurnOff(const EntityInput&) { data.active = false; }
    void InputToggle(const EntityInput&) { data.active = !data.active; }
    void InputSetIntensity(const EntityInput& input);
};

K_ENTITY(Point, Name = "LightEntity", Bases = "Targetname, Angles, Kill", Color = "255 220 80", Size = "-6 -6 -6, 6 6 6",
    Description = "Light.", Components = "Light")

void RegisterLightSystems(SystemScheduler& systems);
