#pragma once
#include <string>
#include <vector>

// Acoustic values are Steam Audio IPLMaterial bands (~400 Hz, 2.5 kHz, 15 kHz).
struct PhysicsMaterialData
{
    float absorption[3] = { 0.10f, 0.20f, 0.30f };
    float scattering = 0.05f;
    float transmission[3] = { 0.100f, 0.050f, 0.030f };
    float density = 1000.0f; // kg/m3
};

struct PhysicsMaterialPreset
{
    const char* name;
    PhysicsMaterialData data;
};

const std::vector<PhysicsMaterialPreset>& PhysicsMaterialPresets();

bool ParsePhysicsMaterial(const std::string& text, PhysicsMaterialData& out, std::string* outError = nullptr);
std::string WritePhysicsMaterial(const PhysicsMaterialData& material);
bool LoadPhysicsMaterialFile(const char* path, PhysicsMaterialData& out, std::string* outError = nullptr);
