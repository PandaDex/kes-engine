#include "physics_material.h"
#include <algorithm>
#include <sstream>
#include "text_block_file.h"
#include "text_parse_utils.h"

namespace
{
    void ReadBands(const std::string* text, float out[3])
    {
        if (!text)
            return;
        float values[4] = { out[0], out[1], out[2], 0.0f };
        textparse::ParseColor4(*text, values, values);
        for (int i = 0; i < 3; ++i)
            out[i] = std::clamp(values[i], 0.0f, 1.0f);
    }

    std::string Bands(const float v[3])
    {
        std::ostringstream o;
        o << '"' << v[0] << ',' << v[1] << ',' << v[2] << '"';
        return o.str();
    }

    PhysicsMaterialPreset Preset(const char* name, float a0, float a1, float a2, float t0, float t1, float t2, float density)
    {
        PhysicsMaterialPreset p{ name, {} };
        p.data.absorption[0] = a0;
        p.data.absorption[1] = a1;
        p.data.absorption[2] = a2;
        p.data.scattering = 0.05f;
        p.data.transmission[0] = t0;
        p.data.transmission[1] = t1;
        p.data.transmission[2] = t2;
        p.data.density = density;
        return p;
    }
}

const std::vector<PhysicsMaterialPreset>& PhysicsMaterialPresets()
{
    static const std::vector<PhysicsMaterialPreset> presets = {
        Preset("Generic", 0.10f, 0.20f, 0.30f, 0.100f, 0.050f, 0.030f, 1000.0f),
        Preset("Brick", 0.03f, 0.04f, 0.07f, 0.015f, 0.015f, 0.015f, 1900.0f),
        Preset("Concrete", 0.05f, 0.07f, 0.08f, 0.015f, 0.002f, 0.001f, 2400.0f),
        Preset("Ceramic", 0.01f, 0.02f, 0.02f, 0.060f, 0.044f, 0.011f, 2300.0f),
        Preset("Gravel", 0.60f, 0.70f, 0.80f, 0.031f, 0.012f, 0.008f, 1600.0f),
        Preset("Carpet", 0.24f, 0.69f, 0.73f, 0.020f, 0.005f, 0.003f, 300.0f),
        Preset("Glass", 0.06f, 0.03f, 0.02f, 0.060f, 0.044f, 0.011f, 2500.0f),
        Preset("Plaster", 0.12f, 0.06f, 0.04f, 0.056f, 0.056f, 0.004f, 850.0f),
        Preset("Wood", 0.11f, 0.07f, 0.06f, 0.070f, 0.014f, 0.005f, 600.0f),
        Preset("Metal", 0.20f, 0.07f, 0.06f, 0.200f, 0.025f, 0.010f, 7850.0f),
        Preset("Rock", 0.13f, 0.20f, 0.24f, 0.015f, 0.002f, 0.001f, 2600.0f),
    };
    return presets;
}

bool ParsePhysicsMaterial(const std::string& text, PhysicsMaterialData& out, std::string* outError)
{
    out = {};
    std::istringstream in(text);
    std::string line;
    bool inBlock = false;
    bool found = false;
    TextBlock block;
    while (std::getline(in, line))
    {
        const std::string t = textparse::Trim(line);
        if (!inBlock && t.rfind("PhysicsMaterial", 0) == 0 && t.find('{') != std::string::npos)
        {
            inBlock = found = true;
            continue;
        }
        if (inBlock && t == "}")
            break;
        const size_t eq = t.find('=');
        if (inBlock && eq != std::string::npos)
            block.properties.push_back({ textparse::Trim(t.substr(0, eq)), textparse::Trim(t.substr(eq + 1)) });
    }
    if (!found)
    {
        if (outError)
            *outError = "No PhysicsMaterial block";
        return false;
    }
    if (const std::string* density = FindTextBlockProperty(block, "Density"))
        out.density = std::max(0.0f, textparse::ParseFloat(*density, out.density));
    if (const std::string* scattering = FindTextBlockProperty(block, "Scattering"))
        out.scattering = std::clamp(textparse::ParseFloat(*scattering, out.scattering), 0.0f, 1.0f);
    ReadBands(FindTextBlockProperty(block, "Absorption"), out.absorption);
    ReadBands(FindTextBlockProperty(block, "Transmission"), out.transmission);
    return true;
}

std::string WritePhysicsMaterial(const PhysicsMaterialData& m)
{
    std::ostringstream o;
    o << "PhysicsMaterial {\n";
    o << "    Density = " << m.density << "\n";
    o << "    Absorption = " << Bands(m.absorption) << "\n";
    o << "    Scattering = " << m.scattering << "\n";
    o << "    Transmission = " << Bands(m.transmission) << "\n";
    o << "}\n";
    return o.str();
}

bool LoadPhysicsMaterialFile(const char* path, PhysicsMaterialData& out, std::string* outError)
{
    std::vector<TextBlock> blocks;
    out = {};
    if (!LoadTextBlockFile(path, blocks, outError))
        return false;
    for (const TextBlock& block : blocks)
    {
        if (block.type != "PhysicsMaterial")
            continue;
        std::ostringstream text;
        text << "PhysicsMaterial {\n";
        for (const TextBlockProperty& p : block.properties)
            text << p.key << " = " << p.value << "\n";
        text << "}\n";
        return ParsePhysicsMaterial(text.str(), out, outError);
    }
    if (outError)
        *outError = "No PhysicsMaterial block";
    return false;
}
