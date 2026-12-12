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
    std::vector<float> skinMatrices; // skinMatrixCount * 16, empty for static objects
    // Used instead of transform when set. transform.position is still used for sorting, so keep it in sync.
    bool useWorldMatrix = false;
    float worldMatrix[16] = {};
    bool active = true;
    int forcedLod = -1; // >= 0: always this LOD instead of picking by screen size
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
    // The first shadowed directional light gets the sun cascades; spot and
    // point lights get tiles in the local shadow atlas (nearest to the camera first).
    bool castShadows = false;
};

enum DecalChannels : uint32_t
{
    DecalChannel_BaseColor = 1u << 0,
    DecalChannel_Normal = 1u << 1,
    DecalChannel_Surface = 1u << 2, // metallic + roughness
    DecalChannel_Emissive = 1u << 3,
    DecalChannel_All = 0xFu,
};

// Box-projected decal on opaque lit surfaces, drawn from a .mat material
// (base color + alpha, normal and metallicRoughness textures and values).
// The box is centered on transform.position, transform.scale is its size in
// meters (x width, y height, z depth) and it projects along
// Vector3DirectionFromRotation(transform.rotation), like a spot light; roll
// turns the image. Decals overlapping on a surface blend by sortOrder, then id.
struct Decal
{
    uint32_t id = 0;
    Transform transform;
    MaterialHandle material = 0;
    float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f }; // tint, a = opacity
    float normalStrength = 1.0f;
    // Surfaces turned away from the projection fade out between these angles (degrees).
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
    float ambientIntensity = 1.0f; // scales the sky's ambient light and reflections
    uint32_t environment = 0; // EnvironmentHandle of a .env; 0 = the gradient
    float environmentRotation = 0.0f; // degrees about +Y
    float skyIntensity = 1.0f; // background brightness of the .env sky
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
    ACES = 0, // Hill's fit of the ACES RRT+ODT
    AgX = 1,
    Neutral = 2, // Khronos PBR Neutral
    Reinhard = 3,
    None = 4, // clamp
    Count
};

// Camera post processing: exposure (manual or eye adaptation), bloom, vignette,
// colour grading, tonemapping, sharpening.
// Exposure values are in EV (stops, powers of two).
struct PostProcessSettings
{
    float exposureCompensation = 0.0f; // EV added on top of manual or auto exposure

    bool autoExposure = true;
    // Range of the scene's average log2 luminance the eye adapts to. A darker
    // scene than autoExposureMin stays dark; brighter than the max stays bright.
    float autoExposureMin = -5.0f;
    float autoExposureMax = 3.0f;
    float adaptationSpeedUp = 3.0f; // towards a brighter scene, 1/s
    float adaptationSpeedDown = 1.0f; // towards a darker scene, 1/s

    float bloomIntensity = 0.05f; // 0 = off; share of the blurred image in the result
    float bloomRadius = 1.0f; // upsample filter scale, ~0.5-2

    float vignetteIntensity = 0.0f; // 0 = off, 1 = strong
    float vignetteSmoothness = 0.5f; // 0-1, falloff softness
    float vignetteColor[3] = { 0.0f, 0.0f, 0.0f };

    Tonemapper tonemapper = Tonemapper::ACES;

    // Grading before the tonemap (scene linear).
    float temperature = 0.0f; // -1 (cooler) .. 1 (warmer), white balance around 6500 K
    float tint = 0.0f; // -1 (green) .. 1 (magenta)
    float saturation = 1.0f; // 0 = grey
    float contrast = 1.0f; // around middle grey, in log space
    float colorFilter[3] = { 1.0f, 1.0f, 1.0f };

    // Lift / gamma / gain after the tonemap (display linear, 0-1).
    float lift[3] = { 0.0f, 0.0f, 0.0f }; // added to the shadows, -1..1
    float gamma[3] = { 1.0f, 1.0f, 1.0f }; // > 1 brightens the midtones
    float gain[3] = { 1.0f, 1.0f, 1.0f }; // scales the highlights

    float sharpen = 0.0f; // contrast adaptive sharpening, 0 = off, 1 = strong

    // Screen-space lighting (GraphicsOptions can switch each off).
    float ambientOcclusionIntensity = 1.0f; // 0 = off; exponent on the AO term
    float ambientOcclusionRadius = 0.5f; // meters
    float contactShadowLength = 0.3f; // meters, 0 = off; the sun (or first directional light) only
    float reflectionIntensity = 1.0f; // screen-space reflections, 0 = off, 1 = full
    float reflectionMaxRoughness = 0.5f; // rougher surfaces keep the environment reflection
    float reflectionMaxDistance = 30.0f; // meters a reflection ray travels

    // Depth of field: sharp at the focus distance, fully blurred focusRange meters
    // nearer or further away.
    float depthOfFieldFocusDistance = 10.0f; // meters
    float depthOfFieldFocusRange = 10.0f; // meters
    float depthOfFieldMaxBlur = 0.0f; // blur radius in percent of the screen height, 0 = off

    float motionBlurIntensity = 0.0f; // camera motion blur, fraction of a frame's motion; 0 = off
};

// Which PostProcessSettings fields a layer sets. Fields it doesn't set keep
// the value from the layers below.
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

// One contribution to the final post-process settings. Layers are applied in
// ascending priority over the scene defaults; each blends its overridden
// fields in by weight (0-1). Booleans switch once the weight passes 0.5.
struct PostProcessLayer
{
    PostProcessSettings settings;
    uint32_t overrides = PostProcessOverride_All;
    int32_t priority = 0;
    float weight = 1.0f;
};

using PostProcessLayerId = uint32_t;

// Shadowless point light for the clustered light list (particle lights,
// muzzle flashes, sparks). Hundreds can be on screen; they don't use the 32
// regular light slots. color is linear radiance before the pi scale regular
// lights get, like Light::color * Light::intensity.
using ScenePointLight = ParticleLightInstance;

struct SceneParticleSprites
{
    ParticleSpriteSettings settings;
    MaterialHandle material = 0;
    std::vector<ParticleSpriteInstance> sprites;
    Vector3 center; // for sorting against other particle batches
};

struct SceneParticleRibbon
{
    ParticleRibbonSettings settings;
    MaterialHandle material = 0;
    std::vector<ParticleRibbonPoint> points;
    Vector3 center;
};

// Camera-independent particle render data, rebuilt every frame by
// ParticleWorld; renderers expand it into quads and strips.
struct SceneParticles
{
    std::vector<SceneParticleSprites> sprites;
    std::vector<SceneParticleRibbon> ribbons;
    std::vector<SceneObject> meshObjects; // mesh particles, drawn like scene objects
    std::vector<ScenePointLight> lights;

    void Clear()
    {
        sprites.clear();
        ribbons.clear();
        meshObjects.clear();
        lights.clear();
    }
};

// Blends `layers` (any order) over `base`.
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

    // Post processing. Game code changes the defaults or adds layers (kept
    // until removed, also across map loads); volumes submit a layer every
    // frame. The renderer uses GetPostProcess(), resolved once per frame.
    PostProcessSettings& GetPostProcessDefaults() { return postProcessDefaults; }
    const PostProcessSettings& GetPostProcessDefaults() const { return postProcessDefaults; }
    PostProcessLayerId AddPostProcessLayer(const PostProcessLayer& layer);
    PostProcessLayer* FindPostProcessLayer(PostProcessLayerId id);
    bool RemovePostProcessLayer(PostProcessLayerId id);
    void SubmitPostProcessLayer(const PostProcessLayer& layer); // this frame only
    void ClearSubmittedPostProcessLayers();
    void ResolvePostProcess();
    const PostProcessSettings& GetPostProcess() const { return postProcess; }
    // Snap eye adaptation to the current scene next frame (after a teleport, cut, map load).
    void ResetExposureAdaptation() { ++exposureResetSerial; }
    uint32_t GetExposureResetSerial() const { return exposureResetSerial; } // renderers snap when it changes

    // Particles, rebuilt by ParticleWorld every frame.
    SceneParticles& GetParticles() { return particles; }
    const SceneParticles& GetParticles() const { return particles; }

    // Shadowless point lights for this frame only (cleared at the start of
    // every World::Update). Use for short flashes; Light/CreateLight for lasting lights.
    void SubmitPointLight(const ScenePointLight& light) { submittedPointLights.push_back(light); }
    void ClearSubmittedPointLights() { submittedPointLights.clear(); }
    const std::vector<ScenePointLight>& GetSubmittedPointLights() const { return submittedPointLights; }

    void AddWaterRipple(const WaterRipple& ripple);
    void UpdateWaterRipples(float dt);
    const std::vector<WaterRipple>& GetWaterRipples() const { return waterRipples; }
    void SubmitWaterSurface(const WaterSurfaceWaves& surface);
    void ClearSubmittedWaterSurfaces() { waterSurfaces.clear(); }
    const std::vector<WaterSurfaceWaves>& GetWaterSurfaces() const { return waterSurfaces; }

    // Keeps the post-process defaults and the code layers.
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
    std::unordered_map<uint32_t, size_t> objectIndices; // id -> index in objects
    std::vector<Light> lights;
    std::vector<Decal> decals;
    SkySettings sky;
    FogSettings fog;
    PostProcessSettings postProcessDefaults;
    PostProcessSettings postProcess; // resolved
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
