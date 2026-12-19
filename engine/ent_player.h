#pragma once
#include <optional>
#include "collision_world.h"
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "entity_components.h"
#include "input.h"

enum class PlayerMovementMode
{
    Walking,
    Flying,
    Noclip,
};

struct PlayerComponent
{
    K_COMPONENT(Player)

    void OnSpawn(const EntityContext& context);
    void OnTeleport(const EntityContext& context);
    void OnDestroy(const EntityContext& context);
    void Update(float dt);
    void StepMovement(float fixedDt);
    // Follows at a velocity, which is what lets the capsule push dynamic bodies.
    void PushCollider(float fixedDt);

    void SetMovementMode(PlayerMovementMode mode);
    PlayerMovementMode GetMovementMode() const { return movementMode; }
    bool IsGrounded() const { return grounded; }
    const Vector3& GetVelocity() const { return velocity; }
    // Empty until the player has spawned, or while it has no transform.
    std::optional<Vector3> GetEyePosition() const;
    ColliderHandle GetCollider() const { return collider; }

    // Kept for older game code: false is Noclip, true restores Flying.
    void SetCollisionEnabled(bool enabled) { SetMovementMode(enabled ? PlayerMovementMode::Flying : PlayerMovementMode::Noclip); }
    bool IsCollisionEnabled() const { return movementMode != PlayerMovementMode::Noclip; }

    PlayerMovementMode movementMode = PlayerMovementMode::Walking;
    float moveSpeed = 4.0f;
    float sprintSpeed = 7.0f;
    float flySpeed = 6.0f;
    float groundAcceleration = 50.0f;
    float airAcceleration = 8.0f;
    float groundDeceleration = 40.0f;
    float jumpHeight = 1.1f;
    float gravity = 20.0f;
    float stepHeight = 0.4f;
    float maxSlopeCos = 0.7f; // ~45 degrees
    float eyeOffset = 0.7f; // eye above the capsule center (1.6 m above the feet)
    float mouseLookScale = 0.0035f;
    float stickLookSpeed = 3.0f;
    float colliderRadius = 0.35f;
    float colliderHalfHeight = 0.55f; // capsule 1.8 m tall
    float fallRespawnDepth = 200.0f;

private:
    Vector3& Pos() const { return world->Get<TransformComponent>(self)->position; }
    Vector3& Rot() const { return world->Get<TransformComponent>(self)->rotation; }
    TransformComponent* Transform() const { return world ? world->Get<TransformComponent>(self) : nullptr; }
    Vector3 Eye() const { return Pos() + Vector3{ 0.0f, eyeOffset, 0.0f }; }
    InputState* Input() const;
    void MoveWithCollision(const Vector3& delta);
    void UpdateLook(float dt);
    void UpdateFlying(float dt);
    void StepWalking(float dt);
    Vector3 GetWishDirection(bool includeVertical) const;
    bool ProbeGround(const Vector3& center, float distance, float& outDrop) const;
    void SyncRuntimeCameraFromEntity(const Vector3& eye) const;
    bool SyncEntityFromActiveCamera();

    GameContext* game = nullptr;
    EcsWorld* world = nullptr;
    EntityHandle self;
    ColliderHandle collider = 0;
    Vector3 velocity = {};
    Vector3 previousPosition = {};
    Vector3 spawnPosition = {};
    bool grounded = false;
    float jumpBuffer = 0.0f;
    float coyoteTime = 0.0f;
    EntityHandle lastBoundCamera;
};

void RegisterPlayerSystems(SystemScheduler& systems);
