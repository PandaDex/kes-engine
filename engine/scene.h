#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "engine_types.h"
#include "entity_manager.h"
#include "mesh.h"
#include "kmodel.h"
#include "material.h"
#include "particle_sim.h"

enum class LightType : uint32_t
{
    Directional = 0,
    Point = 1,
    Spot = 2
};

enum class OccluderMode : uint8_t
{
    Auto, // opaque static meshes large on screen
    Always, // even when small or not opaque
    Never,
};

inline OccluderMode ParseOccluderMode(const std::string& value)
{
    if (value == "Always" || value == "always" || value == "1")
        return OccluderMode::Always;
    if (value == "Never" || value == "never" || value == "0")
        return OccluderMode::Never;
    return OccluderMode::Auto;
}

struct SceneObject
{
    static constexpr uint32_t MaxSkinMatrices = 128;

    uint32_t id = 0;
    Transform transform;
    MeshHandle mesh = 0;
    ModelHandle model = 0;
    MaterialHandle material = 0;
    // Per material slot of the mesh sections; a missing or 0 entry draws with `material`.
    std::vector<MaterialHandle> slotMaterials;
    uint32_t skinMatrixCount = 0;
    std::vector<float> skinMatrices;
    // Used instead of transform when set. transform.position is still used for sorting, so keep it in sync.
    bool useWorldMatrix = false;
    float worldMatrix[16] = {};
    bool active = true;
    int forcedLod = -1;
    OccluderMode occluder = OccluderMode::Auto;
    bool occlusionCulled = true;
    bool receiveDecals = true;
};

struct Light
{
    uint32_t id = 0;
    LightType type = LightType::Point;
    float color[3] = { 1.0f, 1.0f, 1.0f };
    float intensity = 1.0f;
    float range = 10.0f;
    float spotAngle = 45.0f; // full cone angle, degrees
    Transform transform;
    bool active = true;
    // The first shadowed directional light gets the sun cascades; local lights get atlas tiles.
    bool castShadows = false;
};

enum DecalChannels : uint32_t
{
    DecalChannel_BaseColor = 1u << 0,
    DecalChannel_Normal = 1u << 1,
    DecalChannel_Surface = 1u << 2,
    DecalChannel_Emissive = 1u << 3,
    DecalChannel_All = 0xFu,
};

// transform.scale is the box size (x width, y height, z depth); projects along the rotation like a spot light.
struct Decal
{
    uint32_t id = 0;
    Transform transform;
    MaterialHandle material = 0;
    float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float normalStrength = 1.0f;
    float angleFadeStart = 60.0f;
    float angleFadeEnd = 80.0f;
    float depthFade = 0.25f; // share of the box depth faded out at its front and back
    float fadeDistance = 0.0f; // camera distance where it has faded out, 0 = never
    int32_t sortOrder = 0;
    uint32_t channels = DecalChannel_All;
    bool active = true;
};

struct SkySettings
{
    float topColor[3] = { 0.09f, 0.16f, 0.29f };
    float horizonColor[3] = { 0.52f, 0.62f, 0.78f };
    float bottomColor[3] = { 0.03f, 0.03f, 0.05f };
    float sunColor[3] = { 1.0f, 0.94f, 0.82f };
    float sunDirection[3] = { -0.25f, -0.65f, 0.72f };
    float sunSize = 2.5f;
    float sunIntensity = 1.15f;
    float horizonExponent = 1.6f;
    float ambientIntensity = 1.0f;
    uint32_t environment = 0; // EnvironmentHandle of a .env; 0 = the gradient
    float environmentRotation = 0.0f;
    float skyIntensity = 1.0f;
    bool active = false;
    uint64_t ownerEntityId = 0;
};

struct FogSettings
{
    float color[3] = { 0.45f, 0.49f, 0.55f };
    float nearDistance = 6.0f;
    float farDistance = 18.0f;
    float stepCount = 10.0f;
    bool active = false;
    uint64_t ownerEntityId = 0;
    int32_t priority = 0;
    float selectionVolume = 0.0f;
};

enum class Tonemapper : int32_t
{
    ACES = 0,
    AgX = 1,
    Neutral = 2,
    Reinhard = 3,
    None = 4,
    Count
};

// Exposure values are in EV (stops).
struct PostProcessSettings
{
    float exposureCompensation = 0.0f;

    bool autoExposure = true;
    float autoExposureMin = -5.0f;
    float autoExposureMax = 3.0f;
    float adaptationSpeedUp = 3.0f;
    float adaptationSpeedDown = 1.0f;

    float bloomIntensity = 0.05f;
    float bloomRadius = 1.0f;

    float vignetteIntensity = 0.0f;
    float vignetteSmoothness = 0.5f;
    float vignetteColor[3] = { 0.0f, 0.0f, 0.0f };

    Tonemapper tonemapper = Tonemapper::ACES;

    float temperature = 0.0f;
    float tint = 0.0f;
    float saturation = 1.0f;
    float contrast = 1.0f;
    float colorFilter[3] = { 1.0f, 1.0f, 1.0f };

    float lift[3] = { 0.0f, 0.0f, 0.0f };
    float gamma[3] = { 1.0f, 1.0f, 1.0f };
    float gain[3] = { 1.0f, 1.0f, 1.0f };

    float sharpen = 0.0f;

    float ambientOcclusionIntensity = 1.0f; // 0 = off; exponent on the AO term
    float ambientOcclusionRadius = 0.5f;
    float contactShadowLength = 0.3f; // meters, 0 = off; the sun (or first directional light) only
    float reflectionIntensity = 1.0f;
    float reflectionMaxRoughness = 0.5f;
    float reflectionMaxDistance = 30.0f;

    float depthOfFieldFocusDistance = 10.0f;
    float depthOfFieldFocusRange = 10.0f;
    float depthOfFieldMaxBlur = 0.0f; // blur radius in percent of the screen height, 0 = off

    float motionBlurIntensity = 0.0f;
};

enum PostProcessOverride : uint32_t
{
    PostProcessOverride_ExposureCompensation = 1u << 0,
    PostProcessOverride_AutoExposure = 1u << 1,
    PostProcessOverride_AutoExposureMin = 1u << 2,
    PostProcessOverride_AutoExposureMax = 1u << 3,
    PostProcessOverride_AdaptationSpeedUp = 1u << 4,
    PostProcessOverride_AdaptationSpeedDown = 1u << 5,
    PostProcessOverride_BloomIntensity = 1u << 6,
    PostProcessOverride_BloomRadius = 1u << 7,
    PostProcessOverride_VignetteIntensity = 1u << 8,
    PostProcessOverride_VignetteSmoothness = 1u << 9,
    PostProcessOverride_VignetteColor = 1u << 10,
    PostProcessOverride_Tonemapper = 1u << 11,
    PostProcessOverride_Temperature = 1u << 12,
    PostProcessOverride_Tint = 1u << 13,
    PostProcessOverride_Saturation = 1u << 14,
    PostProcessOverride_Contrast = 1u << 15,
    PostProcessOverride_ColorFilter = 1u << 16,
    PostProcessOverride_Lift = 1u << 17,
    PostProcessOverride_Gamma = 1u << 18,
    PostProcessOverride_Gain = 1u << 19,
    PostProcessOverride_Sharpen = 1u << 20,
    PostProcessOverride_AmbientOcclusionIntensity = 1u << 21,
    PostProcessOverride_AmbientOcclusionRadius = 1u << 22,
    PostProcessOverride_ContactShadowLength = 1u << 23,
    PostProcessOverride_ReflectionIntensity = 1u << 24,
    PostProcessOverride_ReflectionMaxRoughness = 1u << 25,
    PostProcessOverride_ReflectionMaxDistance = 1u << 26,
    PostProcessOverride_DepthOfFieldFocusDistance = 1u << 27,
    PostProcessOverride_DepthOfFieldFocusRange = 1u << 28,
    PostProcessOverride_DepthOfFieldMaxBlur = 1u << 29,
    PostProcessOverride_MotionBlurIntensity = 1u << 30,
    PostProcessOverride_All = (1u << 31) - 1u,
};

// Applied in ascending priority, blending overridden fields by weight; booleans switch past 0.5.
struct PostProcessLayer
{
    PostProcessSettings settings;
    uint32_t overrides = PostProcessOverride_All;
    int32_t priority = 0;
    float weight = 1.0f;
};

using PostProcessLayerId = uint32_t;

// color is linear radiance before the pi scale regular lights get.
using ScenePointLight = ParticleLightInstance;

struct SceneParticleSprites
{
    ParticleSpriteSettings settings;
    MaterialHandle material = 0;
    std::vector<ParticleSpriteInstance> sprites;
    Vector3 center;
};

struct SceneParticleRibbon
{
    ParticleRibbonSettings settings;
    MaterialHandle material = 0;
    std::vector<ParticleRibbonPoint> points;
    Vector3 center;
};

struct SceneParticles
{
    std::vector<SceneParticleSprites> sprites;
    std::vector<SceneParticleRibbon> ribbons;
    std::vector<SceneObject> meshObjects;
    std::vector<ScenePointLight> lights;

    void Clear()
    {
        sprites.clear();
        ribbons.clear();
        meshObjects.clear();
        lights.clear();
    }
};

PostProcessSettings ResolvePostProcessLayers(const PostProcessSettings& base, const PostProcessLayer* const* layers, size_t count);

struct WaterRipple
{
    Vector3 position;
    float amplitude = 0.05f;
    float wavelength = 0.6f;
    float speed = 1.2f;
    float lifetime = 2.5f;
    float age = 0.0f;
};

struct WaterSurfaceWaves
{
    Vector3 boundsMin;
    Vector3 boundsMax;
    Vector3 direction = { 1.0f, 0.0f, 0.0f };
    float height = 0.0f;
    float length = 8.0f;
    float speed = 1.0f;
    float time = 0.0f;
    float refraction = 1.0f;
    float clarity = 10.0f;
    float caustics = 1.0f;
    float shoreFoam = 1.0f;
};

constexpr size_t kMaxWaterRipples = 64;
constexpr size_t kMaxWaterSurfaces = 4;

class Scene
{
public:
    void SetEntityManager(EntityManager* manager) { entityManager = manager; }

    uint32_t CreateObject(const SceneObject& object);
    bool RemoveObject(uint32_t id);
    SceneObject* FindObject(uint32_t id);
    const SceneObject* FindObject(uint32_t id) const;

    uint32_t CreateLight(const Light& light);
    bool RemoveLight(uint32_t id);
    Light* FindLight(uint32_t id);
    const Light* FindLight(uint32_t id) const;

    uint32_t CreateDecal(const Decal& decal);
    bool RemoveDecal(uint32_t id);
    Decal* FindDecal(uint32_t id);
    const Decal* FindDecal(uint32_t id) const;
    const std::vector<Decal>& GetDecals() const { return decals; }

    // Order isn't stable: removing an object moves the last one into its place.
    std::vector<SceneObject>& GetObjects() { return objects; }
    const std::vector<SceneObject>& GetObjects() const { return objects; }

    std::vector<Light>& GetLights() { return lights; }
    const std::vector<Light>& GetLights() const { return lights; }

    SkySettings& GetSky() { return sky; }
    const SkySettings& GetSky() const { return sky; }

    FogSettings& GetFog() { return fog; }
    const FogSettings& GetFog() const { return fog; }

    // Code layers persist across map loads; volumes submit a layer every frame.
    PostProcessSettings& GetPostProcessDefaults() { return postProcessDefaults; }
    const PostProcessSettings& GetPostProcessDefaults() const { return postProcessDefaults; }
    PostProcessLayerId AddPostProcessLayer(const PostProcessLayer& layer);
    PostProcessLayer* FindPostProcessLayer(PostProcessLayerId id);
    bool RemovePostProcessLayer(PostProcessLayerId id);
    void SubmitPostProcessLayer(const PostProcessLayer& layer);
    void ClearSubmittedPostProcessLayers();
    void ResolvePostProcess();
    const PostProcessSettings& GetPostProcess() const { return postProcess; }
    void ResetExposureAdaptation() { ++exposureResetSerial; }
    uint32_t GetExposureResetSerial() const { return exposureResetSerial; }

    SceneParticles& GetParticles() { return particles; }
    const SceneParticles& GetParticles() const { return particles; }

    // This frame only: cleared at the start of every World::Update.
    void SubmitPointLight(const ScenePointLight& light) { submittedPointLights.push_back(light); }
    void ClearSubmittedPointLights() { submittedPointLights.clear(); }
    const std::vector<ScenePointLight>& GetSubmittedPointLights() const { return submittedPointLights; }

    void AddWaterRipple(const WaterRipple& ripple);
    void UpdateWaterRipples(float dt);
    const std::vector<WaterRipple>& GetWaterRipples() const { return waterRipples; }
    void SubmitWaterSurface(const WaterSurfaceWaves& surface);
    void ClearSubmittedWaterSurfaces() { waterSurfaces.clear(); }
    const std::vector<WaterSurfaceWaves>& GetWaterSurfaces() const { return waterSurfaces; }

    void Clear();

    template<typename T>
    T* GetEntityOfClass()
    {
        return entityManager ? entityManager->GetEntityOfClass<T>() : nullptr;
    }

    template<typename T>
    const T* GetEntityOfClass() const
    {
        return entityManager ? entityManager->GetEntityOfClass<T>() : nullptr;
    }

    template<typename T>
    T* GetEntityOfClassWithTag(const std::string& tag)
    {
        return entityManager ? entityManager->GetEntityOfClassWithTag<T>(tag) : nullptr;
    }

    template<typename T>
    const T* GetEntityOfClassWithTag(const std::string& tag) const
    {
        return entityManager ? entityManager->GetEntityOfClassWithTag<T>(tag) : nullptr;
    }

private:
    std::vector<SceneObject> objects;
    std::unordered_map<uint32_t, size_t> objectIndices;
    std::vector<Light> lights;
    std::vector<Decal> decals;
    SkySettings sky;
    FogSettings fog;
    PostProcessSettings postProcessDefaults;
    PostProcessSettings postProcess;
    std::vector<std::pair<PostProcessLayerId, PostProcessLayer>> postProcessLayers;
    std::vector<PostProcessLayer> submittedPostProcessLayers;
    SceneParticles particles;
    std::vector<ScenePointLight> submittedPointLights;
    std::vector<WaterRipple> waterRipples;
    std::vector<WaterSurfaceWaves> waterSurfaces;
    PostProcessLayerId nextPostProcessLayerId = 1;
    uint32_t exposureResetSerial = 0;
    EntityManager* entityManager = nullptr;
    uint32_t nextObjectId = 1;
    uint32_t nextLightId = 1;
    uint32_t nextDecalId = 1;
};
