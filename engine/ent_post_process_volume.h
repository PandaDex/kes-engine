#pragma once
#include <string>
#include <string_view>
#include "ecs_reflection.h"
#include "ecs_scheduler.h"
#include "scene.h"

// Unbound volumes apply everywhere; bound ones while the camera is inside the box, fading in over BlendDistance
// meters outside it. Only the settings the map gives a value are overridden.
struct PostProcessVolumeComponent
{
    K_COMPONENT(PostProcessVolume)
    K_KEY(Unbound, boolean, Label = "Unbound (global)", Default = 0, Help = "Applies everywhere, not only inside the volume.", Aliases = "Global")
    K_KEY(BlendDistance, float, Label = "Blend distance (m)", Default = 0, Help = "Fades in over this distance outside the volume.")
    K_KEY(Priority, integer, Label = "Priority", Default = 0, Help = "Higher priorities are applied over lower ones.")
    K_KEY(Weight, float, Label = "Weight", Default = 1, Help = "0-1, how much of the volume's settings is blended in.")
    K_KEY(Active, boolean, Label = "Active", Default = 1, Aliases = "Enabled")
    K_KEY(ExposureCompensation, float, Label = "Exposure compensation (EV)", Default = "", Help = "Empty = not overridden (same for every setting below).")
    K_KEY(AutoExposure, choices, Label = "Auto exposure", Default = "",
        Choices = { "" : "Not overridden", "1" : "On", "0" : "Off (manual exposure)" })
    K_KEY(AutoExposureMin, float, Label = "Auto exposure min (EV)", Default = "", Help = "Darkest average log2 luminance the eye adapts to (engine default -5).")
    K_KEY(AutoExposureMax, float, Label = "Auto exposure max (EV)", Default = "", Help = "Brightest average log2 luminance the eye adapts to (engine default 3).")
    K_KEY(AdaptationSpeedUp, float, Label = "Adaptation speed, to brighter", Default = "", Help = "Engine default 3.")
    K_KEY(AdaptationSpeedDown, float, Label = "Adaptation speed, to darker", Default = "", Help = "Engine default 1.")
    K_KEY(BloomIntensity, float, Label = "Bloom intensity", Default = "", Help = "0 = off (engine default 0.05).")
    K_KEY(BloomRadius, float, Label = "Bloom radius", Default = "", Help = "Engine default 1.")
    K_KEY(VignetteIntensity, float, Label = "Vignette intensity", Default = "", Help = "0 = off, 1 = strong (engine default 0).")
    K_KEY(VignetteSmoothness, float, Label = "Vignette smoothness", Default = "", Help = "0-1 (engine default 0.5).")
    K_KEY(VignetteColor, vector, Label = "Vignette color", Default = "", Help = "Engine default 0 0 0.")
    K_KEY(Tonemapper, choices, Label = "Tonemapper", Default = "",
        Choices = { "" : "Not overridden", "0" : "ACES", "1" : "AgX", "2" : "Neutral (Khronos PBR)", "3" : "Reinhard", "4" : "None (clamp)" })
    K_KEY(Temperature, float, Label = "White balance temperature", Default = "", Help = "-1 cooler .. 1 warmer (engine default 0).")
    K_KEY(Tint, float, Label = "White balance tint", Default = "", Help = "-1 green .. 1 magenta (engine default 0).")
    K_KEY(Saturation, float, Label = "Saturation", Default = "", Help = "Engine default 1.")
    K_KEY(Contrast, float, Label = "Contrast", Default = "", Help = "Engine default 1.")
    K_KEY(ColorFilter, vector, Label = "Color filter", Default = "", Help = "Engine default 1 1 1.")
    K_KEY(Lift, vector, Label = "Lift (shadows)", Default = "", Help = "-1..1 per channel (engine default 0 0 0).")
    K_KEY(Gamma, vector, Label = "Gamma (midtones)", Default = "", Help = "Engine default 1 1 1.")
    K_KEY(Gain, vector, Label = "Gain (highlights)", Default = "", Help = "Engine default 1 1 1.")
    K_KEY(Sharpen, float, Label = "Sharpen", Default = "", Help = "0-1, contrast adaptive sharpening (engine default 0).")
    K_KEY(AmbientOcclusionIntensity, float, Label = "Ambient occlusion intensity", Default = "", Help = "0 = off (engine default 1).")
    K_KEY(AmbientOcclusionRadius, float, Label = "Ambient occlusion radius (m)", Default = "", Help = "Engine default 0.5.")
    K_KEY(ContactShadowLength, float, Label = "Contact shadow length (m)", Default = "", Help = "Sun only, 0 = off (engine default 0.3).")
    K_KEY(ReflectionIntensity, float, Label = "Screen-space reflections", Default = "", Help = "0 = off, 1 = full (engine default 1).")
    K_KEY(ReflectionMaxRoughness, float, Label = "Reflection max roughness", Default = "", Help = "Engine default 0.5.")
    K_KEY(ReflectionMaxDistance, float, Label = "Reflection max distance (m)", Default = "", Help = "Engine default 30.")
    K_KEY(DepthOfFieldFocusDistance, float, Label = "Depth of field focus distance (m)", Default = "", Help = "Engine default 10.")
    K_KEY(DepthOfFieldFocusRange, float, Label = "Depth of field focus range (m)", Default = "", Help = "Distance from the focus to full blur (engine default 10).")
    K_KEY(DepthOfFieldMaxBlur, float, Label = "Depth of field max blur", Default = "", Help = "Percent of the screen height, 0 = off (engine default 0).")
    K_KEY(MotionBlurIntensity, float, Label = "Motion blur", Default = "", Help = "Camera motion blur, 0 = off, 1 = a full frame (engine default 0).")
    K_KEY(Size, vector, Hidden = 1, Aliases = "Scale")
    K_INPUT(Enable, Help = "Turn the volume on.")
    K_INPUT(Disable, Help = "Turn the volume off.")
    K_INPUT(Toggle, Help = "Toggle the volume.")
    K_INPUT(SetWeight, float, Help = "Set the weight (0-1).")

    Vector3 size = { 1.0f, 1.0f, 1.0f };
    bool unbound = false;
    float blendDistance = 0.0f;
    bool active = true;
    PostProcessLayer layer = { {}, 0u, 0, 1.0f };

    bool ApplyKey(std::string_view key, const std::string& value);
    void InputEnable(const EntityInput&) { active = true; }
    void InputDisable(const EntityInput&) { active = false; }
    void InputToggle(const EntityInput&) { active = !active; }
    void InputSetWeight(const EntityInput& input);
    float GetCameraWeight(const Vector3& volumeCenter, const Vector3& camera) const;
};

K_ENTITY(Solid, Name = "PostProcessVolumeEntity", Bases = "Targetname, Kill", Color = "200 170 120",
    Description = "Camera post processing (exposure, bloom, vignette, grading, sharpening) while the camera is inside the volume, or everywhere when unbound. Only the settings given a value are overridden.",
    Components = "PostProcessVolume")

void RegisterPostProcessVolumeSystems(SystemScheduler& systems);
