#pragma once
#include <string>
#include <string_view>
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "scene.h"

struct SkyboxComponent
{
    K_COMPONENT(Skybox)
    K_KEY(Environment, environment, Label = "Environment", Help = "HDR sky (.env, imported from .hdr). Replaces the gradient and lights the scene.")
    K_KEY(EnvironmentRotation, float, Label = "Environment Rotation", Default = 0, Help = "Degrees about the vertical axis.")
    K_KEY(SkyIntensity, float, Label = "Sky Intensity", Default = 1, Help = "Brightness of the environment as seen in the background.")
    K_KEY(TopColor, vector, Label = "Top Color", Default = "0.09 0.16 0.29")
    K_KEY(HorizonColor, vector, Label = "Horizon Color", Default = "0.52 0.62 0.78")
    K_KEY(BottomColor, vector, Label = "Bottom Color", Default = "0.03 0.03 0.05")
    K_KEY(SunColor, vector, Label = "Sun Color", Default = "1 0.94 0.82")
    K_KEY(SunSize, float, Label = "Sun Size", Default = 2.5, Help = "Sun disc size in degrees.")
    K_KEY(SunIntensity, float, Label = "Sun Intensity", Default = 1.15)
    K_KEY(HorizonExponent, float, Label = "Horizon Exponent", Default = 1.6)
    K_KEY(AmbientIntensity, float, Label = "Ambient Intensity", Default = 1, Help = "Scales the sky's ambient light and reflections.")
    K_KEY(Active, boolean, Label = "Active", Default = 1, Aliases = "Enabled")

    SkySettings sky = DefaultSky();
    std::string environmentPath;

    static SkySettings DefaultSky();
    bool ApplyKey(std::string_view key, const std::string& value);
    void OnSpawn(const EntityContext& context);
    void OnKeysChanged(const EntityContext& context) { OnSpawn(context); }
    void OnDestroy(const EntityContext& context);
};

K_ENTITY(Point, Name = "SkyboxEntity", Bases = "Targetname, Angles", Color = "120 180 255", Size = "-10 -10 -10, 10 10 10",
    Description = "Gradient sky, or an HDR environment (.env). Angles set the sun direction.", Components = "Skybox")

void RegisterSkyboxSystems(SystemScheduler& systems);
