#pragma once
#include "camera.h"
#include "entity.h"
#include "map_script.h"

K_ENTITY(Point, Bases = "Targetname, Angles, Kill", Color = "200 200 200", Size = "-8 -8 -8, 8 8 8", Description = "Camera the game can switch to.")
class CameraEntity : public Entity
    , public IMapScriptable
{
    K_KEY(Active, boolean, Label = "Active", Default = 0, Help = "Becomes the active camera when the map starts.")
    K_KEY(PlayerControlled, boolean, Label = "Player Controlled", Default = 0)
    K_INPUT(Activate, Help = "Make this the active camera.")
    K_INPUT(Deactivate, Help = "Stop being the active camera.")

public:
    CameraEntity() = default;
    ~CameraEntity() override = default;

    void Start() override;
    void Update(float dt) override;
    bool ApplyProperty(const std::string& name, const std::string& value) override;

    void SetActive(bool active);
    bool WantsToBeActiveOnStart() const { return activateOnStart; }
    bool IsActive() const;
    const MapScriptPorts& GetMapScriptPorts() const override;
    bool AcceptInput(const std::string& input, const MapScriptCall& call) override;

    void SetPlayerControlled(bool enabled);
    bool IsPlayerControlled() const { return playerControlled; }

    void ApplyToCamera(Camera& camera) const;
    void SetFromCamera(const Camera& camera);
    void SetWorldPose(const Vector3& position, const Vector3& rotation);

private:
    void OnDestroy() override;

    bool activateOnStart = true;
    bool playerControlled = false;
};
