#include "test_framework.h"
#include "dec_gen.h"

namespace
{
    const decgen::Class* FindClass(const decgen::ScanResult& r, const std::string& name)
    {
        for (const decgen::Class& c : r.classes)
            if (c.name == name)
                return &c;
        return nullptr;
    }

    const decgen::Key* FindKey(const decgen::Class& c, const std::string& key)
    {
        for (const decgen::Key& k : c.keys)
            if (k.key == key)
                return &k;
        return nullptr;
    }

    const char* kLightHeader = R"h(
#pragma once
#include "reflection.h"

K_ENUM()
enum class LampType : uint8_t
{
    Point,
    K_VALUE(Label="Spot light")
    Spot,
    K_VALUE(Value="Dir", Label="Directional")
    Directional = 5,
};

// Light.
// Second description line.
K_ENTITY(Point, Bases="Targetname, Angles", Color="255 220 80", Size="-6 -6 -6, 6 6 6", Group="Engine/Lights")
class LampEntity : public Entity
{
public:
    K_KEY(CastShadows, choices, Label="Cast Shadows", Default="", Choices={ "" : "Default", "1" : "Yes", "0" : "No" })
    K_INPUT(TurnOn, Help="Turn the light on.")
    // Set the brightness multiplier.
    K_INPUT(SetIntensity, float)
    K_OUTPUT(OnBroken)

    void Update(float dt) override { if (dt > 0) { int unused = 0; (void)unused; } }

private:
    // Point/spot reach.
    K_PROPERTY(Label="Range (m)")
    float range = 10.0f;
    K_PROPERTY(Label="Color (0-1)")
    Vector3 m_color = { 1.0f, 0.5f, -0.25f };
    K_PROPERTY()
    bool active{ true };
    K_PROPERTY(Type=sound, Label="Sound")
    std::string soundPath; // trailing comments aren't help
    K_PROPERTY(Label="Type")
    LampType type = LampType::Directional;
    K_PROPERTY(Key="Steps")
    int stepCount = 8;
};
)h";
}

TEST_CASE("dec-gen: keys, ports, enums and help come from the markup")
{
    decgen::ScanResult r;
    decgen::ScanHeader(kLightHeader, "ent_lamp.h", r);
    decgen::Resolve(r);
    REQUIRE(r.errors.empty());
    const decgen::Class* lamp = FindClass(r, "LampEntity");
    REQUIRE(lamp != nullptr);
    CHECK(lamp->kind == decgen::Kind::Point);
    CHECK(lamp->description == "Light. Second description line.");
    CHECK(lamp->group == "Engine/Lights");
    CHECK(lamp->bases.size() == 2);
    CHECK(lamp->color == "255 220 80");
    CHECK(lamp->size == "-6 -6 -6, 6 6 6");

    const decgen::Key* range = FindKey(*lamp, "Range");
    REQUIRE(range != nullptr);
    CHECK(range->type == "float");
    CHECK(range->defaultValue == "10");
    CHECK(range->label == "Range (m)");
    CHECK(range->help == "Point/spot reach.");

    const decgen::Key* color = FindKey(*lamp, "Color");
    REQUIRE(color != nullptr);
    CHECK(color->type == "vector");
    CHECK(color->defaultValue == "1 0.5 -0.25");

    const decgen::Key* active = FindKey(*lamp, "Active");
    REQUIRE(active != nullptr);
    CHECK(active->type == "boolean");
    CHECK(active->defaultValue == "1");

    const decgen::Key* sound = FindKey(*lamp, "SoundPath");
    REQUIRE(sound != nullptr);
    CHECK(sound->type == "sound");
    CHECK(sound->help.empty());

    const decgen::Key* type = FindKey(*lamp, "Type");
    REQUIRE(type != nullptr);
    CHECK(type->type == "choices");
    REQUIRE(type->choices.size() == 3);
    CHECK(type->choices[1].label == "Spot light");
    CHECK(type->choices[2].value == "Dir");
    CHECK(type->defaultValue == "Dir");

    CHECK(FindKey(*lamp, "Steps") != nullptr);
    CHECK(FindKey(*lamp, "Steps")->type == "integer");

    const decgen::Key* shadows = FindKey(*lamp, "CastShadows");
    REQUIRE(shadows != nullptr);
    CHECK(shadows->choices.size() == 3);
    CHECK(shadows->choices[0].value.empty());

    REQUIRE(lamp->ports.size() == 3);
    CHECK(lamp->ports[0].help == "Turn the light on.");
    CHECK(lamp->ports[1].type == "float");
    CHECK(lamp->ports[1].help == "Set the brightness multiplier.");
    CHECK(!lamp->ports[2].input);
}

TEST_CASE("dec-gen: one class under two names, inheritance, references and bases")
{
    const char* engine = R"h(
K_ENTITY(Point, Name="StaticMeshEntity", Description="Model.", Exclude="AnimGraph, Play")
K_ENTITY(Point, Description="Animated model.")
class SkinnedModelEntity : public Entity
{
    K_KEY(Model, studio)
    K_KEY(AnimGraph, animgraph)
    K_INPUT(Play)
};
)h";
    const char* game = R"h(
// Something the player can use.
K_BASE(Name="Interactable")
class InteractableEntity : public SkinnedModelEntity
{
    K_KEY(Prompt, string)
};

K_ENTITY(Solid, Bases="Targetname")
class BedEntity final : public InteractableEntity, public IUsable
{
};
)h";
    decgen::ScanResult r;
    decgen::ScanHeader(engine, "engine/ent_model.h", r, true);
    decgen::ScanHeader(game, "src/ent_bed.h", r);
    decgen::Resolve(r);
    REQUIRE(r.errors.empty());

    const decgen::Class* staticMesh = FindClass(r, "StaticMeshEntity");
    REQUIRE(staticMesh != nullptr);
    CHECK(FindKey(*staticMesh, "Model") != nullptr);
    CHECK(FindKey(*staticMesh, "AnimGraph") == nullptr);
    CHECK(staticMesh->ports.empty());
    CHECK(FindClass(r, "SkinnedModelEntity")->ports.size() == 1);

    const decgen::Class* interactable = FindClass(r, "Interactable");
    REQUIRE(interactable != nullptr);
    CHECK(interactable->kind == decgen::Kind::Base);
    CHECK(interactable->description == "Something the player can use.");
    REQUIRE(interactable->bases.size() == 1);
    CHECK(interactable->bases[0] == "SkinnedModelEntity"); // from the reference scan

    const decgen::Class* bed = FindClass(r, "BedEntity");
    REQUIRE(bed != nullptr);
    CHECK(bed->kind == decgen::Kind::Solid);
    REQUIRE(bed->bases.size() == 2);
    CHECK(bed->bases[0] == "Targetname");
    CHECK(bed->bases[1] == "Interactable");

    decgen::WriteOptions options;
    options.fileName = "game.dec";
    options.group = "Game";
    const std::string dec = decgen::WriteDec(r, options);
    CHECK(dec.find("@Group \"Game\"") != std::string::npos);
    CHECK(dec.find("@BaseClass base(SkinnedModelEntity) = Interactable") != std::string::npos);
    CHECK(dec.find("= BedEntity") != std::string::npos);
    CHECK(dec.find("StaticMeshEntity") == std::string::npos); // reference classes aren't written
}

TEST_CASE("dec-gen: writes the .dec layout the editor reads")
{
    decgen::ScanResult r;
    decgen::ScanHeader(kLightHeader, "ent_lamp.h", r);
    decgen::Resolve(r);
    decgen::WriteOptions options;
    options.fileName = "kes.dec";
    options.group = "Engine";
    options.includes = { "base.dec" };
    const std::string dec = decgen::WriteDec(r, options);
    CHECK(dec.find("@include \"base.dec\"\n") != std::string::npos);
    CHECK(dec.find("@PointClass base(Targetname, Angles) group(\"Engine/Lights\") color(255 220 80) size(-6 -6 -6, 6 6 6)\n"
                   "\t= LampEntity : \"Light. Second description line.\"\n[\n") != std::string::npos);
    CHECK(dec.find("\tRange(float) : \"Range (m)\" : 10 : \"Point/spot reach.\"\n") != std::string::npos);
    CHECK(dec.find("\tColor(vector) : \"Color (0-1)\" : \"1 0.5 -0.25\"\n") != std::string::npos);
    CHECK(dec.find("\tSoundPath(sound) : \"Sound\"\n") != std::string::npos);
    CHECK(dec.find("\tCastShadows(choices) : \"Cast Shadows\" : \"\" =\n\t[\n\t\t\"\" : \"Default\"\n") != std::string::npos);
    CHECK(dec.find("\tinput SetIntensity(float) : \"Set the brightness multiplier.\"\n") != std::string::npos);
    CHECK(dec.find("\toutput OnBroken(void)\n") != std::string::npos);
}

TEST_CASE("dec-gen: markup mistakes are reported with file and line")
{
    decgen::ScanResult r;
    decgen::ScanHeader("K_KEY(Loose, string)\n", "a.h", r);
    decgen::ScanHeader("K_ENTITY(Point)\nclass A : public Entity\n{\n    K_PROPERTY()\n    Widget widget;\n};\n", "b.h", r);
    decgen::ScanHeader("K_ENTITY(Point)\nclass A : public Entity\n{\n};\n", "c.h", r);
    decgen::ScanHeader("K_ENTITY(Sphere)\nclass S : public Entity\n{\n    K_KEY(Model)\n};\n", "d.h", r);
    decgen::Resolve(r);
    REQUIRE(r.errors.size() == 5);
    CHECK(r.errors[0].rfind("a.h:1:", 0) == 0);
    CHECK(r.errors[1].rfind("d.h:1:", 0) == 0); // kind
    CHECK(r.errors[2].rfind("d.h:4:", 0) == 0); // K_KEY without type
    CHECK(r.errors[3].find("Widget") != std::string::npos); // unknown member type
    CHECK(r.errors[4].find("class A is also defined") != std::string::npos);
}
