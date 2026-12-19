#pragma once
#include <string>
#include <string_view>
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "scene.h"

struct FogVolumeComponent
{
    K_COMPONENT(FogVolume)
    K_KEY(Color, vector, Label = "Fog Color", Default = "0.45 0.49 0.55", Aliases = "FogColor")
    K_KEY(Near, float, Label = "Start (m)", Default = 6, Aliases = "NearDistance, Start, StartDistance")
    K_KEY(Far, float, Label = "End (m)", Default = 18, Aliases = "FarDistance, End, EndDistance")
    K_KEY(Steps, float, Label = "Steps", Default = 10, Help = "Number of fog bands (1 = smooth).", Aliases = "StepCount")
    K_KEY(Priority, integer, Label = "Priority", Default = 0, Help = "Higher wins when volumes overlap.")
    K_KEY(Active, boolean, Label = "Active", Default = 1, Aliases = "Enabled")
    K_KEY(Size, vector, Hidden = 1, Aliases = "Scale")
    K_INPUT(Enable, Help = "Turn the fog on.")
    K_INPUT(Disable, Help = "Turn the fog off.")
    K_INPUT(Toggle, Help = "Toggle the fog.")

    Vector3 size = { 1.0f, 1.0f, 1.0f };
    FogSettings fog = DefaultFog();

    static FogSettings DefaultFog();
    bool ApplyKey(std::string_view key, const std::string& value);
    void OnDestroy(const EntityContext& context);
    void InputEnable(const EntityInput&) { fog.active = true; }
    void InputDisable(const EntityInput&) { fog.active = false; }
    void InputToggle(const EntityInput&) { fog.active = !fog.active; }
};

K_ENTITY(Solid, Name = "FogVolumeEntity", Bases = "Targetname, Kill", Color = "140 160 190",
    Description = "Stepped distance fog while the camera is inside the volume.", Components = "FogVolume")

void RegisterFogSystems(SystemScheduler& systems);
