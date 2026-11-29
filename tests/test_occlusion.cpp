#include "test_framework.h"
#include "asset_system.h"
#include "kmodel.h"
#include "occlusion_culler.h"
#include "render_backend.h"
#include "scene.h"

namespace
{
    using render::Matrix4;

    MeshData MakeBox(const Vector3& mn, const Vector3& mx)
    {
        MeshData mesh;
        for (int i = 0; i < 8; ++i)
        {
            MeshVertex v = {};
            v.px = i & 1 ? mx.x : mn.x;
            v.py = i & 2 ? mx.y : mn.y;
            v.pz = i & 4 ? mx.z : mn.z;
            mesh.vertices.push_back(v);
        }
        mesh.indices = { 0, 2, 1, 1, 2, 3, 4, 5, 6, 5, 7, 6, 0, 1, 4, 1, 5, 4, 2, 6, 3, 3, 6, 7, 0, 4, 2, 2, 4, 6, 1, 3, 5, 3, 7, 5 };
        return mesh;
    }

    // Camera at the origin looking down +Z.
    struct View
    {
        Vector3 position = { 0.0f, 0.0f, 0.0f };
        Vector3 forward = { 0.0f, 0.0f, 1.0f };
        Matrix4 ViewProj() const
        {
            return render::MatrixMultiply(render::MatrixLookToLH(position, forward, { 0.0f, 1.0f, 0.0f }),
                render::MatrixPerspectiveFovLH(1.0472f, 16.0f / 9.0f, 0.1f, 500.0f));
        }
    };

    struct Fixture
    {
        AssetSystem assets;
        Scene scene;
        render::OcclusionCuller culler;
        SceneState state;
        GraphicsOptions options;
        View view;

        uint32_t Add(const MeshData& mesh, MaterialHandle material = 0)
        {
            SceneObject object;
            object.mesh = assets.CreateMesh(mesh);
            object.material = material;
            object.transform.scale = { 1.0f, 1.0f, 1.0f };
            return scene.CreateObject(object);
        }

        void Update()
        {
            render::UpdateOcclusionCulling(culler, state, options, scene, assets, view.ViewProj(), view.position, 1.0472f, 16.0f / 9.0f);
        }

        bool Occluded(uint32_t id) { return culler.IsOccluded(*scene.FindObject(id)); }
    };
}

TEST_CASE("occlusion: a wall hides what is behind it, not what is beside or in front")
{
    Fixture f;
    const uint32_t wall = f.Add(MakeBox({ -3.0f, -3.0f, 5.0f }, { 3.0f, 3.0f, 5.5f }));
    const uint32_t behind = f.Add(MakeBox({ -0.5f, -0.5f, 20.0f }, { 0.5f, 0.5f, 21.0f }));
    const uint32_t beside = f.Add(MakeBox({ 24.0f, -0.5f, 30.0f }, { 25.0f, 0.5f, 31.0f }));
    const uint32_t front = f.Add(MakeBox({ -0.5f, -0.5f, 2.0f }, { 0.5f, 0.5f, 3.0f }));
    const uint32_t partly = f.Add(MakeBox({ 2.5f, -0.5f, 10.0f }, { 8.0f, 0.5f, 11.0f })); // half sticks out
    f.Update();
    if (!f.culler.GetStats().supported)
        return; // not an x86-64 build: nothing is ever occluded

    CHECK(f.culler.GetStats().occluders >= 1);
    CHECK(!f.Occluded(wall));
    CHECK(f.Occluded(behind));
    CHECK(!f.Occluded(beside));
    CHECK(!f.Occluded(front));
    CHECK(!f.Occluded(partly));

    // Turned around, the wall is out of view and hides nothing.
    f.view.forward = { 0.0f, 0.0f, -1.0f };
    f.Update();
    CHECK(!f.Occluded(behind));
}

TEST_CASE("occlusion: transparent, small and opted-out objects don't occlude")
{
    Fixture f;
    MaterialData glass;
    glass.flags |= MaterialFlag_Transparent;
    const uint32_t wall = f.Add(MakeBox({ -3.0f, -3.0f, 5.0f }, { 3.0f, 3.0f, 5.5f }), f.assets.CreateMaterial(glass));
    const uint32_t behind = f.Add(MakeBox({ -0.5f, -0.5f, 20.0f }, { 0.5f, 0.5f, 21.0f }));
    f.Update();
    if (!f.culler.GetStats().supported)
        return;
    CHECK(f.culler.GetStats().occluders == 0);
    CHECK(!f.Occluded(behind));

    // Always: occludes even with a transparent material.
    f.scene.FindObject(wall)->occluder = OccluderMode::Always;
    f.Update();
    CHECK(f.Occluded(behind));

    // OcclusionCulled off: drawn whatever is in front of it.
    f.scene.FindObject(behind)->occlusionCulled = false;
    f.Update();
    CHECK(!f.Occluded(behind));
    f.scene.FindObject(behind)->occlusionCulled = true;

    f.scene.FindObject(wall)->occluder = OccluderMode::Never;
    f.Update();
    CHECK(!f.Occluded(behind));

    // A far away wall is too small on screen for an Auto occluder.
    Fixture far;
    far.Add(MakeBox({ -0.5f, -0.5f, 200.0f }, { 0.5f, 0.5f, 200.5f }));
    far.Add(MakeBox({ -0.1f, -0.1f, 300.0f }, { 0.1f, 0.1f, 300.2f }));
    far.Update();
    CHECK(far.culler.GetStats().occluders == 0);
}

TEST_CASE("occlusion: option and F5 key")
{
    Fixture f;
    f.Add(MakeBox({ -3.0f, -3.0f, 5.0f }, { 3.0f, 3.0f, 5.5f }));
    const uint32_t behind = f.Add(MakeBox({ -0.5f, -0.5f, 20.0f }, { 0.5f, 0.5f, 21.0f }));
    f.Update();
    if (!f.culler.GetStats().supported)
        return;
    CHECK(f.Occluded(behind));

    f.options.occlusionCulling = false;
    f.Update();
    CHECK(!f.Occluded(behind));
    CHECK(!f.culler.GetStats().enabled);
    f.options.occlusionCulling = true;

    f.state.occlusionDisabled = true;
    f.Update();
    CHECK(!f.Occluded(behind));
}

TEST_CASE("occlusion: skinned objects get animated world bounds")
{
    kestest::TempDir dir;
    KModelData model;
    model.materials.push_back({ "skin", "" });
    KModelMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[1].px = 1.0f;
    mesh.vertices[2].py = 2.0f;
    mesh.indices = { 0, 1, 2 };
    mesh.primitives.push_back({ 0, 3, 0 });
    model.meshes.push_back(mesh);
    KModelNode root;
    root.name = "root";
    root.meshIndex = 0;
    root.boneIndex = 0;
    model.nodes.push_back(root);
    KModelBone bone;
    bone.name = "root";
    bone.nodeIndex = 0;
    model.bones.push_back(bone);
    const std::string path = dir.File("skinned.kmodel");
    REQUIRE(SaveKModelFile(path.c_str(), model));

    Fixture f;
    SceneObject object;
    object.model = f.assets.LoadModel(path.c_str());
    REQUIRE(f.assets.GetModel(object.model) != nullptr);
    object.transform.scale = { 1.0f, 1.0f, 1.0f };
    object.skinMatrixCount = 1;
    object.skinMatrices = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 40, 1 }; // the bone moved 40 m forward
    const uint32_t id = f.scene.CreateObject(object);
    f.Update();

    Vector3 center;
    float radius = 0.0f;
    REQUIRE(f.culler.GetSkinnedBounds(*f.scene.FindObject(id), center, radius));
    CHECK(std::abs(center.z - 40.0f) < 1e-3f);
    CHECK(std::abs(center.x - 0.5f) < 1e-3f && std::abs(center.y - 1.0f) < 1e-3f);
    CHECK(radius > 1.0f && radius < 1.2f);

    // Static objects have none.
    const uint32_t box = f.Add(MakeBox({ 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f }));
    f.Update();
    CHECK(!f.culler.GetSkinnedBounds(*f.scene.FindObject(box), center, radius));
}
