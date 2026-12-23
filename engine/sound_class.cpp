#include "sound_class.h"
#include <algorithm>
#include <cmath>
#include <sstream>
#include "text_block_file.h"
#include "text_parse_utils.h"

namespace
{
    float ReadFloat(const std::string& text, float fallback, float min, float max)
    {
        const float value = textparse::ParseFloat(text, fallback);
        return std::isfinite(value) ? std::clamp(value, min, max) : fallback;
    }

    void ReadBlock(const TextBlock& block, SoundClassData& out)
    {
        out = {};
        auto get = [&block](const char* key) { return FindTextBlockProperty(block, key); };
        if (const std::string* v = get("Parent"))
            out.parent = textparse::ParseString(*v);
        if (const std::string* v = get("Bus"))
            out.overrideBus = ParseAudioBus(textparse::ParseString(*v), out.bus);
        if (const std::string* v = get("Volume"))
            out.volume = ReadFloat(*v, out.volume, 0.0f, kSoundClassMaxVolume);
        if (const std::string* v = get("Pitch"))
            out.pitch = ReadFloat(*v, out.pitch, kSoundClassMinPitch, kSoundClassMaxPitch);
        if (const std::string* v = get("LowPassFrequency"))
            out.lowPassFrequency = ReadFloat(*v, out.lowPassFrequency, 20.0f, kSoundClassNoLowPass);
        if (const std::string* v = get("DistanceScale"))
            out.distanceScale = ReadFloat(*v, out.distanceScale, kSoundClassMinDistanceScale, kSoundClassMaxDistanceScale);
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
    std::vector<TextBlock> blocks;
    if (!ParseTextBlocks(text, blocks, outError))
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
