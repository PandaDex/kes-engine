#pragma once
#include <string>
#include <unordered_map>
#include <vector>
#include "collision_world.h"
#include "entity.h"
#include "map_script.h"
#include "mesh.h"
#include "scene.h"

K_ENTITY(Solid, Bases = "Targetname, EnableDisable, Kill", Color = "40 110 220",
    Description = "Water volume: buoyancy, drag and current for rigid bodies, ripples and splashes. The surface is the top of the volume.")
class WaterVolumeEntity : public Entity
    , public IMapScriptable
{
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
    K_OUTPUT(OnSplash, Help = "Something fell in fast enough to splash. Activator = its entity.")
    K_OUTPUT(OnEnterWater, Help = "Something entered. Activator = its entity.")
    K_OUTPUT(OnExitWater, Help = "Something left. Activator = its entity.")

public:
    void Start() override;
    void Update(float dt) override;
    void Teleport(const Vector3& newPosition) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;
    void ApplyMapGeometry(const MapEntityGeometry& geometry) override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

    const WaterVolumeDesc& GetDesc() const { return desc; }
    WaterHandle GetWaterHandle() const { return water; }
    bool IsEnabled() const { return enabled; }
    uint32_t GetSurfaceObject() const { return surfaceObject; }
    size_t GetSplashCount() const { return splashCount; }

    static MeshData BuildSurfaceMesh(const Vector3& size, float spacing);

private:
    struct Effects
    {
        std::string splash = "engine/particles/water_splash.kfx";
        std::string exit = "engine/particles/water_drip.kfx";
        std::string wake = "engine/particles/water_wake.kfx";
        std::string sound;
        float minSpeed = 1.5f;
        float scale = 1.0f;
    };

    void SyncWater();
    void HandleEvent(const WaterEvent& event);
    void AddRipple(const Vector3& position, float strength, float size);
    Entity* FindOwner(ColliderHandle handle) const;
    void OnDestroy() override;

    WaterVolumeDesc desc;
    Effects effects;
    WaterRipple rippleShape;
    WaterSurfaceWaves look;
    float rippleStrength = 1.0f;
    float surfaceDetail = 0.25f;
    Vector3 size = { 1.0f, 1.0f, 1.0f };
    MapEntityGeometry geometry;
    std::vector<uint32_t> brushObjects;
    uint32_t surfaceObject = 0;
    WaterHandle water = 0;
    std::vector<WaterEvent> events;
    size_t splashCount = 0;
    bool enabled = true;
    bool visible = true;
    bool drawBrushes = false;
    bool started = false;
};
