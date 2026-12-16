#pragma once
#include <string>
#include "entity.h"
#include "map_script.h"
#include "scene.h"

K_ENTITY(Point, Bases = "Targetname, Angles", Color = "230 200 120", Size = "-8 -8 -8, 8 8 8",
    Description = "Projects a material onto the surfaces inside its box, along the entity's direction like a spot light. The base texture's alpha masks it.")
class DecalEntity : public Entity
    , public IMapScriptable
{
    K_KEY(Material, material, Label = "Material", Help = "Material asset (.mat): base color + alpha, normal and metallicRoughness textures")
    K_KEY(Size, vector, Label = "Size (m)", Default = "1 1 0.5", Help = "Width, height and projection depth.")
    K_KEY(Color, vector, Label = "Tint (0-1)", Default = "1 1 1")
    K_KEY(Opacity, float, Label = "Opacity", Default = 1)
    K_KEY(NormalStrength, float, Label = "Normal Strength", Default = 1)
    K_KEY(AngleFadeStart, float, Label = "Angle Fade Start", Default = 60, Help = "Degrees between the surface and the projection where fading starts.")
    K_KEY(AngleFadeEnd, float, Label = "Angle Fade End", Default = 80)
    K_KEY(DepthFade, float, Label = "Depth Fade", Default = 0.25, Help = "Share of the depth faded at the front and back of the box.")
    K_KEY(FadeDistance, float, Label = "Fade Distance (m)", Default = 0, Help = "Camera distance where it has faded out, 0 = never.")
    K_KEY(SortOrder, integer, Label = "Sort Order", Default = 0, Help = "Higher draws over lower.")
    K_KEY(AffectBaseColor, boolean, Label = "Affect Base Color", Default = 1)
    K_KEY(AffectNormal, boolean, Label = "Affect Normal", Default = 1)
    K_KEY(AffectSurface, boolean, Label = "Affect Roughness/Metallic", Default = 1)
    K_KEY(AffectEmissive, boolean, Label = "Affect Emissive", Default = 1)
    K_KEY(Active, boolean, Label = "Active", Default = 1)
    K_INPUT(Enable, Help = "Show the decal.")
    K_INPUT(Disable, Help = "Hide the decal.")
    K_INPUT(Toggle, Help = "Show or hide the decal.")
    K_INPUT(SetOpacity, float, Help = "Set the opacity (0-1).")

public:
    void Start() override;
    void Update(float dt) override;
    void Teleport(const Vector3& newPosition) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

    void SetMaterialPath(const std::string& path);
    Decal& GetData() { return decalData; }
    const Decal& GetData() const { return decalData; }

private:
    void OnDestroy() override;
    void SetChannel(uint32_t channel, bool enabled);
    void PushToScene();

    std::string materialPath;
    Vector3 size = { 1.0f, 1.0f, 0.5f };
    Decal decalData;
    uint32_t decalId = 0;
};
