#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "mesh.h"

using ModelHandle = uint32_t;
static constexpr uint32_t KModelAllMeshes = 0xFFFFFFFFu;

struct KModelVertex
{
    float px = 0.0f;
    float py = 0.0f;
    float pz = 0.0f;
    float nx = 0.0f;
    float ny = 1.0f;
    float nz = 0.0f;
    float tx = 1.0f;
    float ty = 0.0f;
    float tz = 0.0f;
    float tw = 1.0f;
    float u = 0.0f;
    float v = 0.0f;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
    uint16_t boneIndices[4] = { 0, 0, 0, 0 };
    float boneWeights[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
};

struct KModelPrimitive
{
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t materialIndex = -1;
};

// One primitive per primitive of the base mesh (same order and slots), over the mesh's vertices.
struct KModelMeshLod
{
    std::vector<uint32_t> indices;
    std::vector<KModelPrimitive> primitives;
};

struct KModelMesh
{
    std::string name;
    std::vector<KModelVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<KModelPrimitive> primitives;
    std::vector<KModelMeshLod> lods;
};

// LOD n is drawn once the bounding sphere covers less than screenSize of the screen height.
struct KModelLodLevel
{
    float screenSize = 0.5f;
    float triangleRatio = 0.5f;
};

// An entity can override a slot by name ("Material.<name>").
struct KModelMaterial
{
    std::string name;
    std::string materialPath; // empty = the entity Material, then the model's default material
};

struct KModelNode
{
    std::string name;
    int32_t parentIndex = -1;
    int32_t meshIndex = -1;
    int32_t boneIndex = -1;
    float translation[3] = { 0.0f, 0.0f, 0.0f };
    float rotation[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float scale[3] = { 1.0f, 1.0f, 1.0f };
};

struct KModelBone
{
    std::string name;
    int32_t nodeIndex = -1;
    int32_t parentBoneIndex = -1;
    float inverseBindMatrix[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };
};

struct KModelSocket
{
    std::string name;
    int32_t boneIndex = -1;
    float translation[3] = { 0.0f, 0.0f, 0.0f };
    float rotation[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float scale[3] = { 1.0f, 1.0f, 1.0f };
};

enum class KModelColliderShape : uint32_t
{
    Box = 0,
    Sphere = 1,
    Capsule = 2
};

// Box uses halfExtents, Sphere radius, Capsule radius and halfHeight along its local Y.
struct KModelCollider
{
    std::string name;
    KModelColliderShape shape = KModelColliderShape::Box;
    int32_t boneIndex = -1;
    float center[3] = { 0.0f, 0.0f, 0.0f };
    float rotation[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float halfExtents[3] = { 0.5f, 0.5f, 0.5f };
    float radius = 0.5f;
    float halfHeight = 0.5f;
};

struct KModelChild
{
    std::string name;
    std::string modelPath;
    std::string materialPath; // empty = use the child model's default material
    std::string animationPath;
    int32_t boneIndex = -1;
    float translation[3] = { 0.0f, 0.0f, 0.0f };
    float rotation[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    float scale[3] = { 1.0f, 1.0f, 1.0f };
};

struct KModelData
{
    std::string sourcePath;
    std::string defaultMaterial; // entity Material overrides it
    std::vector<KModelMaterial> materials;
    std::vector<KModelMesh> meshes;
    std::vector<KModelNode> nodes;
    std::vector<KModelBone> bones;
    std::vector<KModelSocket> sockets;
    std::vector<KModelCollider> colliders;
    std::vector<KModelChild> children;
    std::vector<KModelLodLevel> lods;
    bool autoLods = false;
};

bool LoadKModelFile(const char* path, KModelData& outModel, std::string* outError = nullptr);
bool SaveKModelFile(const char* path, const KModelData& model, std::string* outError = nullptr);
bool ReadKModelBoneCount(const char* path, uint32_t& outBoneCount);
void AppendKModelMeshSections(const KModelMesh& mesh, uint32_t baseIndex, std::vector<MeshSection>& sections);
bool BuildMeshDataFromKModel(const KModelData& model, MeshData& outMesh, std::string* outError = nullptr, uint32_t meshIndex = KModelAllMeshes);
// Re-import keeps hand-made sockets, colliders, children, default material and slot materials (by name).
size_t CarryOverKModelAttachments(const char* existingPath, KModelData& model);
const KModelSocket* FindKModelSocket(const KModelData& model, const char* name);
int32_t FindKModelMaterialSlot(const KModelData& model, const char* name); // -1 if missing
// A mesh without LODs adds its LOD 0 sections to every level.
void AppendKModelMeshLods(const KModelData& model, const KModelMesh& mesh, uint32_t baseVertex, uint32_t baseIndex,
    uint32_t lodIndexOffset, std::vector<uint32_t>& lodIndices, std::vector<MeshLod>& lods);
bool GenerateKModelLods(KModelData& model, std::string* outError = nullptr);
void SetDefaultKModelLodLevels(KModelData& model, uint32_t count);
// Meshes named "<base>_LOD<n>" become LODs of "<base>"; they must be in the same space.
uint32_t ExtractKModelSourceLods(KModelData& model);
void ConvertMeshDataToKModelMesh(const MeshData& mesh, KModelMesh& outMesh, const char* name = nullptr);
