#pragma once
#include <string>
#include <string_view>
#include <vector>
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "entity_components.h"
#include "spatial_audio.h"

struct BrushComponent
{
    K_COMPONENT(Brush)
    K_KEY(Solid, boolean, Label = "Solid", Default = 1, Help = "Collide with the brushes.")
    K_KEY(Visible, boolean, Label = "Visible", Default = 1, Help = "Render the brushes.")
    K_INPUT(Enable, Help = "Show the brushes and turn collision on.")
    K_INPUT(Disable, Help = "Hide the brushes and turn collision off.")
    K_INPUT(Toggle, Help = "Enable if disabled, otherwise disable.")
    K_INPUT(Show, Help = "Render the brushes.")
    K_INPUT(Hide, Help = "Stop rendering the brushes.")
    K_INPUT(EnableCollision, Help = "Collide with the brushes.")
    K_INPUT(DisableCollision, Help = "Stop colliding with the brushes.")

    bool visible = true;
    bool solid = true;
    bool dynamic = false;
    bool ownRotation = false; // the transform's rotation is on top of the geometry, not the editor's baked one
    std::vector<uint32_t> objects;
    std::vector<ColliderHandle> colliders;
    AcousticInstanceId acoustic = 0; // blocks and reflects sound while visible and solid
    uint32_t bodyRevision = 0;

    bool ApplyKey(std::string_view key, const std::string& value);
    void OnSpawn(const EntityContext& context);
    void OnTeleport(const EntityContext& context);
    void OnKeysChanged(const EntityContext& context);
    void OnDestroy(const EntityContext& context);
    void InputEnable(const EntityInput& input);
    void InputDisable(const EntityInput& input);
    void InputToggle(const EntityInput& input);
    void InputShow(const EntityInput& input) { SetVisible(input.Context(), true); }
    void InputHide(const EntityInput& input) { SetVisible(input.Context(), false); }
    void InputEnableCollision(const EntityInput& input) { SetSolid(input.Context(), true); }
    void InputDisableCollision(const EntityInput& input) { SetSolid(input.Context(), false); }

    void SetVisible(const EntityContext& context, bool value);
    void SetSolid(const EntityContext& context, bool value);
    void SyncAcoustics(const EntityContext& context) const;
    void ApplyOcclusion(const EntityContext& context);
    void CreateColliders(const EntityContext& context);
    void DestroyColliders(const EntityContext& context);
};

K_ENTITY(Solid, Name = "BrushEntity", Bases = "Targetname, RigidBody, Kill, Occlusion", Color = "0 160 255",
    Description = "Brush geometry owned by an entity, so it can move, hide or toggle.", Components = "Brush, RigidBody, Occlusion")

void RegisterBrushSystems(SystemScheduler& systems);
