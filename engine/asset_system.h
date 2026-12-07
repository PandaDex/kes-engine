#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>
#include "mesh.h"
#include "kmodel.h"
#include "material.h"
#include "material_file.h"
#include "physics_material.h"
#include "shader.h"
#include "animation_clip.h"
#include "animation_graph.h"
#include "anim_blend_tree.h"
#include "environment_file.h"

class AssetSystem
{
public:
    AssetSystem();

    MeshHandle CreateMesh(MeshData mesh);
    // Replaces a mesh made with CreateMesh in place (editors); renderers re-upload it
    // when its revision changes. Empty data releases the geometry but keeps the handle.
    bool UpdateMesh(MeshHandle handle, MeshData mesh);
    uint32_t GetMeshRevision(MeshHandle handle) const;
    MeshHandle LoadMesh(const char* path);
    MeshHandle LoadObjMesh(const char* path);
    MeshHandle CreateCubeMesh();
    ModelHandle LoadModel(const char* path);

    ShaderHandle CreateShader(const ShaderData& shader);
    ShaderHandle LoadShader(const char* path);
    MaterialHandle CreateMaterial(const MaterialData& material);
    MaterialHandle LoadMaterial(const char* path);
    PhysicsMaterialHandle LoadPhysicsMaterial(const char* path);
    AnimationClipHandle LoadAnimationClip(const char* path);
    AnimationGraphHandle LoadAnimationGraph(const char* path);
    AnimBlendTreeHandle LoadAnimBlendTree(const char* path);
    EnvironmentHandle LoadEnvironment(const char* path);

    const MeshData* GetMesh(MeshHandle handle) const;
    const KModelData* GetModel(ModelHandle handle) const;
    const ShaderData* GetShader(ShaderHandle handle) const;
    const MaterialData* GetMaterial(MaterialHandle handle) const;
    // Handle 0 (or a file that failed to load) gives the default values.
    const PhysicsMaterialData& GetPhysicsMaterial(PhysicsMaterialHandle handle) const;
    const PhysicsMaterialData& GetMaterialPhysics(MaterialHandle handle) const;
    const AnimationClipData* GetAnimationClip(AnimationClipHandle handle) const;
    const AnimationGraphData* GetAnimationGraph(AnimationGraphHandle handle) const;
    const AnimBlendTreeData* GetAnimBlendTree(AnimBlendTreeHandle handle) const;
    const EnvironmentFileData* GetEnvironment(EnvironmentHandle handle) const;
    uint64_t GetGeneration() const { return generation; }
    // Handles run from 1 to Get*Count() - 1.
    size_t GetMeshCount() const { return meshes.size(); }
    size_t GetModelCount() const { return models.size(); }
    size_t GetMaterialCount() const { return materials.size(); }

    // A file that fails to load is logged once and then returns 0 from the
    // cache until Clear(), so callers may retry freely.

    void Clear();

private:
    std::vector<MeshData> meshes;
    std::vector<uint32_t> meshRevisions;
    std::vector<KModelData> models;
    std::vector<ShaderData> shaders;
    std::vector<MaterialData> materials;
    std::vector<PhysicsMaterialData> physicsMaterials;
    // deque: push_back keeps existing elements in place, so pointers from GetAnimationClip/
    // GetAnimationGraph stay valid while more assets load (blend trees cache them).
    std::deque<AnimationClipData> animationClips;
    std::deque<AnimationGraphData> animationGraphs;
    std::vector<AnimBlendTreeData> blendTrees;
    std::deque<EnvironmentFileData> environments;
    std::unordered_map<std::string, MeshHandle> meshFiles;
    std::unordered_map<std::string, ModelHandle> modelFiles;
    std::unordered_map<std::string, ShaderHandle> shaderFiles;
    std::unordered_map<std::string, MaterialHandle> materialFiles;
    std::unordered_map<std::string, PhysicsMaterialHandle> physicsMaterialFiles;
    std::unordered_map<std::string, AnimationClipHandle> animationClipFiles;
    std::unordered_map<std::string, AnimationGraphHandle> animationGraphFiles;
    std::unordered_map<std::string, AnimBlendTreeHandle> blendTreeFiles;
    std::unordered_map<std::string, EnvironmentHandle> environmentFiles;
    uint64_t generation = 0;
};
