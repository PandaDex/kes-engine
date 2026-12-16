#pragma once
#include "entity.h"
#include "map_script.h"
#include "scene.h"

K_ENTITY(Solid, Bases = "Targetname, Kill", Color = "140 160 190", Description = "Stepped distance fog while the camera is inside the volume.")
class FogVolumeEntity : public Entity
    , public IMapScriptable
{
    K_KEY(Color, vector, Label = "Fog Color", Default = "0.45 0.49 0.55")
    K_KEY(Near, float, Label = "Start (m)", Default = 6)
    K_KEY(Far, float, Label = "End (m)", Default = 18)
    K_KEY(Steps, float, Label = "Steps", Default = 10, Help = "Number of fog bands (1 = smooth).")
    K_KEY(Priority, integer, Label = "Priority", Default = 0, Help = "Higher wins when volumes overlap.")
    K_KEY(Active, boolean, Label = "Active", Default = 1)
    K_INPUT(Enable, Help = "Turn the fog on.")
    K_INPUT(Disable, Help = "Turn the fog off.")
    K_INPUT(Toggle, Help = "Toggle the fog.")

public:
    FogVolumeEntity();
    ~FogVolumeEntity() override = default;

    void Start() override;
    void Update(float dt) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

private:
    bool ContainsPoint(const Vector3& point) const;
    void SubmitFogIfCameraInside();
    void OnDestroy() override;

    Vector3 size = { 1.0f, 1.0f, 1.0f };
    FogSettings fogData = {};
};
