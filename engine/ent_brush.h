#pragma once
#include <vector>
#include "entity.h"
#include "map_script.h"
#include "scene.h"
#include "spatial_audio.h"

// Solid map entity that renders its brushes and (optionally) collides with them.
// The map editor's equivalent of Source's func_brush: use it for geometry that
// game code wants to move, hide or toggle.
//
// Properties:
//   Solid    true/false  collide with the brushes (default true)
//   Visible  true/false  render the brushes (default true)
//   Dynamic  true/false  simulate it as one rigid body (default false)
//   Density, Friction, Restitution  for dynamic brushes
K_ENTITY(Solid, Bases = "Targetname, RigidBody, Kill, Occlusion", Color = "0 160 255",
    Description = "Brush geometry owned by an entity, so it can move, hide or toggle.")
class BrushEntity : public Entity
    , public IMapScriptable
{
    K_KEY(Solid, boolean, Label = "Solid", Default = 1, Help = "Collide with the brushes.")
    K_KEY(Visible, boolean, Label = "Visible", Default = 1, Help = "Render the brushes.")
    K_INPUT(Enable, Help = "Show the brushes and turn collision on.")
    K_INPUT(Disable, Help = "Hide the brushes and turn collision off.")
    K_INPUT(Toggle, Help = "Enable if disabled, otherwise disable.")
    K_INPUT(Show, Help = "Render the brushes.")
    K_INPUT(Hide, Help = "Stop rendering the brushes.")
    K_INPUT(EnableCollision, Help = "Collide with the brushes.")
    K_INPUT(DisableCollision, Help = "Stop colliding with the brushes.")

public:
    void Start() override;
    void Update(float dt) override;
    void Teleport(const Vector3& newPosition) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;
    void ApplyMapGeometry(const MapEntityGeometry& geometry) override;
    bool OwnsCollider(ColliderHandle handle) const override;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

    void SetVisible(bool visible);
    void SetSolid(bool solid);
    bool IsVisible() const { return visible; }
    bool IsSolid() const { return solid; }

private:
    void SyncTransforms();
    void SyncAcoustics();
    void OnDestroy() override;

    MapEntityGeometry geometry;
    std::vector<uint32_t> objectIds;
    std::vector<ColliderHandle> colliders;
    AcousticInstanceId acousticInstance = 0; // blocks and reflects sound while visible and solid
    bool visible = true;
    bool solid = true;
    bool started = false;
    OccluderMode occluder = OccluderMode::Auto;
    bool occlusionCulled = true;
    RigidBodyDesc body = MakeStaticDesc();

    static RigidBodyDesc MakeStaticDesc()
    {
        RigidBodyDesc desc;
        desc.motion = ColliderMotion::Static;
        return desc;
    }
    bool IsDynamic() const { return body.motion == ColliderMotion::Dynamic; }
};
