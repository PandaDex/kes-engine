#include "ent_player.h"
#include <algorithm>
#include <cmath>
#include "ent_camera.h"
#include "engine_configuration.h"
#include "entity_world.h"
#include "game_context.h"
#include "game_settings.h"
#include "logger.h"
#include "on_screen_debug.h"
#include "profiler.h"

namespace
{
    constexpr float kPi = 3.14159265358979f;
    constexpr float kMaxPitch = 1.4f;
    constexpr float kJumpBufferTime = 0.15f;
    constexpr float kCoyoteTime = 0.1f;
    constexpr float kTerminalVelocity = 50.0f;

    void ApplyTransformToCamera(Camera& camera, const Vector3& position, const Vector3& rotation)
    {
        camera.x = position.x;
        camera.y = position.y;
        camera.z = position.z;
        camera.pitch = rotation.x;
        camera.yaw = rotation.y;
    }

    // Keeps yaw in (-pi, pi] so it never grows large enough to lose precision.
    float WrapAngle(float angle)
    {
        angle = std::fmod(angle + kPi, 2.0f * kPi);
        if (angle < 0.0f)
            angle += 2.0f * kPi;
        return angle - kPi;
    }

    float HorizontalLength(const Vector3& v)
    {
        return std::sqrt(v.x * v.x + v.z * v.z);
    }

    Vector3 MoveTowards(const Vector3& current, const Vector3& target, float maxDelta)
    {
        const Vector3 diff = target - current;
        const float length = Vector3Length(diff);
        if (length <= maxDelta || length < 0.00001f)
            return target;
        return current + diff * (maxDelta / length);
    }

    const char* MovementModeName(PlayerMovementMode mode)
    {
        switch (mode)
        {
        case PlayerMovementMode::Walking: return "walking";
        case PlayerMovementMode::Flying:  return "flying";
        case PlayerMovementMode::Noclip:  return "noclip";
        }
        return "?";
    }
}

InputState* PlayerComponent::Input() const
{
    return game ? game->input : nullptr;
}

void PlayerComponent::OnSpawn(const EntityContext& context)
{
    if (!context.Get<TransformComponent>())
    {
        EngineLog("Player has no transform; not started.");
        return;
    }
    game = context.game;
    world = &context.world;
    self = context.self;
    // The player keeps its spawn point; a player-controlled camera moves to its eyes.
    SyncRuntimeCameraFromEntity(Eye());
    previousPosition = Pos();
    spawnPosition = Pos();

    if (game && game->collision)
    {
        collider = game->collision->AddCapsule(Pos(), colliderRadius, colliderHalfHeight, false, {}, ColliderMotion::Kinematic);
        if (movementMode == PlayerMovementMode::Noclip)
            game->collision->SetActive(collider, false);
        if (game->entities)
            game->entities->SetColliderOwner(collider, self);
    }
}

void PlayerComponent::SetMovementMode(PlayerMovementMode mode)
{
    if (mode == movementMode)
        return;
    movementMode = mode;
    velocity = {};
    grounded = false;
    jumpBuffer = 0.0f;
    coyoteTime = 0.0f;
    if (Transform())
        previousPosition = Pos();
    if (game && game->collision && collider != 0)
        game->collision->SetActive(collider, mode != PlayerMovementMode::Noclip);
}

std::optional<Vector3> PlayerComponent::GetEyePosition() const
{
    if (!Transform())
        return std::nullopt;
    return Eye();
}

// Clamped instead of normalized: half-tilted sticks move at half speed, keyboard diagonals aren't faster.
Vector3 PlayerComponent::GetWishDirection(bool includeVertical) const
{
    const float cy = std::cos(Rot().y);
    const float sy = std::sin(Rot().y);
    const InputState* input = Input();
    if (!input)
        return {};
    const Vector3 moveInput = InputActionValue3D(*input, "InputAction_Move");
    Vector3 wish = {};
    wish.x = cy * moveInput.x + sy * moveInput.y;
    wish.z = -sy * moveInput.x + cy * moveInput.y;
    if (includeVertical)
    {
        wish.y = moveInput.z;
        if (InputActionDown(*input, "InputAction_MoveUp"))
            wish.y += 1.0f;
        if (InputActionDown(*input, "InputAction_MoveDown"))
            wish.y -= 1.0f;
    }
    const float length = Vector3Length(wish);
    return length > 1.0f ? wish / length : wish;
}

void PlayerComponent::UpdateLook(float dt)
{
    const GameSettings* settings = GetGameSettings();
    const float mouseScale = mouseLookScale * (settings ? settings->GetMouseSensitivity() : 1.0f);
    const float stickScale = stickLookSpeed * (settings ? settings->GetGamepadLookSensitivity() : 1.0f);
    const float invert = settings && settings->IsLookYInverted() ? -1.0f : 1.0f;

    const InputState* input = Input();
    if (!input)
        return;
    // Squaring the stick (keeping its sign) gives fine aim near the center.
    const Vector2 mouse = InputActionValue2D(*input, "InputAction_Look");
    const Vector2 stick = InputActionValue2D(*input, "InputAction_LookStick");
    const float stickX = stick.x * std::fabs(stick.x);
    const float stickY = stick.y * std::fabs(stick.y);

    Rot().y = WrapAngle(Rot().y + mouse.x * mouseScale + stickX * stickScale * dt);
    Rot().x += (mouse.y * mouseScale + stickY * stickScale * dt) * invert;
    Rot().x = ClampFloat(Rot().x, -kMaxPitch, kMaxPitch);
}

void PlayerComponent::Update(float dt)
{
    if (!Transform())
        return;
    KES_ZONE(ENTITIES, "Player update");
    const EntityHandle activeCamera = game ? game->GetActiveCamera() : EntityHandle{};
    const CameraComponent* camera = activeCamera.IsValid() ? world->Get<CameraComponent>(activeCamera) : nullptr;
    EntityHandle boundCamera = camera && camera->playerControlled && activeCamera != self ? activeCamera : EntityHandle{};
    if (boundCamera.IsValid() && boundCamera != lastBoundCamera)
    {
        if (SyncEntityFromActiveCamera())
            previousPosition = Pos();
        else
            boundCamera = {};
    }
    lastBoundCamera = boundCamera;

#if ENGINE_ALLOW_DEBUG_MODE
    if (Input() && InputKeyPressed(*Input(), SDL_SCANCODE_F3))
    {
        SetMovementMode(static_cast<PlayerMovementMode>((static_cast<int>(movementMode) + 1) % 3));
        EngineLogf("Player movement: %s.", MovementModeName(movementMode));
        AddOnScreenDebugMessagef(static_cast<intptr_t>(self.ToId()), 2.0f, DebugMessageType::Info, "Player movement: %s (F3)",
            MovementModeName(movementMode));
    }
#endif

    UpdateLook(dt);

    Vector3 cameraPosition = Pos();
    if (movementMode == PlayerMovementMode::Walking)
    {
        if (Input() && InputActionPressed(*Input(), "InputAction_Jump"))
            jumpBuffer = kJumpBufferTime;

        if (Pos().y < spawnPosition.y - fallRespawnDepth)
        {
            EngineLog("Player fell out of the map; back to the spawn point.");
            if (game && game->entities)
                game->entities->Teleport(self, spawnPosition);
            velocity = {};
        }

        const float alpha = game ? ClampFloat(game->fixedStepAlpha, 0.0f, 1.0f) : 1.0f;
        cameraPosition = previousPosition + (Pos() - previousPosition) * alpha;
    }
    else
    {
        UpdateFlying(dt);
        previousPosition = Pos();
        cameraPosition = Pos();
    }

    SyncRuntimeCameraFromEntity(cameraPosition + Vector3{ 0.0f, eyeOffset, 0.0f });
}

void PlayerComponent::UpdateFlying(float dt)
{
    const Vector3 wish = GetWishDirection(true);
    if (Vector3LengthSq(wish) > 0.0000001f && dt > 0.0f)
        MoveWithCollision(wish * (flySpeed * dt));
}

void PlayerComponent::MoveWithCollision(const Vector3& delta)
{
    if (movementMode == PlayerMovementMode::Noclip || !game || !game->collision)
    {
        Pos() += delta;
        return;
    }

    Pos() = game->collision->MoveCapsule(Pos(), delta, colliderRadius, colliderHalfHeight, collider);
}

bool PlayerComponent::ProbeGround(const Vector3& center, float distance, float& outDrop) const
{
    if (!game || !game->collision)
        return false;

    const float lift = 0.02f; // starts slightly up so resting contact still registers
    // A thinner capsule: walls and step edges touched from the side don't count as ground.
    const float skin = 0.03f;
    const Vector3 from = center + Vector3{ 0.0f, lift, 0.0f };
    const Vector3 to = center - Vector3{ 0.0f, distance, 0.0f };
    const CollisionHit hit = game->collision->SweepCapsule(from, to, colliderRadius - skin, colliderHalfHeight + skin, collider);
    if (!hit.hit)
        return false;

    // Starting in contact can leave no normal; that's still the floor we stand on.
    const bool noNormal = Vector3LengthSq(hit.normal) < 0.01f;
    if (!noNormal && hit.normal.y < maxSlopeCos)
    {
        if (hit.normal.y <= 0.05f)
            return false;
        // The rounded bottom on a step edge gives a slanted normal; it counts when the surface past the contact is walkable.
        const float radius = colliderRadius - skin;
        const Vector3 hitCenter = from + (to - from) * hit.fraction;
        const Vector3 contact = hitCenter - Vector3{ 0.0f, colliderHalfHeight + skin, 0.0f } - hit.normal * radius;
        const Vector3 inward = Vector3Normalize(Vector3{ -hit.normal.x, 0.0f, -hit.normal.z });
        RaycastQuery query;
        query.maxDistance = 0.1f;
        query.ignore = collider;
        RaycastHit below;
        if (!game->collision->Raycast({ contact + inward * 0.02f + Vector3{ 0.0f, 0.05f, 0.0f }, { 0.0f, -1.0f, 0.0f } }, below, query) ||
            below.distance <= 0.0f || below.normal.y < maxSlopeCos)
            return false;
    }

    outDrop = std::max(0.0f, hit.fraction * (distance + lift) - lift);
    return true;
}

void PlayerComponent::StepWalking(float dt)
{
    if (!game || !game->collision || dt <= 0.0f)
        return;
    CollisionWorld& collision = *game->collision;

    const Vector3 wish = GetWishDirection(false);
    const bool hasInput = Vector3LengthSq(wish) > 0.0000001f;
    const float targetSpeed = Input() && InputActionDown(*Input(), "InputAction_Sprint") ? sprintSpeed : moveSpeed;

    Vector3 horizontal = { velocity.x, 0.0f, velocity.z };
    if (grounded)
        horizontal = MoveTowards(horizontal, wish * targetSpeed, (hasInput ? groundAcceleration : groundDeceleration) * dt);
    else if (hasInput)
    {
        // Air control steers but never brakes below the speed you jumped with.
        const float speed = HorizontalLength(horizontal);
        horizontal = MoveTowards(horizontal, wish * std::max(targetSpeed, speed), airAcceleration * dt);
    }
    velocity.x = horizontal.x;
    velocity.z = horizontal.z;

    jumpBuffer = std::max(0.0f, jumpBuffer - dt);
    coyoteTime = std::max(0.0f, coyoteTime - dt);
    bool jumped = false;
    if (jumpBuffer > 0.0f && (grounded || coyoteTime > 0.0f))
    {
        velocity.y = std::sqrt(2.0f * gravity * jumpHeight);
        grounded = false;
        jumped = true;
        jumpBuffer = 0.0f;
        coyoteTime = 0.0f;
    }

    if (grounded)
        velocity.y = 0.0f;
    else
        velocity.y = std::max(velocity.y - gravity * dt, -kTerminalVelocity);

    const Vector3 start = Pos();
    const Vector3 delta = velocity * dt;
    Vector3 moved = collision.MoveCapsule(start, delta, colliderRadius, colliderHalfHeight, collider);

    // The intended move, not the velocity: speed already lost against the step mustn't stop the climb.
    Vector3 stepMove = { delta.x, 0.0f, delta.z };
    if (hasInput && HorizontalLength(stepMove) < targetSpeed * HorizontalLength(wish) * dt)
        stepMove = wish * (targetSpeed * dt);
    const float wanted = HorizontalLength(stepMove);
    const float achieved = HorizontalLength(moved - start);
    if (grounded && wanted > 0.0001f && achieved < wanted * 0.9f)
    {
        const Vector3 up = collision.MoveCapsule(start, { 0.0f, stepHeight, 0.0f }, colliderRadius, colliderHalfHeight, collider);
        const float raised = up.y - start.y;
        if (raised > 0.01f)
        {
            const Vector3 across = collision.MoveCapsule(up, stepMove, colliderRadius, colliderHalfHeight, collider);
            float drop = 0.0f;
            if (ProbeGround(across, raised + 0.05f, drop))
            {
                const Vector3 down = collision.MoveCapsule(across, { 0.0f, -drop, 0.0f }, colliderRadius, colliderHalfHeight, collider);
                if (HorizontalLength(down - start) > achieved + 0.001f)
                    moved = down;
            }
        }
    }

    // Rising into a ceiling stops the jump.
    if (delta.y > 0.0f && moved.y - start.y < delta.y * 0.5f)
        velocity.y = 0.0f;

    Pos() = moved;

    // While walking it reaches a step down, keeping the player on stairs and slopes.
    const bool wasGrounded = grounded;
    float drop = 0.0f;
    const float probeDistance = wasGrounded && !jumped ? stepHeight : 0.05f;
    if (velocity.y <= 0.0f && ProbeGround(Pos(), probeDistance, drop))
    {
        grounded = true;
        velocity.y = 0.0f;
        if (drop > 0.01f)
            Pos() = collision.MoveCapsule(Pos(), { 0.0f, -drop, 0.0f }, colliderRadius, colliderHalfHeight, collider);
    }
    else
    {
        grounded = false;
    }
    if (wasGrounded && !grounded && !jumped)
        coyoteTime = kCoyoteTime;

    // Walls take the speed away instead of letting it build up against them.
    const Vector3 actual = (Pos() - start) / dt;
    if (!grounded && velocity.y < 0.0f && actual.y > velocity.y)
        velocity.y = (std::min)(actual.y, 0.0f);
    if (HorizontalLength(actual) < HorizontalLength(velocity))
    {
        velocity.x = actual.x;
        velocity.z = actual.z;
    }
}

void PlayerComponent::StepMovement(float fixedDt)
{
    if (Transform() && movementMode == PlayerMovementMode::Walking)
    {
        previousPosition = Pos();
        StepWalking(fixedDt);
    }
}

void PlayerComponent::PushCollider(float fixedDt)
{
    if (Transform() && game && game->collision && collider != 0)
        game->collision->SetTargetPosition(collider, Pos(), fixedDt);
}

void PlayerComponent::OnTeleport(const EntityContext&)
{
    if (!Transform())
        return;
    previousPosition = Pos();
    velocity = {};
    grounded = false;
    SyncRuntimeCameraFromEntity(Eye());
    if (game && game->collision && collider != 0)
        game->collision->SetPosition(collider, Pos());
}

void PlayerComponent::SyncRuntimeCameraFromEntity(const Vector3& eye) const
{
    if (!game)
        return;
    const EntityHandle activeCamera = game->GetActiveCamera();
    const CameraComponent* camera = activeCamera.IsValid() ? world->Get<CameraComponent>(activeCamera) : nullptr;
    if (camera)
    {
        // A camera on the player's own entity already shares its transform.
        if (!camera->playerControlled || activeCamera == self)
            return;
        if (TransformComponent* transform = world->Get<TransformComponent>(activeCamera))
        {
            transform->position = eye;
            transform->rotation = Rot();
        }
        if (game->mainCamera && game->entities)
            ApplyCameraEntity(*game->entities, activeCamera, *game->mainCamera);
        return;
    }
    if (game->mainCamera)
        ApplyTransformToCamera(*game->mainCamera, eye, Rot());
}

bool PlayerComponent::SyncEntityFromActiveCamera()
{
    if (!game)
        return false;
    const Vector3 eyeToCenter = { 0.0f, -eyeOffset, 0.0f };
    const EntityHandle activeCamera = game->GetActiveCamera();
    const CameraComponent* camera = activeCamera.IsValid() ? world->Get<CameraComponent>(activeCamera) : nullptr;
    if (camera)
    {
        const TransformComponent* transform = world->Get<TransformComponent>(activeCamera);
        if (!camera->playerControlled || !transform || activeCamera == self)
            return false;
        Pos() = transform->position + eyeToCenter;
        Rot() = transform->rotation;
        return true;
    }
    if (game->mainCamera)
    {
        Pos() = Vector3{ game->mainCamera->x, game->mainCamera->y, game->mainCamera->z } + eyeToCenter;
        Rot() = { game->mainCamera->pitch, game->mainCamera->yaw, 0.0f };
        return true;
    }
    return false;
}

void PlayerComponent::OnDestroy(const EntityContext&)
{
    if (game && game->collision && collider != 0)
    {
        if (game->entities)
            game->entities->ClearColliderOwner(collider);
        game->collision->Remove(collider);
        collider = 0;
    }
}

void RegisterPlayerSystems(SystemScheduler& systems)
{
    systems.Add({ "PlayerMovement", SystemPhase::Movement, [](EcsWorld& ecs, const SystemContext& context)
        {
            for (auto [entity, player] : ecs.Query<PlayerComponent>(With<TransformComponent>{}))
                player.StepMovement(context.dt);
        } });
    systems.Add({ "PlayerCollider", SystemPhase::PrePhysics, [](EcsWorld& ecs, const SystemContext& context)
        {
            for (auto [entity, player] : ecs.Query<PlayerComponent>(With<TransformComponent>{}))
                player.PushCollider(context.dt);
        } });
    systems.Add({ "Player", SystemPhase::Update, [](EcsWorld& ecs, const SystemContext& context)
        {
            for (auto [entity, player] : ecs.Query<PlayerComponent>(With<TransformComponent>{}))
                player.Update(context.dt);
        } });
}
