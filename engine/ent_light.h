#pragma once
#include "entity.h"
#include "map_script.h"
#include "scene.h"

K_ENTITY(Point, Bases = "Targetname, Angles, Kill", Color = "255 220 80", Size = "-6 -6 -6, 6 6 6", Description = "Light.")
class LightEntity : public Entity
    , public IMapScriptable
{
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

public:
    LightEntity(LightType type = LightType::Point);
    ~LightEntity() override;

    void Start() override;
    void Update(float dt) override;
    void Teleport(const Vector3& newPosition) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;

    void SetPosition(float x, float y, float z);
    void SetRotation(float pitch, float yaw, float roll);
    void SetColor(float r, float g, float b);
    void SetIntensity(float intensity);
    void SetRange(float range);
    void SetSpotAngle(float angle);
    void SetActive(bool active);
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

    Light& GetData() { return lightData; }
    const Light& GetData() const { return lightData; }

private:
    void SyncLightTransformFromEntity();
    void OnDestroy() override;

    uint32_t lightId = 0;
    Light lightData;
    bool castShadowsSet = false; // "CastShadows" given by the map
};
