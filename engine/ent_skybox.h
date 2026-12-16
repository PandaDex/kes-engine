#pragma once
#include "entity.h"
#include "scene.h"

K_ENTITY(Point, Bases = "Targetname, Angles", Color = "120 180 255", Size = "-10 -10 -10, 10 10 10",
    Description = "Gradient sky, or an HDR environment (.env). Angles set the sun direction.")
class SkyboxEntity : public Entity
{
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
    K_KEY(Active, boolean, Label = "Active", Default = 1)

public:
    SkyboxEntity() { skyData.active = true; }
    ~SkyboxEntity() override = default;

    void Start() override;
    void Update(float dt) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;

    void SetTopColor(float r, float g, float b);
    void SetHorizonColor(float r, float g, float b);
    void SetBottomColor(float r, float g, float b);
    void SetSunColor(float r, float g, float b);
    void SetSunSize(float degrees);
    void SetSunIntensity(float intensity);
    void SetHorizonExponent(float exponent);
    void SetActive(bool active);
    void SetEnvironmentPath(const std::string& path);

    SkySettings& GetData() { return skyData; }
    const SkySettings& GetData() const { return skyData; }

private:
    void SyncSkyFromEntity();
    void PushSkyToScene();
    void OnDestroy() override;

    SkySettings skyData = {};
    std::string environmentPath;
};
