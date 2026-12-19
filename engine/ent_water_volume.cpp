#include "ent_water_volume.h"
#include <algorithm>
#include <cmath>
#include "asset_system.h"
#include "audio_system.h"
#include "entity_components.h"
#include "entity_world.h"
#include "game_context.h"
#include "map_file.h"
#include "particle_world.h"
#include "text_parse_utils.h"

namespace
{
    constexpr const char* kDefaultWaterMaterial = "engine/materials/water.mat";
    constexpr int kMaxSurfaceCells = 256;
    constexpr float kReferenceSpeed = 5.0f;
}

MeshData BuildWaterSurfaceMesh(const Vector3& boxSize, float spacing)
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

bool WaterVolumeComponent::ApplyKey(std::string_view name, const std::string& value)
{
    if (name == "Size")
        size = textparse::ParseVector3(value, size);
    else if (name == "Density")
        desc.density = std::max(textparse::ParseFloat(value, desc.density), 0.0f);
    else if (name == "LinearDrag")
        desc.linearDrag = std::max(textparse::ParseFloat(value, desc.linearDrag), 0.0f);
    else if (name == "AngularDrag")
        desc.angularDrag = std::max(textparse::ParseFloat(value, desc.angularDrag), 0.0f);
    else if (name == "Flow")
        desc.flow = ConvertMapDirection(textparse::ParseVector3(value, {}));
    else if (name == "WaveHeight")
        desc.waveHeight = std::max(textparse::ParseFloat(value, desc.waveHeight), 0.0f);
    else if (name == "WaveLength")
        desc.waveLength = std::max(textparse::ParseFloat(value, desc.waveLength), 0.01f);
    else if (name == "WaveSpeed")
        desc.waveSpeed = textparse::ParseFloat(value, desc.waveSpeed);
    else if (name == "WaveDirection")
    {
        const float radians = textparse::ParseFloat(value, 0.0f) * 3.14159265f / 180.0f;
        desc.waveDirection = ConvertMapDirection({ std::cos(radians), std::sin(radians), 0.0f });
    }
    else if (name == "Visible")
        visible = textparse::ParseBool(value, visible);
    else if (name == "DrawBrushes")
        drawBrushes = textparse::ParseBool(value, drawBrushes);
    else if (name == "SurfaceDetail")
        surfaceDetail = std::max(textparse::ParseFloat(value, surfaceDetail), 0.02f);
    else if (name == "RippleStrength")
        rippleStrength = std::max(textparse::ParseFloat(value, rippleStrength), 0.0f);
    else if (name == "RippleWavelength")
        rippleShape.wavelength = std::max(textparse::ParseFloat(value, rippleShape.wavelength), 0.02f);
    else if (name == "RippleSpeed")
        rippleShape.speed = std::max(textparse::ParseFloat(value, rippleShape.speed), 0.0f);
    else if (name == "RippleLifetime")
        rippleShape.lifetime = std::max(textparse::ParseFloat(value, rippleShape.lifetime), 0.05f);
    else if (name == "Refraction")
        look.refraction = std::max(textparse::ParseFloat(value, look.refraction), 0.0f);
    else if (name == "Clarity")
        look.clarity = std::max(textparse::ParseFloat(value, look.clarity), 0.05f);
    else if (name == "Caustics")
        look.caustics = std::max(textparse::ParseFloat(value, look.caustics), 0.0f);
    else if (name == "ShoreFoam")
        look.shoreFoam = std::max(textparse::ParseFloat(value, look.shoreFoam), 0.0f);
    else if (name == "SplashEffect")
        effects.splash = textparse::ParseString(value);
    else if (name == "ExitEffect")
        effects.exit = textparse::ParseString(value);
    else if (name == "WakeEffect")
        effects.wake = textparse::ParseString(value);
    else if (name == "SplashSound")
        effects.sound = textparse::ParseString(value);
    else if (name == "SplashMinSpeed")
        effects.minSpeed = std::max(textparse::ParseFloat(value, effects.minSpeed), 0.0f);
    else if (name == "SplashScale")
        effects.scale = std::max(textparse::ParseFloat(value, effects.scale), 0.0f);
    else if (name == "StartDisabled")
        enabled = !textparse::ParseBool(value, !enabled);
    else
        return false;
    return true;
}

void WaterVolumeComponent::OnSpawn(const EntityContext& context)
{
    GameContext* game = context.game;
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (!game || !transform)
        return;
    const MapGeometryComponent* map = context.Get<MapGeometryComponent>();
    if (game->scene)
    {
        if (map)
        {
            for (const MapEntityGeometry::Mesh& mesh : map->geometry.meshes)
            {
                SceneObject object = {};
                object.mesh = mesh.mesh;
                object.material = mesh.material;
                object.transform.position = transform->position;
                object.transform.scale = { 1.0f, 1.0f, 1.0f };
                object.occluder = OccluderMode::Never;
                brushObjects.push_back(game->scene->CreateObject(object));
            }
        }
        if (game->assets)
        {
            SceneObject object = {};
            object.mesh = game->assets->CreateMesh(BuildWaterSurfaceMesh(size, surfaceDetail));
            surfaceSize = size;
            surfaceSpacing = surfaceDetail;
            const MaterialHandle brushMaterial = map && !map->geometry.meshes.empty() ? map->geometry.meshes.front().material : 0;
            const MaterialData* brush = brushMaterial ? game->assets->GetMaterial(brushMaterial) : nullptr;
            const bool usable = brush && (brush->shader != 0 || (brush->flags & MaterialFlag_Transparent));
            object.material = usable ? brushMaterial : game->assets->LoadMaterial(kDefaultWaterMaterial);
            object.transform.position = transform->position;
            object.transform.scale = { 1.0f, 1.0f, 1.0f };
            object.occluder = OccluderMode::Never;
            object.receiveDecals = false;
            surfaceObject = game->scene->CreateObject(object);
        }
    }
    if (game->collision)
        water = game->collision->AddWaterVolume(desc);
    Sync(context);
}

void WaterVolumeComponent::OnKeysChanged(const EntityContext& context)
{
    GameContext* game = context.game;
    const bool rebuild = size.x != surfaceSize.x || size.y != surfaceSize.y || size.z != surfaceSize.z || surfaceDetail != surfaceSpacing;
    SceneObject* surface = rebuild && game && game->scene && game->assets ? game->scene->FindObject(surfaceObject) : nullptr;
    if (surface && game->assets->UpdateMesh(surface->mesh, BuildWaterSurfaceMesh(size, surfaceDetail)))
    {
        surfaceSize = size;
        surfaceSpacing = surfaceDetail;
    }
    Sync(context);
}

void WaterVolumeComponent::Sync(const EntityContext& context)
{
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (!transform)
        return;
    const Vector3 half = { std::fabs(size.x) * 0.5f, std::fabs(size.y) * 0.5f, std::fabs(size.z) * 0.5f };
    desc.boundsMin = transform->position - half;
    desc.boundsMax = transform->position + half;
    GameContext* game = context.game;
    if (!game)
        return;
    if (game->collision && water != 0)
    {
        game->collision->SetWaterVolume(water, desc);
        game->collision->SetWaterVolumeActive(water, enabled);
    }
    if (game->scene)
    {
        for (const uint32_t id : brushObjects)
        {
            if (SceneObject* object = game->scene->FindObject(id))
            {
                object->transform.position = transform->position;
                object->active = drawBrushes && visible && enabled;
            }
        }
        if (SceneObject* object = game->scene->FindObject(surfaceObject))
        {
            object->transform.position = transform->position;
            object->active = visible && enabled;
        }
    }
}

void WaterVolumeComponent::SetEnabled(const EntityContext& context, bool value)
{
    enabled = value;
    Sync(context);
}

void WaterVolumeComponent::OnDestroy(const EntityContext& context)
{
    GameContext* game = context.game;
    if (!game)
        return;
    if (game->scene)
    {
        for (const uint32_t id : brushObjects)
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

namespace
{
    struct WaterEvents
    {
        GameContext* game;
        EntityWorld* entities;
        EntityHandle self;
        WaterVolumeComponent& volume;

        void AddRipple(const Vector3& position, float amplitude, float bodySize);
        void Handle(const WaterEvent& event);
    };

    void WaterEvents::AddRipple(const Vector3& position, float amplitude, float bodySize)
    {
        if (!game->scene || volume.rippleStrength <= 0.0f)
            return;
        // The shader matches ripples to this water by the still surface height.
        WaterRipple ripple = volume.rippleShape;
        ripple.position = { position.x, volume.desc.boundsMax.y, position.z };
        ripple.amplitude = amplitude * volume.rippleStrength;
        ripple.wavelength = volume.rippleShape.wavelength * ClampFloat(0.6f + 0.4f * bodySize, 0.5f, 2.0f);
        game->scene->AddWaterRipple(ripple);
        ripple.amplitude *= 0.5f;
        ripple.wavelength *= 0.6f;
        ripple.age = -0.25f;
        game->scene->AddWaterRipple(ripple);
    }

    void WaterEvents::Handle(const WaterEvent& event)
    {
        const float speed = Vector3Length(event.velocity);
        const float bodySize = ClampFloat(event.size, 0.1f, 4.0f);
        const float effectScale = volume.effects.scale * ClampFloat(std::sqrt(speed / kReferenceSpeed) * std::sqrt(bodySize), 0.25f, 4.0f);
        const Vector3 scale = { effectScale, effectScale, effectScale };
        ParticleWorld* particles = game->particles;

        switch (event.type)
        {
        case WaterEventType::Enter:
        {
            const float impact = std::fabs(std::min(event.velocity.y, 0.0f)) + 0.3f * speed;
            AddRipple(event.position, ClampFloat(0.03f * impact * bodySize, 0.004f, 0.25f), bodySize);
            const EntityHandle owner = entities->FindColliderOwner(event.body);
            entities->FireOutput(self, "OnEnterWater", owner);
            if (impact < volume.effects.minSpeed)
                break;
            ++volume.splashCount;
            if (particles && !volume.effects.splash.empty())
                particles->Spawn(volume.effects.splash, event.position, {}, true, scale);
            if (game->audio && !volume.effects.sound.empty())
                game->audio->Play3D(event.position, 1.0f, volume.effects.sound.c_str(), ClampFloat(impact / kReferenceSpeed, 0.2f, 1.0f));
            entities->FireOutput(self, "OnSplash", owner);
            break;
        }
        case WaterEventType::Exit:
            AddRipple(event.position, ClampFloat(0.01f * speed * bodySize, 0.003f, 0.08f), bodySize);
            if (particles && !volume.effects.exit.empty() && speed > 0.5f * volume.effects.minSpeed)
                particles->Spawn(volume.effects.exit, event.position, {}, true, scale);
            entities->FireOutput(self, "OnExitWater", entities->FindColliderOwner(event.body));
            break;
        case WaterEventType::Wake:
        {
            const Vector3 relative = event.velocity - volume.desc.flow;
            const float horizontal = std::sqrt(relative.x * relative.x + relative.z * relative.z);
            WaterRipple ripple = volume.rippleShape;
            ripple.position = { event.position.x, volume.desc.boundsMax.y, event.position.z };
            ripple.amplitude = volume.rippleStrength * ClampFloat(0.03f * (horizontal + std::fabs(relative.y)) * bodySize, 0.004f, 0.06f);
            ripple.lifetime *= 0.6f;
            if (game->scene)
                game->scene->AddWaterRipple(ripple);
            if (particles && !volume.effects.wake.empty() && horizontal > 1.0f)
            {
                const float wakeScale = volume.effects.scale * ClampFloat(std::sqrt(horizontal / kReferenceSpeed * bodySize), 0.25f, 2.0f);
                particles->Spawn(volume.effects.wake, event.position, {}, true, { wakeScale, wakeScale, wakeScale });
            }
            break;
        }
        }
    }
}

void RegisterWaterSystems(SystemScheduler& systems)
{
    systems.Add({ "WaterVolumes", SystemPhase::Update, [](EcsWorld& ecs, const SystemContext& context)
        {
            GameContext* game = context.game;
            if (!game || !game->collision || !game->entities)
                return;
            std::vector<WaterEvent> events;
            for (auto [entity, volume] : ecs.Query<WaterVolumeComponent>())
            {
                if (volume.water == 0)
                    continue;
                game->collision->DrainWaterEvents(volume.water, events);
                if (!volume.enabled)
                    continue;
                WaterEvents handler = { game, game->entities, entity, volume };
                for (const WaterEvent& event : events)
                    handler.Handle(event);
                if (game->scene && volume.visible)
                {
                    WaterSurfaceWaves waves = volume.look;
                    waves.boundsMin = volume.desc.boundsMin;
                    waves.boundsMax = volume.desc.boundsMax;
                    waves.direction = volume.desc.waveDirection;
                    waves.height = volume.desc.waveHeight;
                    waves.length = volume.desc.waveLength;
                    waves.speed = volume.desc.waveSpeed;
                    waves.time = static_cast<float>(game->collision->GetSimulationTime());
                    game->scene->SubmitWaterSurface(waves);
                }
            }
        } });
}
