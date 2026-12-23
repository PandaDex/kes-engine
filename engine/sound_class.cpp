#include "sound_class.h"
#include <algorithm>
#include <sstream>
#include "text_block_file.h"
#include "text_parse_utils.h"

namespace
{
    void ReadBlock(const TextBlock& block, SoundClassData& out)
    {
        out = {};
        auto get = [&block](const char* key) { return FindTextBlockProperty(block, key); };
        if (const std::string* v = get("Parent"))
            out.parent = textparse::ParseString(*v);
        if (const std::string* v = get("Bus"))
            out.overrideBus = ParseAudioBus(textparse::ParseString(*v), out.bus);
        if (const std::string* v = get("Volume"))
            out.volume = std::max(0.0f, textparse::ParseFloat(*v, out.volume));
        if (const std::string* v = get("Pitch"))
            out.pitch = std::clamp(textparse::ParseFloat(*v, out.pitch), 0.01f, 8.0f);
        if (const std::string* v = get("LowPassFrequency"))
            out.lowPassFrequency = std::clamp(textparse::ParseFloat(*v, out.lowPassFrequency), 20.0f, kSoundClassNoLowPass);
        if (const std::string* v = get("DistanceScale"))
            out.distanceScale = std::max(0.01f, textparse::ParseFloat(*v, out.distanceScale));
        if (const std::string* v = get("PlayWhilePaused"))
            out.playWhilePaused = textparse::ParseBool(*v, out.playWhilePaused);
        if (const std::string* v = get("AlwaysPlay"))
            out.alwaysPlay = textparse::ParseBool(*v, out.alwaysPlay);
        if (const std::string* v = get("Occlusion"))
            out.occlusion = textparse::ParseBool(*v, out.occlusion);
        if (const std::string* v = get("Reflections"))
            out.reflections = textparse::ParseBool(*v, out.reflections);
    }
}

bool ParseAudioBus(const std::string& name, AudioBus& out)
{
    for (size_t index = 0; index < static_cast<size_t>(AudioBus::Count); ++index)
    {
        if (name == AudioBusName(static_cast<AudioBus>(index)))
        {
            out = static_cast<AudioBus>(index);
            return true;
        }
    }
    return false;
}

SoundClassProperties CombineSoundClass(const SoundClassProperties& parent, const SoundClassData& child)
{
    SoundClassProperties out = parent;
    if (child.overrideBus)
    {
        out.overrideBus = true;
        out.bus = child.bus;
    }
    out.volume *= child.volume;
    out.pitch *= child.pitch;
    out.lowPassFrequency = std::min(out.lowPassFrequency, child.lowPassFrequency);
    out.distanceScale *= child.distanceScale;
    out.playWhilePaused = out.playWhilePaused || child.playWhilePaused;
    out.alwaysPlay = out.alwaysPlay || child.alwaysPlay;
    out.occlusion = out.occlusion && child.occlusion;
    out.reflections = out.reflections && child.reflections;
    return out;
}

bool ParseSoundClass(const std::string& text, SoundClassData& out, std::string* outError)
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
        if (!inBlock && t.rfind("SoundClass", 0) == 0 && t.find('{') != std::string::npos)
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
            *outError = "No SoundClass block";
        return false;
    }
    ReadBlock(block, out);
    return true;
}

std::string WriteSoundClass(const SoundClassData& c)
{
    std::ostringstream o;
    o << "SoundClass {\n";
    if (!c.parent.empty())
        o << "    Parent = " << textparse::Quote(c.parent) << "\n";
    if (c.overrideBus)
        o << "    Bus = " << textparse::Quote(AudioBusName(c.bus)) << "\n";
    o << "    Volume = " << c.volume << "\n";
    o << "    Pitch = " << c.pitch << "\n";
    o << "    LowPassFrequency = " << c.lowPassFrequency << "\n";
    o << "    DistanceScale = " << c.distanceScale << "\n";
    o << "    PlayWhilePaused = " << (c.playWhilePaused ? 1 : 0) << "\n";
    o << "    AlwaysPlay = " << (c.alwaysPlay ? 1 : 0) << "\n";
    o << "    Occlusion = " << (c.occlusion ? 1 : 0) << "\n";
    o << "    Reflections = " << (c.reflections ? 1 : 0) << "\n";
    o << "}\n";
    return o.str();
}

bool LoadSoundClassFile(const char* path, SoundClassData& out, std::string* outError)
{
    std::vector<TextBlock> blocks;
    out = {};
    if (!LoadTextBlockFile(path, blocks, outError))
        return false;
    for (const TextBlock& block : blocks)
    {
        if (block.type != "SoundClass")
            continue;
        ReadBlock(block, out);
        return true;
    }
    if (outError)
        *outError = "No SoundClass block";
    return false;
}
