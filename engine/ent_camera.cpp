#include "ent_camera.h"
#include "entity_world.h"
#include "game_context.h"
#include "text_parse_utils.h"

bool CameraComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "Active")
        activateOnStart = textparse::ParseBool(value, activateOnStart);
    else if (key == "PlayerControlled")
        playerControlled = textparse::ParseBool(value, playerControlled);
    else
        return false;
    return true;
}

void CameraComponent::OnSpawn(const EntityContext& context)
{
    if (activateOnStart && context.game)
        context.game->SetActiveCamera(context.self);
}

void CameraComponent::OnDestroy(const EntityContext& context)
{
    if (context.game && context.game->IsCameraActive(context.self))
        context.game->activeCamera = {};
}

void CameraComponent::InputActivate(const EntityInput& input)
{
    activateOnStart = true;
    if (input.game)
        input.game->SetActiveCamera(input.self);
}

void CameraComponent::InputDeactivate(const EntityInput& input)
{
    activateOnStart = false;
    if (input.game && input.game->IsCameraActive(input.self))
        input.game->SetActiveCamera({});
}

void ApplyCameraEntity(const EntityWorld& entities, EntityHandle camera, Camera& out)
{
    const TransformComponent* transform = entities.Get<TransformComponent>(camera);
    if (!transform)
        return;
    out.x = transform->position.x;
    out.y = transform->position.y;
    out.z = transform->position.z;
    out.pitch = transform->rotation.x;
    out.yaw = transform->rotation.y;
}

void RegisterCameraSystems(SystemScheduler& systems)
{
    systems.Add({ "ActiveCamera", SystemPhase::RenderSync, [](EcsWorld&, const SystemContext& context)
        {
            GameContext* game = context.game;
            if (game && game->entities && game->mainCamera && game->GetActiveCamera().IsValid())
                ApplyCameraEntity(*game->entities, game->activeCamera, *game->mainCamera);
        } });
}
