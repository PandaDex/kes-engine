#include "ent_water_volume.h"
#include <algorithm>
#include <cmath>
#include "asset_system.h"
#include "audio_system.h"
#include "entity_property_utils.h"
#include "game_context.h"
#include "map_file.h"
#include "particle_world.h"

namespace
{
    constexpr const char* kDefaultWaterMaterial = "engine/materials/water.mat";
    constexpr int kMaxSurfaceCells = 256;
    constexpr float kReferenceSpeed = 5.0f;
}

MeshData WaterVolumeEntity::BuildSurfaceMesh(const Vector3& boxSize, float spacing)
{
    const float sx = std::fabs(boxSize.x), sz = std::fabs(boxSize.z);
    spacing = std::max(spacing, 0.02f);
    const int nx = std::clamp(static_cast<int>(std::ceil(sx / spacing)), 1, kMaxSurfaceCells);
    const int nz = std::clamp(static_cast<int>(std::ceil(sz / spacing)), 1, kMaxSurfaceCells);
    const float top = std::fabs(boxSize.y) * 0.5f;

    MeshData mesh;
    mesh.vertices.reserve(static_cast<size_t>((nx + 1) * (nz + 1)));
    for (int z = 0; z <= nz; ++z)
    {
        for (int x = 0; x <= nx; ++x)
        {
            const float u = static_cast<float>(x) / nx, v = static_cast<float>(z) / nz;
            MeshVertex vertex = {};
            vertex.px = (u - 0.5f) * sx;
            vertex.py = top;
            vertex.pz = (v - 0.5f) * sz;
            vertex.ny = 1.0f;
            vertex.u = u * sx;
            vertex.v = v * sz;
            vertex.r = vertex.g = vertex.b = vertex.a = 1.0f;
            mesh.vertices.push_back(vertex);
        }
    }
    mesh.indices.reserve(static_cast<size_t>(nx * nz * 6));
    for (int z = 0; z < nz; ++z)
    {
        for (int x = 0; x < nx; ++x)
        {
            const uint32_t i = static_cast<uint32_t>(z * (nx + 1) + x);
            const uint32_t row = static_cast<uint32_t>(nx + 1);
            mesh.indices.insert(mesh.indices.end(), { i, i + row, i + 1, i + 1, i + row, i + row + 1 });
        }
    }
    return mesh;
}

void WaterVolumeEntity::ApplyMapGeometry(const MapEntityGeometry& mapGeometry)
{
    geometry = mapGeometry;
}

void WaterVolumeEntity::Start()
{
    started = true;
    if (!game)
        return;
    if (game->scene)
    {
        for (const MapEntityGeometry::Mesh& mesh : geometry.meshes)
        {
            SceneObject object = {};
            object.mesh = mesh.mesh;
            object.material = mesh.material;
            object.transform.position = Position;
            object.transform.scale = { 1.0f, 1.0f, 1.0f };
            object.occluder = OccluderMode::Never;
            brushObjects.push_back(game->scene->CreateObject(object));
        }
        if (game->assets)
        {
            SceneObject object = {};
            object.mesh = game->assets->CreateMesh(BuildSurfaceMesh(size, surfaceDetail));
            const MaterialHandle brushMaterial = !geometry.meshes.empty() ? geometry.meshes.front().material : 0;
            const MaterialData* brush = brushMaterial ? game->assets->GetMaterial(brushMaterial) : nullptr;
            const bool usable = brush && (brush->shader != 0 || (brush->flags & MaterialFlag_Transparent));
            object.material = usable ? brushMaterial : game->assets->LoadMaterial(kDefaultWaterMaterial);
            object.transform.position = Position;
            object.transform.scale = { 1.0f, 1.0f, 1.0f };
            object.occluder = OccluderMode::Never;
            object.receiveDecals = false;
            surfaceObject = game->scene->CreateObject(object);
        }
    }
    if (game->collision)
        water = game->collision->AddWaterVolume(desc);
    SyncWater();
}

void WaterVolumeEntity::Update(float dt)
{
    (void)dt;
    if (!game || !game->collision || water == 0)
        return;
    game->collision->DrainWaterEvents(water, events);
    if (!enabled)
        return;
    for (const WaterEvent& event : events)
        HandleEvent(event);

    if (game->scene && visible)
    {
        WaterSurfaceWaves waves = look;
        waves.boundsMin = desc.boundsMin;
        waves.boundsMax = desc.boundsMax;
        waves.direction = desc.waveDirection;
        waves.height = desc.waveHeight;
        waves.length = desc.waveLength;
        waves.speed = desc.waveSpeed;
        waves.time = static_cast<float>(game->collision->GetSimulationTime());
        game->scene->SubmitWaterSurface(waves);
    }
}

void WaterVolumeEntity::HandleEvent(const WaterEvent& event)
{
    const float speed = Vector3Length(event.velocity);
    const float bodySize = ClampFloat(event.size, 0.1f, 4.0f);
    const float effectScale = effects.scale * ClampFloat(std::sqrt(speed / kReferenceSpeed) * std::sqrt(bodySize), 0.25f, 4.0f);
    const Vector3 scale = { effectScale, effectScale, effectScale };
    ParticleWorld* particles = game->particles;

    switch (event.type)
    {
    case WaterEventType::Enter:
    {
        const float impact = std::fabs(std::min(event.velocity.y, 0.0f)) + 0.3f * speed;
        AddRipple(event.position, ClampFloat(0.03f * impact * bodySize, 0.004f, 0.25f), bodySize);
        Entity* owner = FindOwner(event.body);
        FireOutput("OnEnterWater", owner);
        if (impact < effects.minSpeed)
            break;
        ++splashCount;
        if (particles && !effects.splash.empty())
            particles->Spawn(effects.splash, event.position, {}, true, scale);
        if (game->audio && !effects.sound.empty())
            game->audio->Play3D(event.position, 1.0f, effects.sound.c_str(), ClampFloat(impact / kReferenceSpeed, 0.2f, 1.0f));
        FireOutput("OnSplash", owner);
        break;
    }
    case WaterEventType::Exit:
        AddRipple(event.position, ClampFloat(0.01f * speed * bodySize, 0.003f, 0.08f), bodySize);
        if (particles && !effects.exit.empty() && speed > 0.5f * effects.minSpeed)
            particles->Spawn(effects.exit, event.position, {}, true, scale);
        FireOutput("OnExitWater", FindOwner(event.body));
        break;
    case WaterEventType::Wake:
    {
        const Vector3 relative = event.velocity - desc.flow;
        const float horizontal = std::sqrt(relative.x * relative.x + relative.z * relative.z);
        WaterRipple ripple = rippleShape;
        ripple.position = { event.position.x, desc.boundsMax.y, event.position.z };
        ripple.amplitude = rippleStrength * ClampFloat(0.03f * (horizontal + std::fabs(relative.y)) * bodySize, 0.004f, 0.06f);
        ripple.lifetime *= 0.6f;
        if (game->scene)
            game->scene->AddWaterRipple(ripple);
        if (particles && !effects.wake.empty() && horizontal > 1.0f)
        {
            const float wakeScale = effects.scale * ClampFloat(std::sqrt(horizontal / kReferenceSpeed * bodySize), 0.25f, 2.0f);
            particles->Spawn(effects.wake, event.position, {}, true, { wakeScale, wakeScale, wakeScale });
        }
        break;
    }
    }
}

void WaterVolumeEntity::AddRipple(const Vector3& position, float amplitude, float bodySize)
{
    if (!game || !game->scene || rippleStrength <= 0.0f)
        return;
    // The shader matches ripples to this water by the still surface height.
    WaterRipple ripple = rippleShape;
    ripple.position = { position.x, desc.boundsMax.y, position.z };
    ripple.amplitude = amplitude * rippleStrength;
    ripple.wavelength = rippleShape.wavelength * ClampFloat(0.6f + 0.4f * bodySize, 0.5f, 2.0f);
    game->scene->AddWaterRipple(ripple);
    ripple.amplitude *= 0.5f;
    ripple.wavelength *= 0.6f;
    ripple.age = -0.25f;
    game->scene->AddWaterRipple(ripple);
}

Entity* WaterVolumeEntity::FindOwner(ColliderHandle handle) const
{
    Entity* owner = nullptr;
    if (game && game->entities)
    {
        game->entities->ForEachActive([&](Entity& entity)
            {
            if (!owner && entity.OwnsCollider(handle))
                owner = &entity; });
    }
    return owner;
}

void WaterVolumeEntity::SyncWater()
{
    const Vector3 half = { std::fabs(size.x) * 0.5f, std::fabs(size.y) * 0.5f, std::fabs(size.z) * 0.5f };
    desc.boundsMin = Position - half;
    desc.boundsMax = Position + half;
    if (!started || !game)
        return;
    if (game->collision && water != 0)
    {
        game->collision->SetWaterVolume(water, desc);
        game->collision->SetWaterVolumeActive(water, enabled);
    }
    if (game->scene)
    {
        for (uint32_t id : brushObjects)
        {
            if (SceneObject* object = game->scene->FindObject(id))
            {
                object->transform.position = Position;
                object->active = drawBrushes && visible && enabled;
            }
        }
        if (SceneObject* object = game->scene->FindObject(surfaceObject))
        {
            object->transform.position = Position;
            object->active = visible && enabled;
        }
    }
}

void WaterVolumeEntity::Teleport(const Vector3& newPosition)
{
    Entity::Teleport(newPosition);
    SyncWater();
}

bool WaterVolumeEntity::ApplyProperty(const std::string& name, const std::string& value)
{
    if (name == "Size" || name == "Scale")
        size = entityprops::ParseVector3(value, size);
    else if (name == "Density")
        desc.density = std::max(entityprops::ParseFloat(value, desc.density), 0.0f);
    else if (name == "LinearDrag")
        desc.linearDrag = std::max(entityprops::ParseFloat(value, desc.linearDrag), 0.0f);
    else if (name == "AngularDrag")
        desc.angularDrag = std::max(entityprops::ParseFloat(value, desc.angularDrag), 0.0f);
    else if (name == "Flow")
        desc.flow = ConvertMapDirection(entityprops::ParseVector3(value, {}));
    else if (name == "WaveHeight")
        desc.waveHeight = std::max(entityprops::ParseFloat(value, desc.waveHeight), 0.0f);
    else if (name == "WaveLength")
        desc.waveLength = std::max(entityprops::ParseFloat(value, desc.waveLength), 0.01f);
    else if (name == "WaveSpeed")
        desc.waveSpeed = entityprops::ParseFloat(value, desc.waveSpeed);
    else if (name == "WaveDirection")
    {
        const float radians = entityprops::ParseFloat(value, 0.0f) * 3.14159265f / 180.0f;
        desc.waveDirection = ConvertMapDirection({ std::cos(radians), std::sin(radians), 0.0f });
    }
    else if (name == "Visible")
        visible = entityprops::ParseBool(value, visible);
    else if (name == "DrawBrushes")
        drawBrushes = entityprops::ParseBool(value, drawBrushes);
    else if (name == "SurfaceDetail")
        surfaceDetail = std::max(entityprops::ParseFloat(value, surfaceDetail), 0.02f);
    else if (name == "RippleStrength")
        rippleStrength = std::max(entityprops::ParseFloat(value, rippleStrength), 0.0f);
    else if (name == "RippleWavelength")
        rippleShape.wavelength = std::max(entityprops::ParseFloat(value, rippleShape.wavelength), 0.02f);
    else if (name == "RippleSpeed")
        rippleShape.speed = std::max(entityprops::ParseFloat(value, rippleShape.speed), 0.0f);
    else if (name == "RippleLifetime")
        rippleShape.lifetime = std::max(entityprops::ParseFloat(value, rippleShape.lifetime), 0.05f);
    else if (name == "Refraction")
        look.refraction = std::max(entityprops::ParseFloat(value, look.refraction), 0.0f);
    else if (name == "Clarity")
        look.clarity = std::max(entityprops::ParseFloat(value, look.clarity), 0.05f);
    else if (name == "Caustics")
        look.caustics = std::max(entityprops::ParseFloat(value, look.caustics), 0.0f);
    else if (name == "ShoreFoam")
        look.shoreFoam = std::max(entityprops::ParseFloat(value, look.shoreFoam), 0.0f);
    else if (name == "SplashEffect")
        effects.splash = entityprops::ParseString(value);
    else if (name == "ExitEffect")
        effects.exit = entityprops::ParseString(value);
    else if (name == "WakeEffect")
        effects.wake = entityprops::ParseString(value);
    else if (name == "SplashSound")
        effects.sound = entityprops::ParseString(value);
    else if (name == "SplashMinSpeed")
        effects.minSpeed = std::max(entityprops::ParseFloat(value, effects.minSpeed), 0.0f);
    else if (name == "SplashScale")
        effects.scale = std::max(entityprops::ParseFloat(value, effects.scale), 0.0f);
    else if (name == "StartDisabled")
        enabled = !entityprops::ParseBool(value, !enabled);
    else
        return Entity::ApplyProperty(name, value);
    SyncWater();
    return true;
}

void WaterVolumeEntity::OnDestroy()
{
    if (!game)
        return;
    if (game->scene)
    {
        for (uint32_t id : brushObjects)
            game->scene->RemoveObject(id);
        if (surfaceObject != 0)
            game->scene->RemoveObject(surfaceObject);
    }
    if (game->collision && water != 0)
        game->collision->RemoveWaterVolume(water);
    brushObjects.clear();
    surfaceObject = 0;
    water = 0;
}

const MapScriptPorts& WaterVolumeEntity::GetMapScriptPorts() const
{
    static const MapScriptPorts ports = {
        { { "Enable" }, { "Disable" }, { "Toggle" } },
        { { "OnSplash" }, { "OnEnterWater" }, { "OnExitWater" } },
    };
    return ports;
}

bool WaterVolumeEntity::AcceptInput(const std::string& input, const MapScriptCall& call)
{
    (void)call;
    if (input != "Enable" && input != "Disable" && input != "Toggle")
        return false;
    enabled = input == "Enable" || (input == "Toggle" && !enabled);
    SyncWater();
    return true;
}
