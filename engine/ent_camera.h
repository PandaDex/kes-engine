#pragma once
#include <string>
#include <string_view>
#include "camera.h"
#include "ecs_reflection.h"
#include "ecs_scheduler.h"

class EntityWorld;

struct CameraComponent
{
    K_COMPONENT(Camera)
    K_KEY(Active, boolean, Label = "Active", Default = 0, Help = "Becomes the active camera when the map starts.", Aliases = "Enabled, AutoActivate")
    K_KEY(PlayerControlled, boolean, Label = "Player Controlled", Default = 0)
    K_INPUT(Activate, Help = "Make this the active camera.")
    K_INPUT(Deactivate, Help = "Stop being the active camera.")

    bool activateOnStart = true;
    bool playerControlled = false;
    bool activeKeyApplied = false; // only an applied Active key moves the selection, not other keys

    bool ApplyKey(std::string_view key, const std::string& value);
    void OnSpawn(const EntityContext& context);
    void OnKeysChanged(const EntityContext& context);
    void OnDestroy(const EntityContext& context);
    void InputActivate(const EntityInput& input) { SetActive(input.Context(), true); }
    void InputDeactivate(const EntityInput& input) { SetActive(input.Context(), false); }
    void SetActive(const EntityContext& context, bool active);
};

K_ENTITY(Point, Name = "CameraEntity", Bases = "Targetname, Angles, Kill", Color = "200 200 200", Size = "-8 -8 -8, 8 8 8",
    Description = "Camera the game can switch to.", Components = "Camera")

void ApplyCameraEntity(const EntityWorld& entities, EntityHandle camera, Camera& out);
void RegisterCameraSystems(SystemScheduler& systems);
