#include "ent_post_process_volume.h"
#include <algorithm>
#include <cmath>
#include "camera.h"
#include "entity_components.h"
#include "game_context.h"
#include "text_parse_utils.h"

bool PostProcessVolumeComponent::ApplyKey(std::string_view name, const std::string& value)
{
    PostProcessSettings& s = layer.settings;
    // An empty value leaves the setting to the layers below.
    const bool empty = value.find_first_not_of(" \t\"") == std::string::npos;
    struct FloatField
    {
        const char* name;
        float* value;
        uint32_t bit;
        float minValue;
        float maxValue;
    };
    const FloatField floats[] = {
        { "ExposureCompensation", &s.exposureCompensation, PostProcessOverride_ExposureCompensation, -16.0f, 16.0f },
        { "AutoExposureMin", &s.autoExposureMin, PostProcessOverride_AutoExposureMin, -16.0f, 16.0f },
        { "AutoExposureMax", &s.autoExposureMax, PostProcessOverride_AutoExposureMax, -16.0f, 16.0f },
        { "AdaptationSpeedUp", &s.adaptationSpeedUp, PostProcessOverride_AdaptationSpeedUp, 0.0f, 100.0f },
        { "AdaptationSpeedDown", &s.adaptationSpeedDown, PostProcessOverride_AdaptationSpeedDown, 0.0f, 100.0f },
        { "BloomIntensity", &s.bloomIntensity, PostProcessOverride_BloomIntensity, 0.0f, 1.0f },
        { "BloomRadius", &s.bloomRadius, PostProcessOverride_BloomRadius, 0.0f, 4.0f },
        { "VignetteIntensity", &s.vignetteIntensity, PostProcessOverride_VignetteIntensity, 0.0f, 1.0f },
        { "VignetteSmoothness", &s.vignetteSmoothness, PostProcessOverride_VignetteSmoothness, 0.0f, 1.0f },
        { "Temperature", &s.temperature, PostProcessOverride_Temperature, -1.0f, 1.0f },
        { "Tint", &s.tint, PostProcessOverride_Tint, -1.0f, 1.0f },
        { "Saturation", &s.saturation, PostProcessOverride_Saturation, 0.0f, 4.0f },
        { "Contrast", &s.contrast, PostProcessOverride_Contrast, 0.0f, 4.0f },
        { "Sharpen", &s.sharpen, PostProcessOverride_Sharpen, 0.0f, 1.0f },
        { "AmbientOcclusionIntensity", &s.ambientOcclusionIntensity, PostProcessOverride_AmbientOcclusionIntensity, 0.0f, 8.0f },
        { "AmbientOcclusionRadius", &s.ambientOcclusionRadius, PostProcessOverride_AmbientOcclusionRadius, 0.01f, 10.0f },
        { "ContactShadowLength", &s.contactShadowLength, PostProcessOverride_ContactShadowLength, 0.0f, 5.0f },
        { "ReflectionIntensity", &s.reflectionIntensity, PostProcessOverride_ReflectionIntensity, 0.0f, 1.0f },
        { "ReflectionMaxRoughness", &s.reflectionMaxRoughness, PostProcessOverride_ReflectionMaxRoughness, 0.0f, 1.0f },
        { "ReflectionMaxDistance", &s.reflectionMaxDistance, PostProcessOverride_ReflectionMaxDistance, 1.0f, 200.0f },
        { "DepthOfFieldFocusDistance", &s.depthOfFieldFocusDistance, PostProcessOverride_DepthOfFieldFocusDistance, 0.0f, 10000.0f },
        { "DepthOfFieldFocusRange", &s.depthOfFieldFocusRange, PostProcessOverride_DepthOfFieldFocusRange, 0.01f, 10000.0f },
        { "DepthOfFieldMaxBlur", &s.depthOfFieldMaxBlur, PostProcessOverride_DepthOfFieldMaxBlur, 0.0f, 5.0f },
        { "MotionBlurIntensity", &s.motionBlurIntensity, PostProcessOverride_MotionBlurIntensity, 0.0f, 2.0f },
    };
    for (const FloatField& field : floats)
    {
        if (name == field.name)
        {
            if (empty)
                return true;
            *field.value = std::clamp(textparse::ParseFloat(value, *field.value), field.minValue, field.maxValue);
            layer.overrides |= field.bit;
            return true;
        }
    }

    if (name == "AutoExposure")
    {
        if (empty)
            return true;
        s.autoExposure = textparse::ParseBool(value, s.autoExposure);
        layer.overrides |= PostProcessOverride_AutoExposure;
        return true;
    }
    struct VectorField
    {
        const char* name;
        float* value;
        uint32_t bit;
    };
    const VectorField vectors[] = {
        { "VignetteColor", s.vignetteColor, PostProcessOverride_VignetteColor },
        { "ColorFilter", s.colorFilter, PostProcessOverride_ColorFilter },
        { "Lift", s.lift, PostProcessOverride_Lift },
        { "Gamma", s.gamma, PostProcessOverride_Gamma },
        { "Gain", s.gain, PostProcessOverride_Gain },
    };
    for (const VectorField& field : vectors)
    {
        if (name == field.name)
        {
            if (empty)
                return true;
            const Vector3 v = textparse::ParseVector3(value, { field.value[0], field.value[1], field.value[2] });
            field.value[0] = v.x;
            field.value[1] = v.y;
            field.value[2] = v.z;
            layer.overrides |= field.bit;
            return true;
        }
    }
    if (name == "Tonemapper")
    {
        if (empty)
            return true;
        const int index = static_cast<int>(textparse::ParseFloat(value, static_cast<float>(s.tonemapper)));
        s.tonemapper = static_cast<Tonemapper>(std::clamp(index, 0, static_cast<int>(Tonemapper::Count) - 1));
        layer.overrides |= PostProcessOverride_Tonemapper;
        return true;
    }
    if (name == "Priority")
    {
        layer.priority = static_cast<int32_t>(textparse::ParseFloat(value, static_cast<float>(layer.priority)));
        return true;
    }
    if (name == "Weight")
    {
        layer.weight = std::clamp(textparse::ParseFloat(value, layer.weight), 0.0f, 1.0f);
        return true;
    }
    if (name == "BlendDistance")
    {
        blendDistance = std::max(textparse::ParseFloat(value, blendDistance), 0.0f);
        return true;
    }
    if (name == "Unbound")
    {
        unbound = textparse::ParseBool(value, unbound);
        return true;
    }
    if (name == "Size")
    {
        size = textparse::ParseVector3(value, size);
        return true;
    }
    if (name == "Active")
    {
        active = textparse::ParseBool(value, active);
        return true;
    }
    return false;
}

void PostProcessVolumeComponent::InputSetWeight(const EntityInput& input)
{
    layer.weight = std::clamp(textparse::ParseFloat(std::string(input.value), layer.weight), 0.0f, 1.0f);
}

float PostProcessVolumeComponent::GetCameraWeight(const Vector3& volumeCenter, const Vector3& camera) const
{
    if (unbound)
        return 1.0f;
    const Vector3 delta = camera - volumeCenter;
    // Distance from the camera to the box (0 inside).
    const float dx = std::max(std::fabs(delta.x) - std::fabs(size.x) * 0.5f, 0.0f);
    const float dy = std::max(std::fabs(delta.y) - std::fabs(size.y) * 0.5f, 0.0f);
    const float dz = std::max(std::fabs(delta.z) - std::fabs(size.z) * 0.5f, 0.0f);
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (distance <= 0.0f)
        return 1.0f;
    if (distance >= blendDistance)
        return 0.0f;
    return 1.0f - distance / blendDistance;
}

void RegisterPostProcessVolumeSystems(SystemScheduler& systems)
{
    systems.Add({ "PostProcessVolumes", SystemPhase::RenderSync, [](EcsWorld& ecs, const SystemContext& context)
        {
            GameContext* game = context.game;
            if (!game || !game->scene || !game->mainCamera)
                return;
            const Vector3 camera = CameraGetPosition(*game->mainCamera);
            for (auto [entity, transform, volume] : ecs.Query<const TransformComponent, const PostProcessVolumeComponent>())
            {
                if (!volume.active || volume.layer.overrides == 0)
                    continue;
                const float weight = volume.layer.weight * volume.GetCameraWeight(transform.position, camera);
                if (weight <= 0.0f)
                    continue;
                PostProcessLayer submitted = volume.layer;
                submitted.weight = weight;
                game->scene->SubmitPostProcessLayer(submitted);
            }
        },
        { "ActiveCamera" } });
}
