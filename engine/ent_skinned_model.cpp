#include "ent_skinned_model.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include "animation_clip.h"
#include "animation_pose.h"
#include "asset_system.h"
#include "entity_world.h"
#include "game_context.h"
#include "logger.h"
#include "render_common.h"
#include "scene.h"
#include "profiler.h"
#include "text_parse_utils.h"

void ModelComponent::OnSpawn(const EntityContext& context)
{
    game = context.game;
    world = &context.world;
    self = context.self;
    if (const RigidBodyComponent* rigidBody = context.Get<RigidBodyComponent>())
    {
        body = rigidBody->desc;
        bodyRevision = rigidBody->revision;
    }
    if (const OcclusionComponent* occlusion = context.Get<OcclusionComponent>())
    {
        occluder = occlusion->occluder;
        occlusionCulled = occlusion->culled;
    }
    collidersStale = false;
    if (!game || !game->scene)
        return;

    SceneObject object = {};
    object.transform.position = Pos();
    object.transform.rotation = Rot();
    object.transform.scale = scale;

    if (game->assets)
    {
        RefreshAssetHandles();
        object.mesh = meshHandle;
        object.model = modelHandle;
        object.material = materialHandle;
        object.slotMaterials = slotMaterialHandles;
        object.occluder = occluder;
        object.occlusionCulled = occlusionCulled;

        if (!IsAnimBlendTreePath(animationGraphPath))
        {
            if (const AnimationGraphData* graph = ResolveAnimationGraph())
                InitializeAnimatorGraphInstance(*graph, animator);
        }
    }

    objectId = game->scene->CreateObject(object);
    if (game->assets)
        CreateChildParts(modelHandle, -1, 0);
    childPartsModel = modelHandle;
    CreateCollider();
    SyncSceneObject(0.0f);
}

namespace
{
    // Slot handles for a model: override (by slot name) > the slot's .mdl material > 0 (the object's material).
    void ResolveSlotMaterials(AssetSystem& assets, const KModelData* model,
        const std::vector<std::pair<std::string, std::string>>& overrides, std::vector<MaterialHandle>& out)
    {
        out.clear();
        if (!model)
            return;
        out.resize(model->materials.size(), 0);
        for (size_t slot = 0; slot < model->materials.size(); ++slot)
        {
            const KModelMaterial& material = model->materials[slot];
            const std::string* path = material.materialPath.empty() ? nullptr : &material.materialPath;
            for (const auto& entry : overrides)
            {
                if (entry.first == material.name)
                    path = &entry.second;
            }
            if (path && !path->empty())
                out[slot] = assets.LoadMaterial(path->c_str());
        }
    }

    // Collider placed by `matrix` (model space, from BuildBoneAttachmentMatrix with unit scale),
    // then scaled by the entity. The shape's centre and rotation are its pose in entity space.
    RigidShape MakeModelShape(const KModelCollider& source, const float matrix[16], const Vector3& scale)
    {
        float position[3], rotation[4], boneScale[3];
        DecomposeMatrix(matrix, position, rotation, boneScale);
        const float boneSize = (boneScale[0] + boneScale[1] + boneScale[2]) / 3.0f;
        const float sizeScale = std::max({ std::fabs(scale.x), std::fabs(scale.y), std::fabs(scale.z) });

        RigidShape shape;
        shape.type = source.shape == KModelColliderShape::Sphere ? ColliderType::Sphere
            : source.shape == KModelColliderShape::Capsule       ? ColliderType::Capsule
                                                                 : ColliderType::Box;
        shape.center = { position[0] * scale.x, position[1] * scale.y, position[2] * scale.z };
        std::copy(rotation, rotation + 4, shape.rotation);
        shape.halfExtents = { source.halfExtents[0] * boneScale[0] * std::fabs(scale.x),
            source.halfExtents[1] * boneScale[1] * std::fabs(scale.y),
            source.halfExtents[2] * boneScale[2] * std::fabs(scale.z) };
        shape.radius = source.radius * boneSize * sizeScale;
        shape.halfHeight = source.halfHeight * boneSize * sizeScale;
        return shape;
    }
}

namespace
{
    void MulQuat(const float a[4], const float b[4], float out[4])
    {
        const float r[4] = { a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2] };
        std::copy(r, r + 4, out);
    }

    void QuatFromZTo(Vector3 direction, float out[4])
    {
        direction = Vector3Normalize(direction);
        const float d = direction.z;
        if (d < -0.9999f)
        {
            out[0] = 1.0f;
            out[1] = out[2] = out[3] = 0.0f;
            return;
        }
        float q[4] = { -direction.y, direction.x, 0.0f, 1.0f + d };
        const float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[3] * q[3]);
        for (int i = 0; i < 4; ++i)
            out[i] = q[i] / length;
    }

    Vector3 MatrixOrigin(const float* m)
    {
        return { m[12], m[13], m[14] };
    }

    Vector3 TransformPoint(const float m[16], const Vector3& p)
    {
        return { p.x * m[0] + p.y * m[4] + p.z * m[8] + m[12], p.x * m[1] + p.y * m[5] + p.z * m[9] + m[13],
            p.x * m[2] + p.y * m[6] + p.z * m[10] + m[14] };
    }

    int32_t ColliderNode(const KModelData& model, const KModelCollider& collider)
    {
        if (collider.boneIndex < 0 || collider.boneIndex >= (int32_t)model.bones.size())
            return -1;
        const int32_t node = model.bones[(size_t)collider.boneIndex].nodeIndex;
        return node >= 0 && node < (int32_t)model.nodes.size() ? node : -1;
    }
}

void ModelComponent::CreateModelColliders(const KModelData& model)
{
    std::vector<AnimationTransform> bindPose;
    std::vector<float> worldMatrices;
    BuildAnimationBindPose(model, bindPose);
    BuildAnimationWorldMatrices(model, bindPose, worldMatrices);

    const bool followBones = body.motion != ColliderMotion::Dynamic && !model.bones.empty();
    const float unitScale[3] = { 1.0f, 1.0f, 1.0f };
    std::vector<RigidShape> rootShapes;
    for (size_t index = 0; index < model.colliders.size(); ++index)
    {
        const KModelCollider& source = model.colliders[index];
        float matrix[16];
        BuildBoneAttachmentMatrix(model, worldMatrices, source.boneIndex, source.center, source.rotation, unitScale, matrix);
        RigidShape shape = MakeModelShape(source, matrix, scale);
        if (!followBones || source.boneIndex < 0)
        {
            rootShapes.push_back(shape);
            continue;
        }

        // Its own kinematic body, with the shape at the body origin; the body carries the pose.
        const Vector3 localPosition = shape.center;
        float localRotation[4];
        std::copy(shape.rotation, shape.rotation + 4, localRotation);
        shape.center = {};
        shape.rotation[0] = shape.rotation[1] = shape.rotation[2] = 0.0f;
        shape.rotation[3] = 1.0f;

        RigidBodyDesc desc = body;
        desc.motion = ColliderMotion::Kinematic;
        desc.position = Pos();
        desc.rotation = Rot();
        const ColliderHandle handle = game->collision->AddRigidShapes({ shape }, desc);
        if (handle == 0)
            continue;
        game->collision->SetTargetPose(handle, Pos(), Rot(), localPosition, localRotation, 0.0f);
        boneColliders.push_back({ handle, index });
    }

    if (!rootShapes.empty())
    {
        body.position = Pos();
        body.rotation = Rot();
        collider = game->collision->AddRigidShapes(rootShapes, body);
    }
}

void ModelComponent::UpdateBoneColliders(const KModelData& model, const std::vector<AnimationTransform>& pose, float dt)
{
    if (boneColliders.empty() || !game || !game->collision)
        return;
    BuildAnimationWorldMatrices(model, pose, boneWorldScratch);
    const float unitScale[3] = { 1.0f, 1.0f, 1.0f };
    for (BoneCollider& bone : boneColliders)
    {
        if (bone.colliderIndex >= model.colliders.size())
            continue;
        const KModelCollider& source = model.colliders[bone.colliderIndex];
        float matrix[16];
        BuildBoneAttachmentMatrix(model, boneWorldScratch, source.boneIndex, source.center, source.rotation, unitScale, matrix);
        const RigidShape placed = MakeModelShape(source, matrix, scale);
        bone.targetPosition = placed.center;
        std::copy(placed.rotation, placed.rotation + 4, bone.targetRotation);
        bone.hasTarget = true;
        if (dt <= 0.0f)
            game->collision->SetTargetPose(bone.handle, Pos(), Rot(), placed.center, placed.rotation, 0.0f);
    }
}

// Re-aimed every physics step: a velocity set once per frame overshoots when a frame runs several steps or none.
void ModelComponent::FixedUpdate(float fixedDt)
{
    if (!world || ragdollActive || !game || !game->collision)
        return;
    for (const BoneCollider& bone : boneColliders)
    {
        if (bone.hasTarget)
            game->collision->SetTargetPose(bone.handle, Pos(), Rot(), bone.targetPosition, bone.targetRotation, fixedDt);
    }
}

void ModelComponent::StartRagdoll(const KModelData& model, const AnimRagdollSettings& settings)
{
    const bool anyBody = std::any_of(boneColliders.begin(), boneColliders.end(), [&](const BoneCollider& bone)
        { return bone.colliderIndex < model.colliders.size(); });
    if (!anyBody || !game || !game->collision)
    {
        if (!ragdollWarned)
            EngineLogf("Ragdoll node on %s does nothing: the model has no bone colliders.", modelPath.c_str());
        ragdollWarned = true;
        return;
    }
    CollisionWorld& physics = *game->collision;
    const size_t nodeCount = model.nodes.size();
    if (settings.startPose && settings.startPose->size() == nodeCount)
        ragdollBasePose = *settings.startPose;
    else
        BuildAnimationBindPose(model, ragdollBasePose);
    ragdollPose = ragdollBasePose;

    UpdateBoneColliders(model, ragdollBasePose, 0.0f);
    if (collider != 0)
        physics.SetActive(collider, false);

    const float unitScale[3] = { 1.0f, 1.0f, 1.0f };
    BuildAnimationWorldMatrices(model, ragdollBasePose, boneWorldScratch);
    ragdollNodeBody.assign(nodeCount, -1);
    const int group = physics.AllocateCollisionGroup();
    for (size_t i = 0; i < boneColliders.size(); ++i)
    {
        BoneCollider& bone = boneColliders[i];
        if (bone.colliderIndex >= model.colliders.size())
            continue;
        const KModelCollider& source = model.colliders[bone.colliderIndex];
        float attach[16], position[3], rotation[4];
        BuildBoneAttachmentMatrix(model, boneWorldScratch, source.boneIndex, source.center, source.rotation, unitScale, attach);
        DecomposeMatrix(attach, position, rotation, bone.attachScale);

        physics.SetCollisionGroup(bone.handle, group);
        physics.SetMotion(bone.handle, ColliderMotion::Dynamic);
        physics.SetDamping(bone.handle, body.linearDamping, std::max(body.angularDamping, settings.damping));
        const int32_t node = ColliderNode(model, source);
        if (node < 0)
            continue;
        if (ragdollNodeBody[(size_t)node] < 0)
            ragdollNodeBody[(size_t)node] = (int32_t)i;
        else
            ragdollJoints.push_back(physics.AddWeldJoint(boneColliders[(size_t)ragdollNodeBody[(size_t)node]].handle, bone.handle));
    }

    // Joint frames come from the bind pose, so the limits are around the rest pose, not the start pose.
    std::vector<float> bindWorld;
    BuildBindPoseWorldMatrices(model, bindWorld);
    const render::Matrix4 entity = render::TransformToMatrix({ Pos(), Rot(), { 1.0f, 1.0f, 1.0f } });
    const auto bindShape = [&](int32_t bodyIndex)
    {
        const KModelCollider& source = model.colliders[boneColliders[(size_t)bodyIndex].colliderIndex];
        float attach[16];
        BuildBoneAttachmentMatrix(model, bindWorld, source.boneIndex, source.center, source.rotation, unitScale, attach);
        return MakeModelShape(source, attach, scale);
    };
    const auto scaled = [&](const Vector3& p)
    { return Vector3{ p.x * scale.x, p.y * scale.y, p.z * scale.z }; };

    for (size_t node = 0; node < nodeCount; ++node)
    {
        const int32_t child = ragdollNodeBody[node];
        if (child < 0)
            continue;
        int32_t parentBody = -1;
        size_t guard = 0;
        for (int32_t walk = model.nodes[node].parentIndex; walk >= 0 && walk < (int32_t)nodeCount && guard++ <= nodeCount;
            walk = model.nodes[(size_t)walk].parentIndex)
        {
            if (ragdollNodeBody[(size_t)walk] >= 0)
            {
                parentBody = ragdollNodeBody[(size_t)walk];
                break;
            }
        }
        if (parentBody < 0)
            continue;

        const RigidShape parentShape = bindShape(parentBody);
        const RigidShape childShape = bindShape(child);
        const Vector3 pivot = scaled(MatrixOrigin(bindWorld.data() + node * 16));
        Vector3 direction = childShape.center - pivot;
        if (Vector3LengthSq(direction) < 1e-8f)
            direction = pivot - parentShape.center;
        if (Vector3LengthSq(direction) < 1e-8f)
            direction = { 0.0f, 1.0f, 0.0f };
        float frame[4];
        QuatFromZTo(direction, frame);

        BallJointDesc desc;
        const float inverseParent[4] = { -parentShape.rotation[0], -parentShape.rotation[1], -parentShape.rotation[2], parentShape.rotation[3] };
        const float inverseChild[4] = { -childShape.rotation[0], -childShape.rotation[1], -childShape.rotation[2], childShape.rotation[3] };
        MulQuat(inverseParent, frame, desc.frameA);
        MulQuat(inverseChild, frame, desc.frameB);
        desc.pivot = TransformPoint(entity.m, scaled(MatrixOrigin(boneWorldScratch.data() + node * 16)));
        desc.coneAngle = settings.coneAngle;
        desc.twistLower = -settings.twistAngle;
        desc.twistUpper = settings.twistAngle;
        ragdollJoints.push_back(physics.AddBallJoint(boneColliders[(size_t)parentBody].handle, boneColliders[(size_t)child].handle, desc));
    }
    ragdollModel = modelHandle;
    ragdollActive = true;
}

void ModelComponent::StopRagdoll()
{
    if (!ragdollActive)
        return;
    ragdollActive = false;
    snapBoneColliders = true;
    ragdollNodeBody.clear();
    if (!game || !game->collision)
        return;
    CollisionWorld& physics = *game->collision;
    for (JointHandle joint : ragdollJoints)
        physics.RemoveJoint(joint);
    ragdollJoints.clear();
    for (const BoneCollider& bone : boneColliders)
    {
        physics.SetMotion(bone.handle, ColliderMotion::Kinematic);
        physics.SetCollisionGroup(bone.handle, 0);
        physics.SetDamping(bone.handle, body.linearDamping, body.angularDamping);
    }
    if (collider != 0)
        physics.SetActive(collider, true);
}

bool ModelComponent::BuildRagdollPose(const KModelData& model)
{
    const size_t nodeCount = model.nodes.size();
    if (!game || !game->collision || ragdollModel != modelHandle || ragdollBasePose.size() != nodeCount ||
        ragdollNodeBody.size() != nodeCount)
        return false;

    const render::Matrix4 entity = render::TransformToMatrix({ Pos(), Rot(), { 1.0f, 1.0f, 1.0f } });
    float inverseEntity[16];
    if (!render::InvertMatrix(entity.m, inverseEntity))
        return false;

    const float one[3] = { 1.0f, 1.0f, 1.0f };
    std::vector<float>& nodeWorld = boneWorldScratch;
    nodeWorld.assign(nodeCount * 16, 0.0f);
    std::vector<uint8_t> done(nodeCount, 0);
    ragdollPose = ragdollBasePose;

    // Parents are usually stored first; the loop repeats for files where they aren't.
    for (size_t pass = 0; pass < nodeCount; ++pass)
    {
        bool progressed = false;
        for (size_t node = 0; node < nodeCount; ++node)
        {
            const int32_t parent = model.nodes[node].parentIndex;
            const bool hasParent = parent >= 0 && parent < (int32_t)nodeCount;
            if (done[node] || (hasParent && !done[(size_t)parent]))
                continue;
            float* out = nodeWorld.data() + node * 16;
            AnimationTransform& local = ragdollPose[node];
            float localMatrix[16];
            const int32_t bodyIndex = ragdollNodeBody[node];
            Vector3 position;
            float rotation[4];
            if (bodyIndex >= 0 && boneColliders[(size_t)bodyIndex].colliderIndex < model.colliders.size() &&
                game->collision->GetBodyTransform(boneColliders[(size_t)bodyIndex].handle, game->fixedStepAlpha, position, rotation))
            {
                const BoneCollider& bone = boneColliders[(size_t)bodyIndex];
                const KModelCollider& source = model.colliders[bone.colliderIndex];
                const float bodyPosition[3] = { position.x, position.y, position.z };
                float bodyWorld[16], bodyEntity[16];
                BuildTransformMatrix(bodyPosition, rotation, one, bodyWorld);
                MultiplyMatrices(bodyWorld, inverseEntity, bodyEntity);
                float entityPosition[3], entityRotation[4], ignored[3];
                DecomposeMatrix(bodyEntity, entityPosition, entityRotation, ignored);
                const float modelPosition[3] = { std::fabs(scale.x) > 1e-6f ? entityPosition[0] / scale.x : 0.0f,
                    std::fabs(scale.y) > 1e-6f ? entityPosition[1] / scale.y : 0.0f,
                    std::fabs(scale.z) > 1e-6f ? entityPosition[2] / scale.z : 0.0f };
                float attach[16], colliderMatrix[16], inverseCollider[16];
                BuildTransformMatrix(modelPosition, entityRotation, bone.attachScale, attach);
                BuildTransformMatrix(source.center, source.rotation, one, colliderMatrix);
                render::InvertMatrix(colliderMatrix, inverseCollider);
                MultiplyMatrices(inverseCollider, attach, out);

                float inverseParent[16];
                if (hasParent && render::InvertMatrix(nodeWorld.data() + (size_t)parent * 16, inverseParent))
                    MultiplyMatrices(out, inverseParent, localMatrix);
                else
                    std::copy(out, out + 16, localMatrix);
                float scaleOut[3];
                DecomposeMatrix(localMatrix, local.translation, local.rotation, scaleOut);
            }
            else
            {
                BuildTransformMatrix(local.translation, local.rotation, local.scale, localMatrix);
                if (hasParent)
                    MultiplyMatrices(localMatrix, nodeWorld.data() + (size_t)parent * 16, out);
                else
                    std::copy(localMatrix, localMatrix + 16, out);
            }
            done[node] = 1;
            progressed = true;
        }
        if (!progressed)
            break;
    }
    return true;
}

void ModelComponent::CreateCollider()
{
    CreateColliderShapes();
    if (game && game->entities)
    {
        game->entities->SetColliderOwner(collider, self);
        for (const BoneCollider& bone : boneColliders)
            game->entities->SetColliderOwner(bone.handle, self);
    }
}

void ModelComponent::CreateColliderShapes()
{
    if (!game->collision)
        return;
    if (colliderShape.empty())
    {
        const KModelData* model = game->assets ? game->assets->GetModel(modelHandle) : nullptr;
        if (model && !model->colliders.empty())
            CreateModelColliders(*model);
        return;
    }
    const MeshData* mesh = game->assets ? game->assets->GetMesh(meshHandle) : nullptr;
    if (!mesh || mesh->vertices.empty())
    {
        EngineLogf("Model %s has no mesh to fit a collider to.", modelPath.c_str());
        return;
    }

    Vector3 minV = { FLT_MAX, FLT_MAX, FLT_MAX };
    Vector3 maxV = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (const MeshVertex& vertex : mesh->vertices)
    {
        minV = { std::min(minV.x, vertex.px), std::min(minV.y, vertex.py), std::min(minV.z, vertex.pz) };
        maxV = { std::max(maxV.x, vertex.px), std::max(maxV.y, vertex.py), std::max(maxV.z, vertex.pz) };
    }
    const Vector3 center = (minV + maxV) * 0.5f;
    const Vector3 offset = { center.x * scale.x, center.y * scale.y, center.z * scale.z };
    const Vector3 half = { (maxV.x - minV.x) * 0.5f * std::fabs(scale.x), (maxV.y - minV.y) * 0.5f * std::fabs(scale.y),
        (maxV.z - minV.z) * 0.5f * std::fabs(scale.z) };

    body.position = Pos();
    body.rotation = Rot();
    if (colliderShape == "Sphere")
        collider = game->collision->AddRigidSphere(std::max({ half.x, half.y, half.z }), offset, body);
    else if (colliderShape == "Box")
        collider = game->collision->AddRigidBox(half, offset, body);
    else
        EngineLogf("Unknown collider \"%s\" on %s; use Box or Sphere.", colliderShape.c_str(), modelPath.c_str());
}

void ModelComponent::Update(float dt)
{
    if (!world)
        return;
    if (collider != 0 && body.motion == ColliderMotion::Dynamic && game && game->collision)
        game->collision->GetBodyPose(collider, game->fixedStepAlpha, Pos(), Rot());
    SyncSceneObject(dt);
}

void ModelComponent::OnTeleport(const EntityContext&)
{
    if (!world)
        return;
    if (ragdollActive && game && game->collision && game->scene)
    {
        if (const SceneObject* object = game->scene->FindObject(objectId))
        {
            const Vector3 delta = Pos() - object->transform.position;
            for (const BoneCollider& bone : boneColliders)
                game->collision->SetPosition(bone.handle, game->collision->GetWorldPosition(bone.handle) + delta);
        }
    }
    if (collider != 0 && game && game->collision)
        game->collision->SetPosition(collider, Pos());
    SyncSceneObject(0.0f); // a zero step teleports the bone colliders
}

bool ModelComponent::ApplyKey(std::string_view key, const std::string& value)
{
    if (key == "Model")
        SetModelPath(textparse::ParseString(value));
    else if (key == "Material")
        SetMaterialPath(textparse::ParseString(value));
    else if (key == "AnimGraph")
        SetAnimationGraphPath(textparse::ParseString(value));
    else if (key == "AnimClip")
        SetAnimationClipPath(textparse::ParseString(value));
    else if (key == "Scale")
    {
        SetScale(textparse::ParseVector3(value, scale));
        collidersStale = true;
    }
    else if (key == "Collider")
    {
        colliderShape = textparse::ParseString(value);
        collidersStale = true;
    }
    else if (key == "ReceiveDecals")
    {
        const std::string text = textparse::Trim(value);
        receiveDecals = text.empty() ? -1 : textparse::ParseBool(text, true) ? 1
                                                                             : 0;
    }
    else
        return false;
    return true;
}

bool ModelComponent::ApplyOtherKey(std::string_view key, const std::string& value)
{
    if (key.rfind("Material.", 0) != 0 || key.size() <= 9)
        return false;
    SetSlotMaterialPath(std::string(key.substr(9)), textparse::ParseString(value));
    return true;
}

void ModelComponent::OnKeysChanged(const EntityContext& context)
{
    if (const OcclusionComponent* occlusion = context.Get<OcclusionComponent>())
    {
        occluder = occlusion->occluder;
        occlusionCulled = occlusion->culled;
    }
    ApplyOcclusionSettings();
    if (!game || !game->scene)
        return;
    SyncSceneObject(0.0f);
    const RigidBodyComponent* rigidBody = context.Get<RigidBodyComponent>();
    if (collidersStale || (rigidBody && rigidBody->revision != bodyRevision))
    {
        if (rigidBody)
        {
            body = rigidBody->desc;
            bodyRevision = rigidBody->revision;
        }
        collidersStale = false;
        DestroyColliders();
        CreateCollider();
        SyncSceneObject(0.0f);
    }
}

void ModelComponent::ApplyOcclusionSettings()
{
    if (!game || !game->scene)
        return;
    std::vector<uint32_t> ids = { objectId };
    for (const ChildPart& part : childParts)
        ids.push_back(part.objectId);
    for (uint32_t id : ids)
    {
        if (SceneObject* object = id ? game->scene->FindObject(id) : nullptr)
        {
            object->occluder = occluder;
            object->occlusionCulled = occlusionCulled;
        }
    }
}

void ModelComponent::SetModelPath(const std::string& path)
{
    modelPath = path;
    meshHandle = 0;
    modelHandle = 0;
    assetsDirty = true;
}

void ModelComponent::SetMaterialPath(const std::string& path)
{
    materialPath = path;
    materialHandle = 0;
    assetsDirty = true;
}

void ModelComponent::SetSlotMaterialPath(const std::string& slot, const std::string& path)
{
    const auto found = std::find_if(slotMaterialPaths.begin(), slotMaterialPaths.end(),
        [&](const std::pair<std::string, std::string>& entry)
        { return entry.first == slot; });
    if (path.empty())
    {
        if (found != slotMaterialPaths.end())
            slotMaterialPaths.erase(found);
    }
    else if (found != slotMaterialPaths.end())
        found->second = path;
    else
        slotMaterialPaths.emplace_back(slot, path);
    assetsDirty = true;
}

std::string ModelComponent::GetSlotMaterialPath(const std::string& slot) const
{
    for (const auto& entry : slotMaterialPaths)
    {
        if (entry.first == slot)
            return entry.second;
    }
    return {};
}

void ModelComponent::SetAnimationGraphPath(const std::string& path)
{
    animationGraphPath = path;
    blendTree = {};
    blendTreeAttempted = false;
    animator = {};
    animationGraphHandle = 0;
    graphLoadAttempted = false;
    playbackClipHandle = 0;
    cachedPlaybackClipPath.clear();
}

void ModelComponent::SetAnimationClipPath(const std::string& path)
{
    animationClipPath = path;
    animationClipHandle = 0;
    cachedAnimationClipPath.clear();
    clipTime = 0.0f;
}

void ModelComponent::SetScale(const Vector3& value)
{
    scale = value;
}

void ModelComponent::RefreshAssetHandles()
{
    if (!assetsDirty || !game || !game->assets)
        return;
    assetsDirty = false;

    if (modelPath.empty())
    {
        meshHandle = 0;
        modelHandle = 0;
    }
    else
    {
        if (meshHandle == 0)
            meshHandle = game->assets->LoadMesh(modelPath.c_str());
        if (modelHandle == 0)
            modelHandle = game->assets->LoadModel(modelPath.c_str());
        const KModelData* loaded = game->assets->GetModel(modelHandle);
        if (loaded && loaded->bones.size() > SceneObject::MaxSkinMatrices)
            EngineLogf("Model %s has %zu bones; only the first %u are animated.", modelPath.c_str(), loaded->bones.size(),
                SceneObject::MaxSkinMatrices);
    }

    const KModelData* model = game->assets->GetModel(modelHandle);
    const std::string& material = materialPath.empty() && model ? model->defaultMaterial : materialPath;
    materialHandle = material.empty() ? 0 : game->assets->LoadMaterial(material.c_str());
    ResolveSlotMaterials(*game->assets, game->assets->GetModel(modelHandle), slotMaterialPaths, slotMaterialHandles);
}

const AnimationGraphData* ModelComponent::ResolveAnimationGraph()
{
    if (!game || !game->assets || animationGraphPath.empty())
        return nullptr;

    if (!graphLoadAttempted)
    {
        graphLoadAttempted = true;
        animationGraphHandle = game->assets->LoadAnimationGraph(animationGraphPath.c_str());
    }
    return game->assets->GetAnimationGraph(animationGraphHandle);
}

bool ModelComponent::ResolveBlendTree()
{
    if (!game || !game->assets || !IsAnimBlendTreePath(animationGraphPath))
        return false;
    if (!blendTreeAttempted)
    {
        blendTreeAttempted = true;
        const AnimBlendTreeData* data = game->assets->GetAnimBlendTree(game->assets->LoadAnimBlendTree(animationGraphPath.c_str()));
        std::string error;
        if (data && !blendTree.Build(*data, &error))
            EngineLogf("Animation graph %s: %s", animationGraphPath.c_str(), error.c_str());
    }
    return blendTree.IsBuilt();
}

void ModelComponent::SetAnimFloat(const std::string& name, float value)
{
    if (ResolveBlendTree())
        blendTree.SetFloat(name, value);
    else if (const AnimationGraphData* graph = ResolveAnimationGraph())
        SetAnimatorFloat(*graph, animator, name.c_str(), value);
}

void ModelComponent::SetAnimBool(const std::string& name, bool value)
{
    if (ResolveBlendTree())
        blendTree.SetBool(name, value);
    else if (const AnimationGraphData* graph = ResolveAnimationGraph())
    {
        SetAnimatorBool(*graph, animator, name.c_str(), value);
        if (value)
            FireAnimatorTrigger(*graph, animator, name.c_str());
    }
}

void ModelComponent::SetAnimInt(const std::string& name, int value)
{
    if (ResolveBlendTree())
        blendTree.SetInt(name, value);
    else
        SetAnimFloat(name, (float)value);
}

void ModelComponent::SetAnimTrigger(const std::string& name)
{
    if (ResolveBlendTree())
        blendTree.SetTrigger(name);
    else if (const AnimationGraphData* graph = ResolveAnimationGraph())
        FireAnimatorTrigger(*graph, animator, name.c_str());
}

bool ModelComponent::GetSocketModelMatrix(const std::string& name, float outMatrix[16]) const
{
    const KModelData* model = game && game->assets ? game->assets->GetModel(modelHandle) : nullptr;
    const KModelSocket* socket = model ? FindKModelSocket(*model, name.c_str()) : nullptr;
    if (!socket)
        return false;

    std::vector<AnimationTransform> pose = lastPose;
    if (pose.size() != model->nodes.size())
        BuildAnimationBindPose(*model, pose);
    std::vector<float> worldMatrices;
    BuildAnimationWorldMatrices(*model, pose, worldMatrices);
    BuildBoneAttachmentMatrix(*model, worldMatrices, socket->boneIndex, socket->translation, socket->rotation, socket->scale, outMatrix);
    return true;
}

const AnimationClipData* ModelComponent::ResolveAnimationClipHandle(const std::string& path, AnimationClipHandle& handle, std::string& cachedPath)
{
    if (!game || !game->assets || path.empty())
        return nullptr;

    if (cachedPath != path)
    {
        cachedPath = path;
        handle = game->assets->LoadAnimationClip(path.c_str());
    }
    return game->assets->GetAnimationClip(handle);
}

void ModelComponent::SyncSceneObject(float dt)
{
    KES_ZONE_FN(WORLD);
    if (!game || !game->scene || !game->assets)
        return;
    if (objectId == 0)
        return;

    currentAnimationClipPath.clear();
    currentAnimationTime = 0.0f;
    currentAnimationFrame = 0;
    currentBoneCount = 0;
    debugBoneWorldMatrices.clear();

    SceneObject* object = game->scene->FindObject(objectId);
    if (!object)
        return;

    object->transform.position = Pos();
    object->transform.rotation = Rot();
    object->transform.scale = scale;
    RefreshAssetHandles();
    object->model = modelHandle;
    object->mesh = meshHandle;
    object->material = materialHandle;
    object->slotMaterials = slotMaterialHandles;

    if (childPartsModel != modelHandle)
    {
        DestroyColliders();
        CreateCollider();
        ragdollWarned = false;
        DestroyChildParts();
        CreateChildParts(modelHandle, -1, 0);
        childPartsModel = modelHandle;
        object = game->scene->FindObject(objectId);
        if (!object)
            return;
    }

    const KModelData* model = game->assets->GetModel(object->model);
    object->skinMatrixCount = 0;
    object->receiveDecals = receiveDecals >= 0 ? receiveDecals != 0 : object->skinMatrixCount == 0;
    if (!model)
        return;

    if (model->bones.empty())
    {
        if (!childParts.empty())
        {
            BuildAnimationBindPose(*model, localPoseScratch);
            UpdateChildParts(*model, localPoseScratch, dt);
        }
        return;
    }

    currentBoneCount = (uint32_t)model->bones.size();

    std::vector<AnimationTransform>& localPose = localPoseScratch;
    localPose.clear();
    bool sampledClip = false;

    const bool blendTreePlays = ResolveBlendTree();
    if (!blendTreePlays)
        StopRagdoll();
    if (blendTreePlays)
    {
        const AnimBlendTreeInstance::ClipResolver clips = [this](const std::string& path)
        { return game->assets->GetAnimationClip(game->assets->LoadAnimationClip(path.c_str())); };
        if (ragdollActive && !BuildRagdollPose(*model))
            StopRagdoll();
        blendTree.SetRagdollPose(ragdollActive ? &ragdollPose : nullptr);
        if (blendTree.Evaluate(*model, dt, clips, localPose))
        {
            sampledClip = true;
            currentAnimationClipPath = animationGraphPath;
        }
        blendTree.SetRagdollPose(nullptr);
        AnimRagdollSettings ragdoll;
        const bool wantsRagdoll = blendTree.GetActiveRagdoll(ragdoll);
        if (wantsRagdoll && !ragdollActive)
            StartRagdoll(*model, ragdoll);
        else if (!wantsRagdoll)
            StopRagdoll();
    }
    else if (!animationGraphPath.empty())
    {
        const AnimationGraphData* graph = ResolveAnimationGraph();
        AnimatorPlaybackState playback = {};
        if (graph && UpdateAnimatorGraph(*graph, animator, dt, playback) && !playback.clipPath.empty())
        {
            const AnimationClipData* clip = ResolveAnimationClipHandle(playback.clipPath, playbackClipHandle, cachedPlaybackClipPath);
            if (clip)
            {
                SampleAnimationClip(*model, *clip, playback.clipTime, localPose);
                sampledClip = true;
                currentAnimationClipPath = playback.clipPath;
                currentAnimationTime = playback.clipTime;
            }
        }
    }

    if (!sampledClip && !animationClipPath.empty())
    {
        const AnimationClipData* clip = ResolveAnimationClipHandle(animationClipPath, animationClipHandle, cachedAnimationClipPath);
        if (clip)
        {
            clipTime += dt;
            SampleAnimationClip(*model, *clip, clipTime, localPose);
            sampledClip = true;
            currentAnimationClipPath = animationClipPath;
            currentAnimationTime = clipTime;
        }
    }

    if (localPose.empty())
        BuildAnimationBindPose(*model, localPose);
    lastPose = localPose;
    if (!ragdollActive)
    {
        UpdateBoneColliders(*model, localPose, snapBoneColliders ? 0.0f : dt);
        snapBoneColliders = false;
    }
    UpdateChildParts(*model, localPose, dt);

    if (game->animationDebugEnabled)
        BuildAnimationWorldMatrices(*model, localPose, debugBoneWorldMatrices);
    currentAnimationFrame = (int)(currentAnimationTime * 30.0f);

    if (!BuildAnimationSkinMatrices(*model, localPose, skinMatricesScratch))
        return;

    object->skinMatrixCount = (uint32_t)std::min<size_t>(model->bones.size(), SceneObject::MaxSkinMatrices);
    object->receiveDecals = receiveDecals >= 0 ? receiveDecals != 0 : object->skinMatrixCount == 0;
    object->skinMatrices.assign(skinMatricesScratch.begin(), skinMatricesScratch.begin() + (size_t)object->skinMatrixCount * 16);
}

// LoadModel can reallocate the model storage, so don't keep KModelData refs across it.
void ModelComponent::CreateChildParts(ModelHandle parentModel, int parentPart, int depth)
{
    constexpr int kMaxChildDepth = 4; // also catches a model that includes itself
    const KModelData* model = game->assets->GetModel(parentModel);
    if (!model || model->children.empty())
        return;
    if (depth >= kMaxChildDepth)
    {
        EngineLogf("Model %s: child models nested deeper than %d are not drawn.", modelPath.c_str(), kMaxChildDepth);
        return;
    }
    const std::vector<KModelChild> children = model->children;
    for (size_t index = 0; index < children.size(); ++index)
    {
        const KModelChild& child = children[index];
        if (child.modelPath.empty())
            continue;
        const ModelHandle handle = game->assets->LoadModel(child.modelPath.c_str());
        if (!game->assets->GetModel(handle))
        {
            EngineLogf("Model %s: child model %s did not load.", modelPath.c_str(), child.modelPath.c_str());
            continue;
        }

        SceneObject object = {};
        object.mesh = game->assets->LoadMesh(child.modelPath.c_str());
        const std::string material = child.materialPath.empty() ? game->assets->GetModel(handle)->defaultMaterial : child.materialPath;
        object.material = material.empty() ? 0 : game->assets->LoadMaterial(material.c_str());
        ResolveSlotMaterials(*game->assets, game->assets->GetModel(handle), {}, object.slotMaterials);
        object.useWorldMatrix = true;
        object.occluder = occluder;
        object.occlusionCulled = occlusionCulled;

        ChildPart part;
        part.objectId = game->scene->CreateObject(object);
        part.model = handle;
        part.parentPart = parentPart;
        part.childIndex = index;
        part.name = child.name;
        part.animationPath = child.animationPath;
        BuildBindPoseWorldMatrices(*game->assets->GetModel(handle), part.nodeWorld);
        childParts.push_back(std::move(part));
        CreateChildParts(handle, (int)childParts.size() - 1, depth + 1);
    }
}

void ModelComponent::DestroyChildParts()
{
    for (const ChildPart& part : childParts)
    {
        if (game && game->scene)
            game->scene->RemoveObject(part.objectId);
    }
    childParts.clear();
}

void ModelComponent::UpdateChildParts(const KModelData& model, const std::vector<AnimationTransform>& pose, float dt)
{
    if (childParts.empty())
        return;
    Transform transform;
    transform.position = Pos();
    transform.rotation = Rot();
    transform.scale = scale;
    const render::Matrix4 entityMatrix = render::TransformToMatrix(transform);
    BuildAnimationWorldMatrices(model, pose, rootWorldScratch);

    for (ChildPart& part : childParts)
    {
        const bool onRoot = part.parentPart < 0;
        const ChildPart* parent = onRoot ? nullptr : &childParts[(size_t)part.parentPart];
        const KModelData* parentModel = onRoot ? &model : game->assets->GetModel(parent->model);
        const KModelData* childModel = game->assets->GetModel(part.model);
        if (!parentModel || !childModel || part.childIndex >= parentModel->children.size())
            continue;
        float local[16];
        BuildKModelChildMatrix(*parentModel, onRoot ? rootWorldScratch : parent->nodeWorld, parentModel->children[part.childIndex], local);
        MultiplyMatrices(local, onRoot ? entityMatrix.m : parent->world, part.world);

        SceneObject* object = game->scene->FindObject(part.objectId);
        if (!object)
            continue;
        std::copy(part.world, part.world + 16, object->worldMatrix);
        object->transform.position = { part.world[12], part.world[13], part.world[14] };

        object->skinMatrixCount = 0;
        object->receiveDecals = receiveDecals >= 0 ? receiveDecals != 0 : object->skinMatrixCount == 0;
        if (!EvaluateChildAnimation(part, *childModel, dt))
            continue;
        BuildAnimationWorldMatrices(*childModel, part.pose, part.nodeWorld);
        if (childModel->bones.empty() || !BuildAnimationSkinMatrices(*childModel, part.pose, part.skin))
            continue;
        object->model = part.model;
        object->skinMatrixCount = (uint32_t)std::min<size_t>(childModel->bones.size(), SceneObject::MaxSkinMatrices);
        object->receiveDecals = receiveDecals >= 0 ? receiveDecals != 0 : object->skinMatrixCount == 0;
        object->skinMatrices.assign(part.skin.begin(), part.skin.begin() + (size_t)object->skinMatrixCount * 16);
    }
}

void ModelComponent::LoadChildAnimation(ChildPart& part)
{
    if (part.animationLoaded || part.animationPath.empty() || !game || !game->assets)
        return;
    part.animationLoaded = true;
    if (!IsAnimBlendTreePath(part.animationPath))
    {
        part.clip = game->assets->LoadAnimationClip(part.animationPath.c_str());
        return;
    }
    const AnimBlendTreeData* data = game->assets->GetAnimBlendTree(game->assets->LoadAnimBlendTree(part.animationPath.c_str()));
    std::string error;
    if (!data)
        EngineLogf("Model %s: child animation %s did not load.", modelPath.c_str(), part.animationPath.c_str());
    else if (!part.blendTree.Build(*data, &error))
        EngineLogf("Model %s: child animation %s: %s", modelPath.c_str(), part.animationPath.c_str(), error.c_str());
}

bool ModelComponent::EvaluateChildAnimation(ChildPart& part, const KModelData& model, float dt)
{
    if (part.animationPath.empty())
        return false;
    LoadChildAnimation(part);

    part.pose.clear();
    if (IsAnimBlendTreePath(part.animationPath))
    {
        if (!part.blendTree.IsBuilt())
            return false;
        const AnimBlendTreeInstance::ClipResolver clips = [this](const std::string& path)
        { return game->assets->GetAnimationClip(game->assets->LoadAnimationClip(path.c_str())); };
        return part.blendTree.Evaluate(model, dt, clips, part.pose);
    }
    const AnimationClipData* clip = game->assets->GetAnimationClip(part.clip);
    if (!clip)
        return false;
    part.clipTime += dt;
    return SampleAnimationClip(model, *clip, part.clipTime, part.pose);
}

void ModelComponent::ResetChildAnimation(ChildPart& part, const std::string& path)
{
    part.animationPath = path;
    part.blendTree = {};
    part.animationLoaded = false;
    part.clip = 0;
    part.clipTime = 0.0f;
    part.pose.clear();
    if (const KModelData* childModel = game && game->assets ? game->assets->GetModel(part.model) : nullptr)
        BuildBindPoseWorldMatrices(*childModel, part.nodeWorld);
}

template<typename Fn>
bool ModelComponent::ForEachChildNamed(const std::string& name, Fn&& fn)
{
    bool found = false;
    for (ChildPart& part : childParts)
    {
        if (part.name != name)
            continue;
        fn(part);
        found = true;
    }
    return found;
}

bool ModelComponent::SetChildAnimation(const std::string& child, const std::string& path)
{
    return ForEachChildNamed(child, [&](ChildPart& part)
        { ResetChildAnimation(part, path); });
}

bool ModelComponent::SetChildAnimFloat(const std::string& child, const std::string& name, float value)
{
    return ForEachChildNamed(child, [&](ChildPart& part)
        {
                                 LoadChildAnimation(part);
                                 part.blendTree.SetFloat(name, value); });
}

bool ModelComponent::SetChildAnimBool(const std::string& child, const std::string& name, bool value)
{
    return ForEachChildNamed(child, [&](ChildPart& part)
        {
                                 LoadChildAnimation(part);
                                 part.blendTree.SetBool(name, value); });
}

bool ModelComponent::SetChildAnimInt(const std::string& child, const std::string& name, int value)
{
    return ForEachChildNamed(child, [&](ChildPart& part)
        {
                                 LoadChildAnimation(part);
                                 part.blendTree.SetInt(name, value); });
}

bool ModelComponent::SetChildAnimTrigger(const std::string& child, const std::string& name)
{
    return ForEachChildNamed(child, [&](ChildPart& part)
        {
                                 LoadChildAnimation(part);
                                 part.blendTree.SetTrigger(name); });
}

void ModelComponent::DestroyColliders()
{
    CollisionWorld* physics = game ? game->collision : nullptr;
    if (game && game->entities)
    {
        game->entities->ClearColliderOwner(collider);
        for (const BoneCollider& bone : boneColliders)
            game->entities->ClearColliderOwner(bone.handle);
    }
    for (JointHandle joint : ragdollJoints)
    {
        if (physics)
            physics->RemoveJoint(joint);
    }
    ragdollJoints.clear();
    ragdollActive = false;
    ragdollNodeBody.clear();
    if (physics && collider != 0)
        physics->Remove(collider);
    collider = 0;
    for (const BoneCollider& bone : boneColliders)
    {
        if (physics)
            physics->Remove(bone.handle);
    }
    boneColliders.clear();
}

void ModelComponent::OnDestroy(const EntityContext&)
{
    DestroyChildParts();
    if (game && game->scene)
        game->scene->RemoveObject(objectId);
    DestroyColliders();
}

void RegisterModelSystems(SystemScheduler& systems)
{
    systems.Add({ "ModelBoneTargets", SystemPhase::PrePhysics, [](EcsWorld& ecs, const SystemContext& context)
        {
            for (auto [entity, model] : ecs.Query<ModelComponent>())
                model.FixedUpdate(context.dt);
        } });
    systems.Add({ "Models", SystemPhase::Animation, [](EcsWorld& ecs, const SystemContext& context)
        {
            for (auto [entity, model] : ecs.Query<ModelComponent>())
                model.Update(context.dt);
        } });
}
