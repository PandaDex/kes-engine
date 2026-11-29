#include "test_framework.h"
#include <cmath>
#include "asset_system.h"
#include "camera.h"
#include "render_common.h"
#include "scene.h"
#include "texture_cook.h"

namespace
{
    render::FrameSetup BuildFrame(const Scene& scene)
    {
        Camera camera;
        camera.x = camera.y = camera.z = 0.0f; // looking down +Z
        render::FrameSetup frame;
        SceneState state;
        render::BuildFrameSetup(frame, state, camera, scene, 16.0f / 9.0f, GraphicsOptions{});
        return frame;
    }

    Decal MakeDecal(MaterialHandle material, const Vector3& position)
    {
        Decal decal;
        decal.material = material;
        decal.transform.position = position;
        decal.transform.scale = Vector3(2.0f, 1.0f, 0.5f);
        return decal;
    }

    Vector3 BoxSpace(const render::GPUDecal& decal, const Vector3& p)
    {
        float local[3];
        for (int i = 0; i < 3; ++i)
            local[i] = decal.axis[i][0] * p.x + decal.axis[i][1] * p.y + decal.axis[i][2] * p.z + decal.axis[i][3];
        return Vector3(local[0], local[1], local[2]);
    }

    size_t DecalReferences(const render::FrameSetup& frame)
    {
        size_t total = 0;
        for (int c = 0; c < render::kClusterCount; ++c)
            total += frame.clusterGrid[static_cast<size_t>(render::kClusterCount + c)] & 0xFFu;
        return total;
    }
}

TEST_CASE("decals: visible decals are binned into the decal headers")
{
    Scene scene;
    scene.CreateDecal(MakeDecal(1, Vector3(0.0f, 0.0f, 10.0f)));
    scene.CreateDecal(MakeDecal(1, Vector3(0.0f, 0.0f, -10.0f))); // behind the camera
    Decal hidden = MakeDecal(1, Vector3(1.0f, 0.0f, 10.0f));
    hidden.active = false;
    scene.CreateDecal(hidden);
    scene.CreateDecal(MakeDecal(0, Vector3(-1.0f, 0.0f, 10.0f))); // no material

    const render::FrameSetup frame = BuildFrame(scene);
    CHECK(frame.decals.size() == 1u);
    CHECK(frame.decalMaterials.size() == 1u);
    CHECK_NEAR(frame.scene.decalParams[0], 1.0f, 1e-6);
    CHECK(DecalReferences(frame) > 0u);
    CHECK(frame.clusterLights.empty());
    CHECK(frame.clusterGrid.size() <= static_cast<size_t>(render::kClusterGridUints));
}

TEST_CASE("decals: lights and decals share the grid without mixing")
{
    Scene scene;
    Light light;
    light.transform.position = Vector3(0.0f, 0.0f, 10.0f);
    light.range = 2.0f;
    scene.GetLights().push_back(light);
    scene.CreateDecal(MakeDecal(1, Vector3(0.0f, 0.0f, 10.0f)));

    const render::FrameSetup frame = BuildFrame(scene);
    CHECK(frame.clusterLights.size() == 1u);
    CHECK(frame.decals.size() == 1u);
    size_t lightRefs = 0;
    for (int c = 0; c < render::kClusterCount; ++c)
        lightRefs += frame.clusterGrid[static_cast<size_t>(c)] & 0xFFu;
    const size_t decalRefs = DecalReferences(frame);
    CHECK(lightRefs > 0u);
    CHECK(decalRefs > 0u);
    CHECK(frame.clusterGrid.size() == static_cast<size_t>(2 * render::kClusterCount) + lightRefs + decalRefs);
    // Every index points at the right list.
    for (int c = 0; c < 2 * render::kClusterCount; ++c)
    {
        const uint32_t header = frame.clusterGrid[static_cast<size_t>(c)];
        for (uint32_t i = 0; i < (header & 0xFFu); ++i)
            CHECK(frame.clusterGrid[static_cast<size_t>(2 * render::kClusterCount) + (header >> 8) + i] == 0u);
    }
}

TEST_CASE("decals: blend order follows the sort order, then creation")
{
    Scene scene;
    Decal top = MakeDecal(3, Vector3(0.0f, 0.0f, 10.0f));
    top.sortOrder = 5;
    scene.CreateDecal(top);
    scene.CreateDecal(MakeDecal(1, Vector3(0.0f, 0.0f, 10.0f)));
    scene.CreateDecal(MakeDecal(2, Vector3(0.0f, 0.0f, 10.0f)));

    const render::FrameSetup frame = BuildFrame(scene);
    CHECK(frame.decalMaterials.size() == 3u);
    CHECK(frame.decalMaterials[0] == 1u);
    CHECK(frame.decalMaterials[1] == 2u);
    CHECK(frame.decalMaterials[2] == 3u);
}

TEST_CASE("decals: box space and projection direction")
{
    Scene scene;
    Decal decal = MakeDecal(1, Vector3(0.0f, -1.0f, 8.0f));
    decal.transform.rotation = Vector3(-1.5707963f, 0.0f, 0.0f); // pointing down, like a spot light
    decal.transform.scale = Vector3(2.0f, 4.0f, 1.0f);
    scene.CreateDecal(decal);

    const render::FrameSetup frame = BuildFrame(scene);
    CHECK(frame.decals.size() == 1u);
    const render::GPUDecal& gpu = frame.decals[0];
    const Vector3 center = BoxSpace(gpu, decal.transform.position);
    CHECK_NEAR(center.x, 0.0f, 1e-4);
    CHECK_NEAR(center.y, 0.0f, 1e-4);
    CHECK_NEAR(center.z, 0.0f, 1e-4);

    // The projection axis (box z) is Vector3DirectionFromRotation: straight down here.
    const Vector3 forward = Vector3DirectionFromRotation(decal.transform.rotation);
    CHECK_NEAR(forward.y, -1.0f, 1e-4);
    const Vector3 below = BoxSpace(gpu, decal.transform.position + forward * 0.5f);
    CHECK_NEAR(below.z, 1.0f, 1e-4);
    CHECK_NEAR(below.x, 0.0f, 1e-4);

    // Width along x: 1 m from the center is the box edge.
    const Vector3 side = BoxSpace(gpu, decal.transform.position + Vector3(1.0f, 0.0f, 0.0f));
    CHECK_NEAR(std::fabs(side.x), 1.0f, 1e-4);

    // A surface facing the projector is fully visible, a perpendicular one is faded out.
    CHECK(gpu.fade[0] * 1.0f + gpu.fade[1] >= 1.0f);
    CHECK(gpu.fade[0] * 0.0f + gpu.fade[1] <= 0.0f);
}

TEST_CASE("decals: distance fade and zero opacity")
{
    Scene scene;
    Decal faded = MakeDecal(1, Vector3(0.0f, 0.0f, 30.0f));
    faded.fadeDistance = 20.0f;
    scene.CreateDecal(faded);
    Decal halfway = MakeDecal(1, Vector3(0.0f, 0.0f, 17.5f));
    halfway.fadeDistance = 20.0f;
    scene.CreateDecal(halfway);
    Decal invisible = MakeDecal(1, Vector3(0.0f, 0.0f, 5.0f));
    invisible.color[3] = 0.0f;
    scene.CreateDecal(invisible);

    const render::FrameSetup frame = BuildFrame(scene);
    CHECK(frame.decals.size() == 1u);
    CHECK_NEAR(frame.decals[0].color[3], 0.5f, 1e-3);
}

TEST_CASE("decals: material values fill the frame decals")
{
    AssetSystem assets;
    MaterialData material;
    material.baseColor[0] = 0.5f;
    material.metallic = 0.25f;
    material.roughness = 0.4f;
    material.normalScale = 2.0f;
    const MaterialHandle handle = assets.CreateMaterial(material);

    Scene scene;
    Decal decal = MakeDecal(handle, Vector3(0.0f, 0.0f, 10.0f));
    decal.color[0] = 0.5f;
    decal.normalStrength = 0.5f;
    scene.CreateDecal(decal);
    scene.CreateDecal(MakeDecal(9999, Vector3(0.0f, 0.0f, 10.0f))); // missing material

    render::FrameSetup frame = BuildFrame(scene);
    render::UpdateDecals(frame, assets);
    CHECK(frame.decals.size() == 2u);
    const render::GPUDecal& gpu = frame.decals[0];
    CHECK_NEAR(gpu.color[0], 0.25f, 1e-6);
    CHECK_NEAR(gpu.params[0], 0.25f, 1e-6);
    CHECK_NEAR(gpu.params[1], 0.4f, 1e-6);
    CHECK_NEAR(gpu.emissive[3], 1.0f, 1e-6);
    CHECK(gpu.baseRect[0] == 0.0f);
    // No normal texture and no emissive color: only base color and surface stay on.
    CHECK(static_cast<uint32_t>(gpu.params[2]) == (DecalChannel_BaseColor | DecalChannel_Surface));
    CHECK(frame.decals[1].color[3] == 0.0f);
    CHECK(frame.decalAtlas.uploads.empty());
}

TEST_CASE("decals: atlas tiles from matching and converted textures")
{
    // 128x128 BC7 sRGB with a full chain: copied from mip 1 for a 64 tile.
    std::vector<uint8_t> rgba(128 * 128 * 4);
    for (size_t i = 0; i < rgba.size(); ++i)
        rgba[i] = static_cast<uint8_t>(i * 7);
    TextureGroupSettings settings;
    TextureFileData cooked;
    CHECK(CookTexture(rgba.data(), 128, 128, settings, cooked));
    cooked.version = 2;
    std::vector<render::MipLevel> mips;
    CHECK(render::BuildDecalTile(cooked, render::DecalAtlas_Base, 64, true, mips));
    CHECK(mips.size() == static_cast<size_t>(render::kDecalAtlasMips));
    CHECK(mips[0].width == 64u);
    CHECK(mips.back().width == 4u);
    const uint8_t* mip1 = cooked.pixels.data() + TextureMipOffset(cooked, 1);
    CHECK(mips[0].pixels.size() == TextureMipByteSize(TexturePixelFormat::BC7, 64, 64));
    CHECK(std::equal(mips[0].pixels.begin(), mips[0].pixels.end(), mip1));

    // Non-square RGBA8: resampled to the tile and encoded as BC5 for the normal atlas.
    TextureFileData flat;
    flat.version = 2;
    flat.width = 96;
    flat.height = 40;
    flat.format = TexturePixelFormat::RGBA8;
    flat.mipCount = 1;
    flat.pixels.assign(static_cast<size_t>(96) * 40 * 4, 128);
    CHECK(render::BuildDecalTile(flat, render::DecalAtlas_Normal, 64, true, mips));
    CHECK(mips.size() == static_cast<size_t>(render::kDecalAtlasMips));
    CHECK(mips[0].pixels.size() == TextureMipByteSize(TexturePixelFormat::BC5, 64, 64));

    // Without BC support every atlas is RGBA8.
    CHECK(render::BuildDecalTile(cooked, render::DecalAtlas_Mask, 64, false, mips));
    CHECK(mips[0].pixels.size() == static_cast<size_t>(64) * 64 * 4);
    CHECK(mips[4].width == 4u);

    CHECK(!render::BuildDecalTile(cooked, render::DecalAtlas_Base, 48, true, mips));
}
