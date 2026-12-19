#pragma once
#include <string>
#include "ecs_component.h"
#include "engine_types.h"

class World;
class Scene;
class AssetSystem;
class AudioSystem;
class CollisionWorld;
struct InputState;
struct Camera;
class EntityWorld;
class MapScriptSystem;
class ParticleWorld;
struct CameraComponent;

struct GameContext
{
    World* world = nullptr;
    Scene* scene = nullptr;
    AssetSystem* assets = nullptr;
    AudioSystem* audio = nullptr;
    CollisionWorld* collision = nullptr;
    float fixedStepAlpha = 1.0f;
    EntityWorld* entities = nullptr;
    MapScriptSystem* mapScript = nullptr;
    ParticleWorld* particles = nullptr;
    InputState* input = nullptr;
    Camera* mainCamera = nullptr;
    bool animationDebugEnabled = false;
    EntityHandle activeCamera;

    void Play2DSound(const char* soundFile, float volume = 1.0f, float pitch = 1.0f);
    void Play3DSound(const char* soundFile, const Vector3& location, float attenuation, float volume = 1.0f, float pitch = 1.0f);
    bool LoadMap(const char* mapName);
    bool SetActiveCamera(EntityHandle camera);
    bool SetActiveCameraByTag(const std::string& tag);
    EntityHandle GetActiveCamera() const;
    bool IsCameraActive(EntityHandle camera) const { return activeCamera.IsValid() && activeCamera == camera; }
    bool ExecuteCommand(const std::string& command, EntityHandle self = {}, EntityHandle other = {});
};
