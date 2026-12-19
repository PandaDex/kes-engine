#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "collision_world.h"
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "mesh.h"
#include "scene.h"

// The surface is the top of the volume.
struct WaterVolumeComponent
{
    K_COMPONENT(WaterVolume)
    K_KEY(Density, float, Label = "Density", Default = 1000, Help = "kg per cubic meter. Bodies lighter than this float.")
    K_KEY(LinearDrag, float, Label = "Linear Drag", Default = 2, Help = "Per second. Higher settles floating bodies faster.")
    K_KEY(AngularDrag, float, Label = "Angular Drag", Default = 1)
    K_KEY(Flow, vector, Label = "Current (m/s)", Default = "0 0 0")
    K_KEY(WaveHeight, float, Label = "Wave Height (m)", Default = 0, Help = "Crest to trough.")
    K_KEY(WaveLength, float, Label = "Wave Length (m)", Default = 8)
    K_KEY(WaveSpeed, float, Label = "Wave Speed (m/s)", Default = 1)
    K_KEY(WaveDirection, float, Label = "Wave Direction", Default = 0, Help = "Degrees about Z, 0 = +X.")
    K_KEY(Visible, boolean, Label = "Visible", Default = 1, Help = "Draw the water surface.")
    K_KEY(DrawBrushes, boolean, Label = "Draw Brushes", Default = 0, Help = "Also draw the brush faces (sides and bottom).")
    K_KEY(SurfaceDetail, float, Label = "Surface Detail (m)", Default = 0.25, Help = "Grid spacing of the surface.")
    K_KEY(RippleStrength, float, Label = "Ripple Strength", Default = 1)
    K_KEY(RippleWavelength, float, Label = "Ripple Wavelength (m)", Default = 0.5)
    K_KEY(RippleSpeed, float, Label = "Ripple Speed (m/s)", Default = 1.2)
    K_KEY(RippleLifetime, float, Label = "Ripple Lifetime (s)", Default = 2.5)
    K_KEY(Refraction, float, Label = "Refraction", Default = 1, Help = "How strongly the surface bends what is below it.")
    K_KEY(Clarity, float, Label = "Clarity (m)", Default = 10, Help = "Depth at which the bottom fades into the water colour.")
    K_KEY(Caustics, float, Label = "Caustics", Default = 1)
    K_KEY(ShoreFoam, float, Label = "Shore Foam", Default = 1)
    K_KEY(SplashEffect, particlesystem, Label = "Splash Effect", Default = "engine/particles/water_splash.kfx")
    K_KEY(ExitEffect, particlesystem, Label = "Exit Effect", Default = "engine/particles/water_drip.kfx")
    K_KEY(WakeEffect, particlesystem, Label = "Wake Effect", Default = "engine/particles/water_wake.kfx")
    K_KEY(SplashSound, sound, Label = "Splash Sound")
    K_KEY(SplashMinSpeed, float, Label = "Splash Min Speed (m/s)", Default = 1.5, Help = "Slower entries only ripple.")
    K_KEY(SplashScale, float, Label = "Splash Scale", Default = 1, Help = "Effect size at 5 m/s for a 1 m body.")
    K_KEY(Size, vector, Hidden = 1, Aliases = "Scale")
    K_KEY(StartDisabled, boolean, Hidden = 1)
    K_INPUT(Enable, Hidden = 1)
    K_INPUT(Disable, Hidden = 1)
    K_INPUT(Toggle, Hidden = 1)
    K_OUTPUT(OnSplash, Help = "Something fell in fast enough to splash. Activator = its entity.")
    K_OUTPUT(OnEnterWater, Help = "Something entered. Activator = its entity.")
    K_OUTPUT(OnExitWater, Help = "Something left. Activator = its entity.")

    struct Effects
    {
        std::string splash = "engine/particles/water_splash.kfx";
        std::string exit = "engine/particles/water_drip.kfx";
        std::string wake = "engine/particles/water_wake.kfx";
        std::string sound;
        float minSpeed = 1.5f;
        float scale = 1.0f;
    };

    WaterVolumeDesc desc;
    Effects effects;
    WaterRipple rippleShape;
    WaterSurfaceWaves look;
    float rippleStrength = 1.0f;
    float surfaceDetail = 0.25f;
    Vector3 size = { 1.0f, 1.0f, 1.0f };
    std::vector<uint32_t> brushObjects;
    uint32_t surfaceObject = 0;
    Vector3 surfaceSize = {};
    float surfaceSpacing = 0.0f;
    WaterHandle water = 0;
    size_t splashCount = 0;
    bool enabled = true;
    bool visible = true;
    bool drawBrushes = false;

    bool ApplyKey(std::string_view key, const std::string& value);
    void OnSpawn(const EntityContext& context);
    void OnTeleport(const EntityContext& context) { Sync(context); }
    void OnKeysChanged(const EntityContext& context);
    void OnDestroy(const EntityContext& context);
    void InputEnable(const EntityInput& input) { SetEnabled(input.Context(), true); }
    void InputDisable(const EntityInput& input) { SetEnabled(input.Context(), false); }
    void InputToggle(const EntityInput& input) { SetEnabled(input.Context(), !enabled); }

    void SetEnabled(const EntityContext& context, bool value);
    void Sync(const EntityContext& context);
};

K_ENTITY(Solid, Name = "WaterVolumeEntity", Bases = "Targetname, EnableDisable, Kill", Color = "40 110 220",
    Description = "Water volume: buoyancy, drag and current for rigid bodies, ripples and splashes. The surface is the top of the volume.",
    Components = "WaterVolume")

MeshData BuildWaterSurfaceMesh(const Vector3& size, float spacing);
void RegisterWaterSystems(SystemScheduler& systems);
