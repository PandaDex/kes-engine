#include "ent_brush.h"
#include "asset_system.h"
#include "audio_system.h"
#include "collision_world.h"
#include "entity_world.h"
#include "game_context.h"
#include "scene.h"
#include "text_parse_utils.h"

bool BrushComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "Solid")
        solid = textparse::ParseBool(value, solid);
    else if (key == "Visible")
        visible = textparse::ParseBool(value, visible);
    else
        return false;
    return true;
}

void BrushComponent::OnSpawn(const EntityContext& context)
{
    GameContext* game = context.game;
    TransformComponent* transform = context.Get<TransformComponent>();
    const MapGeometryComponent* map = context.Get<MapGeometryComponent>();
    if (!game || !transform || !map)
        return;
    const MapEntityGeometry& geometry = map->geometry;
    if (game->scene)
    {
        for (const MapEntityGeometry::Mesh& mesh : geometry.meshes)
        {
            SceneObject object = {};
            object.mesh = mesh.mesh;
            object.material = mesh.material;
            object.transform.position = transform->position;
            object.transform.scale = { 1.0f, 1.0f, 1.0f };
            object.active = visible;
            objects.push_back(game->scene->CreateObject(object));
        }
        ApplyOcclusion(context);
    }

    if (game->audio && game->assets && game->audio->IsSpatialAudioActive())
    {
        std::vector<AcousticMesh> meshes;
        for (const MapEntityGeometry::Mesh& mesh : geometry.meshes)
        {
            if (const MeshData* data = game->assets->GetMesh(mesh.mesh))
                meshes.push_back(MakeAcousticMesh(*data, game->assets->GetMaterialPhysics(mesh.material)));
        }
        acoustic = game->audio->AddAcousticInstance(meshes, transform->position, {});
        game->audio->SetAcousticInstanceEnabled(acoustic, visible && solid);
    }
    CreateColliders(context);
}

void BrushComponent::CreateColliders(const EntityContext& context)
{
    GameContext* game = context.game;
    TransformComponent* transform = context.Get<TransformComponent>();
    const MapGeometryComponent* map = context.Get<MapGeometryComponent>();
    if (!game || !transform || !map)
        return;
    const MapEntityGeometry& geometry = map->geometry;
    const RigidBodyComponent* body = context.Get<RigidBodyComponent>();
    dynamic = body && body->IsDynamic();
    bodyRevision = body ? body->revision : 0;

    // Brush geometry already includes the rotation from the editor; a rebuild keeps the simulated one.
    const bool canBuildHulls = game->collision && !geometry.hulls.empty();
    if (canBuildHulls && dynamic && !ownRotation)
    {
        transform->rotation = {};
        ownRotation = true;
    }
    const Vector3 rotation = ownRotation ? transform->rotation : Vector3{};
    const bool rotated = rotation.x != 0.0f || rotation.y != 0.0f || rotation.z != 0.0f;

    if (canBuildHulls && (dynamic || rotated))
    {
        RigidBodyDesc desc = body ? body->desc : RigidBodyComponent::StaticDesc();
        if (!dynamic)
            desc.motion = ColliderMotion::Static;
        desc.position = transform->position;
        desc.rotation = rotation;
        const ColliderHandle handle = game->collision->AddRigidHulls(geometry.hulls, desc);
        game->collision->SetActive(handle, solid);
        colliders.push_back(handle);
    }
    else if (game->collision)
    {
        for (const MapEntityGeometry::Hull& hull : geometry.hulls)
        {
            const ColliderHandle handle = game->collision->AddConvex(transform->position, hull.planes, hull.boundsMin, hull.boundsMax);
            game->collision->SetActive(handle, solid);
            colliders.push_back(handle);
        }
    }
    if (game->entities)
    {
        for (const ColliderHandle handle : colliders)
            game->entities->SetColliderOwner(handle, context.self);
    }
}

void BrushComponent::DestroyColliders(const EntityContext& context)
{
    GameContext* game = context.game;
    for (const ColliderHandle handle : colliders)
    {
        if (game && game->collision)
            game->collision->Remove(handle);
        if (game && game->entities)
            game->entities->ClearColliderOwner(handle);
    }
    colliders.clear();
}

void BrushComponent::ApplyOcclusion(const EntityContext& context)
{
    const OcclusionComponent* occlusion = context.Get<OcclusionComponent>();
    if (!occlusion || !context.game || !context.game->scene)
        return;
    for (const uint32_t id : objects)
    {
        if (SceneObject* object = context.game->scene->FindObject(id))
        {
            object->occluder = occlusion->occluder;
            object->occlusionCulled = occlusion->culled;
        }
    }
}

void BrushComponent::OnKeysChanged(const EntityContext& context)
{
    const RigidBodyComponent* body = context.Get<RigidBodyComponent>();
    if (body && body->revision != bodyRevision)
    {
        DestroyColliders(context);
        CreateColliders(context);
        OnTeleport(context);
    }
    ApplyOcclusion(context);
    SetVisible(context, visible);
    SetSolid(context, solid);
}

void BrushComponent::SyncAcoustics(const EntityContext& context) const
{
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (!context.game || !context.game->audio || acoustic == 0 || !transform)
        return;
    // Static brushes keep their editor rotation in the geometry, like the scene objects.
    context.game->audio->SetAcousticInstanceTransform(acoustic, transform->position, ownRotation ? transform->rotation : Vector3{});
    context.game->audio->SetAcousticInstanceEnabled(acoustic, visible && solid);
}

void BrushComponent::OnTeleport(const EntityContext& context)
{
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (!context.game || !transform)
        return;
    if (context.game->scene)
    {
        for (const uint32_t id : objects)
        {
            if (SceneObject* object = context.game->scene->FindObject(id))
                object->transform.position = transform->position;
        }
    }
    if (context.game->collision)
    {
        for (const ColliderHandle handle : colliders)
            context.game->collision->SetPosition(handle, transform->position);
    }
    SyncAcoustics(context);
}

void BrushComponent::OnDestroy(const EntityContext& context)
{
    GameContext* game = context.game;
    if (!game)
        return;
    if (game->scene)
    {
        for (const uint32_t id : objects)
            game->scene->RemoveObject(id);
    }
    DestroyColliders(context);
    if (game->audio && acoustic != 0)
        game->audio->RemoveAcousticInstance(acoustic);
    acoustic = 0;
    objects.clear();
}

void BrushComponent::SetVisible(const EntityContext& context, bool value)
{
    visible = value;
    if (!context.game || !context.game->scene)
        return;
    for (const uint32_t id : objects)
    {
        if (SceneObject* object = context.game->scene->FindObject(id))
            object->active = visible;
    }
    SyncAcoustics(context);
}

void BrushComponent::SetSolid(const EntityContext& context, bool value)
{
    solid = value;
    if (!context.game || !context.game->collision)
        return;
    for (const ColliderHandle handle : colliders)
        context.game->collision->SetActive(handle, solid);
    SyncAcoustics(context);
}

void BrushComponent::InputEnable(const EntityInput& input)
{
    SetVisible(input.Context(), true);
    SetSolid(input.Context(), true);
}

void BrushComponent::InputDisable(const EntityInput& input)
{
    SetVisible(input.Context(), false);
    SetSolid(input.Context(), false);
}

void BrushComponent::InputToggle(const EntityInput& input)
{
    const bool on = !(visible || solid);
    SetVisible(input.Context(), on);
    SetSolid(input.Context(), on);
}

void RegisterBrushSystems(SystemScheduler& systems)
{
    systems.Add({ "DynamicBrushes", SystemPhase::Transforms, [](EcsWorld& ecs, const SystemContext& context)
        {
            GameContext* game = context.game;
            if (!game || !game->collision || !game->scene)
                return;
            for (auto [entity, transform, brush] : ecs.Query<TransformComponent, const BrushComponent>())
            {
                if (!brush.dynamic || brush.colliders.empty() ||
                    !game->collision->GetBodyPose(brush.colliders.front(), game->fixedStepAlpha, transform.position, transform.rotation))
                    continue;
                for (const uint32_t id : brush.objects)
                {
                    if (SceneObject* object = game->scene->FindObject(id))
                    {
                        object->transform.position = transform.position;
                        object->transform.rotation = transform.rotation;
                    }
                }
                brush.SyncAcoustics({ ecs, game, entity });
            }
        } });
}
