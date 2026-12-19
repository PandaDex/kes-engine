#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "ecs_reflection.h"
#include "reflection.h"

K_ENUM()
enum class TestLampMode : uint8_t
{
    K_VALUE(Value = "0", Label = "Steady")
    Steady,
    K_VALUE(Value = "1", Label = "Flicker")
    Flicker,
    Pulse,
};

struct TestLampComponent
{
    K_COMPONENT(TestLamp)
    K_PROPERTY(Label = "Brightness", Min = 0, Max = 10, Aliases = "Intensity, Power")
    float brightness = 1.0f;
    K_PROPERTY(Min = 1, Max = 8)
    int steps = 4;
    K_PROPERTY()
    bool enabled = true;
    K_PROPERTY()
    std::string label;
    K_PROPERTY()
    Vector3 color = { 1.0f, 1.0f, 1.0f };
    K_PROPERTY()
    TestLampMode mode = TestLampMode::Steady;
    K_KEY(Style, string)
    K_INPUT(TurnOn)
    K_INPUT(TurnOff)
    K_OUTPUT(OnLit)

    std::string style;
    std::string lastValue;
    int turnedOn = 0;
    int keysChanged = 0;

    bool ApplyKey(std::string_view key, const std::string& value)
    {
        if (key != "Style")
            return false;
        style = value;
        return true;
    }
    void InputTurnOn(const EntityInput& input)
    {
        enabled = true;
        lastValue = input.value;
        ++turnedOn;
    }
    void InputTurnOff(const EntityInput&) { enabled = false; }
    void OnKeysChanged(const EntityContext&) { ++keysChanged; }
};

struct TestSwitchComponent
{
    K_COMPONENT(TestSwitch)
    K_PROPERTY()
    bool startOn = false;
    K_INPUT(TurnOn)
    K_INPUT(Detach)

    int turnedOn = 0;

    void InputTurnOn(const EntityInput&) { ++turnedOn; }
    void InputDetach(const EntityInput& input) { input.world.Remove<TestSwitchComponent>(input.self); }
};

struct TestReceiverComponent
{
    K_COMPONENT(TestReceiver)
    K_INPUT(TurnOn)
    K_INPUT(SetLevel, float)
    K_OUTPUT(OnLit)

    struct Received
    {
        std::string input;
        std::string value;
        EntityHandle caller;
        EntityHandle activator;
    };
    std::vector<Received> received;

    void InputTurnOn(const EntityInput& input);
    void InputSetLevel(const EntityInput& input) { received.push_back({ "SetLevel", std::string(input.value), input.caller, input.activator }); }
};

K_ENTITY(Point, Name = "TestLampEntity", Components = "TestLamp, TestSwitch", Defaults = { "Brightness" : "2", "Style" : "neon" })
K_ENTITY(Solid, Name = "TestBareLamp", Components = "TestLamp")
K_ENTITY(Point, Name = "TestReceiverEntity", Components = "TestReceiver")

void RegisterTestEntityTypes(EntityClassRegistry& registry);
