#include "test_framework.h"
#include <algorithm>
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

namespace
{
    const char* kComponentHeader = R"h(
K_ENUM()
enum class Mode
{
    K_VALUE(Value="0")
    Steady,
    Pulse,
};

struct LampComponent
{
    K_COMPONENT(Lamp)
    K_PROPERTY(Min=0, Max=10, Aliases="Intensity")
    float brightness = 1.0f;
    K_PROPERTY()
    Mode mode = Mode::Steady;
    K_KEY(Style, string)
    K_INPUT(TurnOn)
    K_OUTPUT(OnLit)
};

struct SwitchComponent
{
    K_COMPONENT(Switch)
    K_PROPERTY()
    bool startOn = false;
    K_INPUT(TurnOn)
    K_INPUT(Toggle)
};

K_ENTITY(Point, Name="LampEntity", Group="Lights", Components="Lamp, Switch", Defaults={ "Brightness" : "2" }, Exclude="Style")
)h";
}

TEST_CASE("dec-gen: classes made of components list their components' keys and ports")
{
    decgen::ScanResult r;
    decgen::ScanHeader(kComponentHeader, "src/lamp.h", r);
    decgen::Resolve(r);
    REQUIRE(r.errors.empty());
    REQUIRE(r.classes.size() == 3);
    CHECK(r.classes[0].kind == decgen::Kind::Component);
    CHECK(r.classes[0].name == "Lamp");
    CHECK(r.classes[0].cppClass == "LampComponent");
    CHECK(r.classes[0].keys[0].member == "brightness");
    CHECK(r.classes[0].keys[0].cppType == "float");
    CHECK(r.classes[0].keys[0].minValue == "0");
    CHECK(r.classes[0].keys[0].maxValue == "10");
    REQUIRE(r.classes[0].keys[0].aliases.size() == 1);
    CHECK(r.classes[0].keys[0].aliases[0] == "Intensity");
    CHECK(r.classes[0].keys[2].member.empty());
    CHECK((r.enums.at("Mode").enumerators == std::vector<std::string>{ "Steady", "Pulse" }));

    const decgen::Class& lamp = r.classes[2];
    CHECK(lamp.kind == decgen::Kind::Point);
    CHECK(lamp.cppClass.empty());
    CHECK((lamp.components == std::vector<std::string>{ "Lamp", "Switch" }));
    REQUIRE(lamp.keys.size() == 3);
    CHECK(lamp.keys[0].key == "Brightness");
    CHECK(lamp.keys[0].defaultValue == "2");
    CHECK(lamp.keys[1].key == "Mode");
    CHECK(lamp.keys[1].defaultValue == "0");
    CHECK(lamp.keys[2].key == "StartOn");
    REQUIRE(lamp.ports.size() == 3);
    CHECK(lamp.ports[0].name == "TurnOn");
    CHECK(lamp.ports[1].name == "OnLit");
    CHECK(lamp.ports[2].name == "Toggle");

    decgen::WriteOptions options;
    options.fileName = "game.dec";
    const std::string dec = decgen::WriteDec(r, options);
    CHECK(dec.find("= Lamp\n") == std::string::npos);
    CHECK(dec.find("@PointClass group(\"Lights\")\n\t= LampEntity\n[\n\tBrightness(float) : \"Brightness\" : 2\n") != std::string::npos);
    CHECK(dec.find("\tinput TurnOn(void)\n\toutput OnLit(void)\n\tinput Toggle(void)\n]") != std::string::npos);
}

TEST_CASE("dec-gen: component markup mistakes")
{
    decgen::ScanResult r;
    decgen::ScanHeader("K_COMPONENT(Loose)\n", "a.h", r);
    decgen::ScanHeader("K_ENTITY(Point, Name=\"A\", Components=\"Missing\")\n", "b.h", r);
    decgen::ScanHeader("struct X\n{\n    K_COMPONENT(X)\n    K_PROPERTY()\n    float speed;\n};\n"
                       "struct Y\n{\n    K_COMPONENT(Y)\n    K_PROPERTY()\n    float speed;\n    K_PROPERTY(Max=2)\n    bool on;\n};\n"
                       "K_ENTITY(Point, Name=\"B\", Components=\"X, Y\", Defaults={ \"Nope\" : \"1\" })\n", "c.h", r);
    decgen::ScanHeader("struct Z\n{\n    K_COMPONENT(Z)\n    K_PROPERTY()\n    Widget widget;\n};\n", "d.h", r);
    decgen::ScanHeader("K_ENTITY(Point, Components=\"X\")\n", "e.h", r);
    decgen::Resolve(r);
    auto has = [&](const std::string& prefix, const std::string& text)
    {
        return std::any_of(r.errors.begin(), r.errors.end(),
            [&](const std::string& e) { return e.rfind(prefix, 0) == 0 && e.find(text) != std::string::npos; });
    };
    CHECK(has("a.h:1:", "K_COMPONENT must be"));
    CHECK(has("e.h:1:", "needs a Name="));
    CHECK(has("b.h:1:", "no K_COMPONENT(Missing)"));
    CHECK(has("c.h:", "Y.On: Min/Max are for numbers"));
    CHECK(has("c.h:", "B: Defaults names Nope"));
    CHECK(has("c.h:", "B: key Speed declared twice"));
    CHECK(has("d.h:", "Z.Widget: component members must be"));
}

TEST_CASE("dec-gen: C++ names carry their namespaces and enclosing classes")
{
    decgen::ScanResult r;
    decgen::ScanHeader(R"h(
namespace fs = std::filesystem;
using namespace std;
namespace game
{
    namespace detail { struct Helper; }
    struct LampComponent
    {
        K_COMPONENT(Lamp)
        K_PROPERTY()
        float brightness = 1.0f;
        K_INPUT(TurnOn)
    };
    struct Outer
    {
        struct InnerComponent
        {
            K_COMPONENT(Inner)
        };
    };
    K_BASE(Name="Targetable")
    class Target {};
    K_ENTITY(Point)
    class Child : public Target {};
}
namespace { struct HiddenComponent { K_COMPONENT(Hidden) }; }
namespace a::b { struct DeepComponent { K_COMPONENT(Deep) }; }
struct GlobalComponent { K_COMPONENT(Global) };
)h",
        "src/names.h", r);
    decgen::Resolve(r);
    REQUIRE(r.errors.empty());
    CHECK(FindClass(r, "Lamp")->cppClass == "game::LampComponent");
    CHECK(FindClass(r, "Inner")->cppClass == "game::Outer::InnerComponent");
    CHECK(FindClass(r, "Hidden")->cppClass == "HiddenComponent");
    CHECK(FindClass(r, "Deep")->cppClass == "a::b::DeepComponent");
    CHECK(FindClass(r, "Global")->cppClass == "GlobalComponent");
    const decgen::Class* child = FindClass(r, "Child");
    REQUIRE(child != nullptr);
    CHECK(child->cppClass == "game::Child");
    CHECK(std::find(child->bases.begin(), child->bases.end(), "Targetable") != child->bases.end());

    const std::string cpp = decgen::WriteCpp(r, {});
    CHECK(cpp.find("registry.AddComponent<game::LampComponent>();") != std::string::npos);
    CHECK(cpp.find("entitykeys::ApplyFloat(static_cast<game::LampComponent*>(p)->brightness") != std::string::npos);
    CHECK(cpp.find("static_cast<game::LampComponent*>(p)->InputTurnOn(in);") != std::string::npos);
    CHECK(cpp.find("registry.AddComponent<game::Outer::InnerComponent>();") != std::string::npos);
}

TEST_CASE("dec-gen: a class with an empty component list is still registered")
{
    decgen::ScanResult r;
    decgen::ScanHeader("K_ENTITY(Point, Name=\"Marker\", Components=\"\")\n", "src/marker.h", r);
    decgen::Resolve(r);
    REQUIRE(r.errors.empty());
    CHECK(decgen::HasRuntimeMarkup(r));
    const std::string cpp = decgen::WriteCpp(r, {});
    CHECK(cpp.find("registry.AddClass({ \"Marker\", false, {  }, {  } });") != std::string::npos);
    CHECK(cpp.find("(void)registry;") == std::string::npos);

    decgen::ScanHeader("K_ENTITY(Point, Name=\"Empty\", Components=\"\", Defaults={ \"Speed\" : \"1\" })\n", "src/empty.h", r);
    decgen::Resolve(r);
    CHECK(std::any_of(r.errors.begin(), r.errors.end(), [](const std::string& e)
        { return e.find("Empty: Defaults names Speed") != std::string::npos; }));
}

TEST_CASE("dec-gen: writes C++ that registers components and their classes")
{
    decgen::ScanResult r;
    decgen::ScanHeader(kComponentHeader, "C:/game/src/lamp.h", r);
    decgen::Resolve(r);
    REQUIRE(r.errors.empty());
    CHECK(decgen::HasRuntimeMarkup(r));
    decgen::CppOptions options;
    options.function = "RegisterGameTypes";
    options.autoRegister = true;
    const std::string cpp = decgen::WriteCpp(r, options);
    CHECK(cpp.find("#include \"C:/game/src/lamp.h\"\n") != std::string::npos);
    CHECK(cpp.find("void RegisterGameTypes(EntityClassRegistry& registry)\n{\n") != std::string::npos);
    CHECK(cpp.find("ComponentType& type = registry.AddComponent<LampComponent>();") != std::string::npos);
    CHECK(cpp.find("{ \"Brightness\", [](void* p, const std::string& v) { return entitykeys::ApplyFloat(static_cast<LampComponent*>(p)->brightness, v, double(0), double(10)); } },") != std::string::npos);
    CHECK(cpp.find("{ \"Intensity\", [](void* p, const std::string& v) { return entitykeys::ApplyFloat(") != std::string::npos);
    CHECK(cpp.find("using E = std::remove_cvref_t<decltype(LampComponent::mode)>; return entitykeys::ApplyEnum<E>(static_cast<LampComponent*>(p)->mode, v, { { \"0\", E::Steady }, { \"Pulse\", E::Pulse } });") != std::string::npos);
    CHECK(cpp.find("return static_cast<LampComponent*>(p)->ApplyKey(\"Style\", v);") != std::string::npos);
    CHECK(cpp.find("{ \"TurnOn\", \"void\", [](void* p, const EntityInput& in) { static_cast<SwitchComponent*>(p)->InputTurnOn(in); } },") != std::string::npos);
    CHECK(cpp.find("{ \"OnLit\", \"void\" },") != std::string::npos);
    CHECK(cpp.find("registry.AddClass({ \"LampEntity\", false, { \"Lamp\", \"Switch\" }, { { \"Brightness\", \"2\" } } });") != std::string::npos);
    CHECK(cpp.find("AddEntityTypeRegistration(&RegisterGameTypes)") != std::string::npos);

    decgen::ScanResult empty;
    decgen::ScanHeader(kComponentHeader, "engine/lamp.h", empty, true);
    decgen::Resolve(empty);
    CHECK(!decgen::HasRuntimeMarkup(empty));
    options.autoRegister = false;
    const std::string stub = decgen::WriteCpp(empty, options);
    CHECK(stub.find("(void)registry;") != std::string::npos);
    CHECK(stub.find("#include \"engine/lamp.h\"") == std::string::npos);
    CHECK(stub.find("AddEntityTypeRegistration") == std::string::npos);
}
