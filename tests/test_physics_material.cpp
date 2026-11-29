#include "test_framework.h"
#include <cmath>
#include <fstream>
#include "asset_system.h"
#include "material_file.h"
#include "physics_material.h"

namespace
{
    bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

    void WriteText(const std::string& path, const std::string& text)
    {
        std::ofstream file(path, std::ios::binary);
        file << text;
    }
}

TEST_CASE("physics material: text round trip, clamped values, defaults")
{
    PhysicsMaterialData m;
    m.density = 2400.0f;
    m.absorption[0] = 0.05f;
    m.absorption[1] = 0.07f;
    m.absorption[2] = 0.08f;
    m.scattering = 0.2f;
    m.transmission[0] = 0.015f;
    m.transmission[1] = 0.002f;
    m.transmission[2] = 0.001f;

    PhysicsMaterialData read;
    REQUIRE(ParsePhysicsMaterial(WritePhysicsMaterial(m), read));
    CHECK(Near(read.density, 2400.0f));
    CHECK(Near(read.absorption[2], 0.08f));
    CHECK(Near(read.scattering, 0.2f));
    CHECK(Near(read.transmission[1], 0.002f));
    REQUIRE(ParsePhysicsMaterial("PhysicsMaterial {\n    Absorption = \"2,0.5,-1\"\n}\n", read));
    CHECK(Near(read.absorption[0], 1.0f) && Near(read.absorption[1], 0.5f) && Near(read.absorption[2], 0.0f));
    CHECK(Near(read.density, 1000.0f));
    CHECK(Near(read.transmission[0], 0.1f));

    std::string error;
    CHECK(!ParsePhysicsMaterial("Material {\n}\n", read, &error));
    CHECK(!error.empty());
}

TEST_CASE("physics material: Steam Audio presets, generic first")
{
    const std::vector<PhysicsMaterialPreset>& presets = PhysicsMaterialPresets();
    REQUIRE(presets.size() == 11);
    CHECK(std::string(presets[0].name) == "Generic");
    const PhysicsMaterialData defaults;
    CHECK(Near(presets[0].data.absorption[1], defaults.absorption[1]));
    for (const PhysicsMaterialPreset& p : presets)
    {
        CHECK(p.data.density > 0.0f);
        for (int band = 0; band < 3; ++band)
            CHECK(p.data.absorption[band] >= 0.0f && p.data.absorption[band] <= 1.0f);
    }
}

TEST_CASE("physics material: materials point at one, the asset system resolves it")
{
    kestest::TempDir dir;
    const std::string physmat = dir.File("brick.physmat");
    PhysicsMaterialData brick = PhysicsMaterialPresets()[1].data;
    WriteText(physmat, WritePhysicsMaterial(brick));

    MaterialFileData file;
    file.material.physicsMaterialPath = physmat;
    const std::string matPath = dir.File("wall.mat");
    REQUIRE(SaveMaterialFile(matPath.c_str(), file));
    MaterialFileData loaded;
    REQUIRE(LoadMaterialFile(matPath.c_str(), loaded));
    CHECK(loaded.material.physicsMaterialPath == physmat);

    AssetSystem assets;
    const MaterialHandle wall = assets.LoadMaterial(matPath.c_str());
    REQUIRE(wall != 0);
    const PhysicsMaterialData& physics = assets.GetMaterialPhysics(wall);
    CHECK(Near(physics.density, brick.density));
    CHECK(Near(physics.absorption[0], brick.absorption[0]));
    CHECK(assets.GetMaterial(wall)->physicsMaterial == assets.LoadPhysicsMaterial(physmat.c_str()));

    MaterialFileData plain;
    const std::string plainPath = dir.File("plain.mat");
    REQUIRE(SaveMaterialFile(plainPath.c_str(), plain));
    CHECK(Near(assets.GetMaterialPhysics(assets.LoadMaterial(plainPath.c_str())).density, 1000.0f));
    CHECK(assets.LoadPhysicsMaterial(dir.File("missing.physmat").c_str()) == 0);
    CHECK(Near(assets.GetPhysicsMaterial(0).scattering, 0.05f));
    CHECK(Near(assets.GetMaterialPhysics(0).density, 1000.0f));
}
