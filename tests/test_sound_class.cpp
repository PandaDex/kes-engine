#include "test_framework.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include "audio_system.h"
#include "sound_class.h"
#include "sound_file.h"

namespace
{
    bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

    void WriteText(const std::string& path, const std::string& text)
    {
        std::ofstream file(path, std::ios::binary);
        file << text;
    }

    std::string Slashed(const std::string& path) { return std::filesystem::path(path).generic_string(); }
}

TEST_CASE("sound class: text round trip, clamped values, defaults")
{
    SoundClassData c;
    c.parent = "sounds/classes/master.sndclass";
    c.overrideBus = true;
    c.bus = AudioBus::Ambient;
    c.volume = 0.7f;
    c.pitch = 1.2f;
    c.lowPassFrequency = 1500.0f;
    c.distanceScale = 2.0f;
    c.playWhilePaused = true;
    c.alwaysPlay = true;
    c.occlusion = false;
    c.reflections = false;

    SoundClassData read;
    REQUIRE(ParseSoundClass(WriteSoundClass(c), read));
    CHECK(read.parent == c.parent);
    CHECK(read.overrideBus);
    CHECK(read.bus == AudioBus::Ambient);
    CHECK(Near(read.volume, 0.7f));
    CHECK(Near(read.pitch, 1.2f));
    CHECK(Near(read.lowPassFrequency, 1500.0f));
    CHECK(Near(read.distanceScale, 2.0f));
    CHECK(read.playWhilePaused && read.alwaysPlay);
    CHECK(!read.occlusion && !read.reflections);

    REQUIRE(ParseSoundClass("SoundClass {\n    Volume = -2\n    LowPassFrequency = 5\n    Bus = \"Nope\"\n}\n", read));
    CHECK(Near(read.volume, 0.0f));
    CHECK(Near(read.lowPassFrequency, 20.0f));
    CHECK(!read.overrideBus);
    CHECK(Near(read.pitch, 1.0f));
    CHECK(read.occlusion && read.reflections);
    CHECK(!ParseSoundClass("Nothing {\n}\n", read));
}

TEST_CASE("sound class: text follows the shared block rules")
{
    SoundClassData read;
    REQUIRE(ParseSoundClass("SoundClass\n{\n    Bus = \"Music\" # routing\n    Occlusion = 0 // off\n}\n", read));
    CHECK(read.overrideBus && read.bus == AudioBus::Music);
    CHECK(!read.occlusion);
    CHECK(!ParseSoundClass("SoundClass {\n    Volume = 0.5\n", read));
}

TEST_CASE("sound class: non-finite and out of range values are rejected or clamped")
{
    SoundClassData read;
    REQUIRE(ParseSoundClass("SoundClass {\n    Pitch = nan\n    Volume = inf\n    DistanceScale = 500\n}\n", read));
    CHECK(Near(read.pitch, 1.0f));
    CHECK(Near(read.volume, 1.0f));
    CHECK(Near(read.distanceScale, kSoundClassMaxDistanceScale));
    REQUIRE(ParseSoundClass("SoundClass {\n    Volume = 9\n}\n", read));
    CHECK(Near(read.volume, kSoundClassMaxVolume));
}

TEST_CASE("sound class: children multiply, filter and inherit from the parent")
{
    SoundClassData parent;
    parent.overrideBus = true;
    parent.bus = AudioBus::Music;
    parent.volume = 0.5f;
    parent.lowPassFrequency = 4000.0f;
    parent.playWhilePaused = true;
    parent.reflections = false;

    SoundClassData child;
    child.volume = 0.5f;
    child.pitch = 2.0f;
    child.lowPassFrequency = 8000.0f;
    child.distanceScale = 3.0f;

    const SoundClassProperties p = CombineSoundClass(CombineSoundClass({}, parent), child);
    CHECK(p.overrideBus && p.bus == AudioBus::Music);
    CHECK(Near(p.volume, 0.25f));
    CHECK(Near(p.pitch, 2.0f));
    CHECK(Near(p.lowPassFrequency, 4000.0f));
    CHECK(Near(p.distanceScale, 3.0f));
    CHECK(p.playWhilePaused);
    CHECK(!p.reflections && p.occlusion);

    child.overrideBus = true;
    child.bus = AudioBus::Voice;
    CHECK(CombineSoundClass(CombineSoundClass({}, parent), child).bus == AudioBus::Voice);
}

TEST_CASE("snd: the sound class survives a save")
{
    kestest::TempDir dir;
    SoundFileData sound;
    sound.sampleRate = 48000;
    sound.channels = 1;
    sound.samples.assign(480, 0.25f);
    sound.soundClass = "sounds/classes/sfx.sndclass";
    const std::string path = dir.File("a.snd");
    REQUIRE(SaveSndFile(path.c_str(), sound));

    SoundFileData read;
    REQUIRE(LoadSndFile(path.c_str(), read));
    CHECK(read.soundClass == sound.soundClass);
    CHECK(read.frameCount == 480);
}

TEST_CASE("snd: a sound without a class is written as version 2")
{
    kestest::TempDir dir;
    SoundFileData sound;
    sound.sampleRate = 48000;
    sound.channels = 1;
    sound.samples.assign(480, 0.25f);
    const std::string path = dir.File("plain.snd");
    REQUIRE(SaveSndFile(path.c_str(), sound));
    const std::vector<uint8_t> bytes = kestest::ReadBytes(path);
    REQUIRE(bytes.size() > 8);
    CHECK(bytes[4] == 2);

    SoundFileData read;
    REQUIRE(LoadSndFile(path.c_str(), read));
    CHECK(read.soundClass.empty());
    CHECK(read.frameCount == 480);
}

TEST_CASE("audio: sound classes resolve through parents and runtime scales")
{
    kestest::TempDir dir;
    const std::string master = dir.File("master.sndclass");
    const std::string sfx = dir.File("sfx.sndclass");
    WriteText(master, "SoundClass {\n    Bus = \"Ambient\"\n    Volume = 0.5\n}\n");
    WriteText(sfx, "SoundClass {\n    Parent = \"" + Slashed(master) + "\"\n    Volume = 0.5\n    LowPassFrequency = 1000\n}\n");

    AudioSystem audio;
    REQUIRE(audio.LoadSoundClass(sfx.c_str()));
    const SoundClassProperties* p = audio.GetSoundClassProperties(sfx.c_str());
    REQUIRE(p);
    CHECK(Near(p->volume, 0.25f));
    CHECK(p->overrideBus && p->bus == AudioBus::Ambient);
    CHECK(Near(p->lowPassFrequency, 1000.0f));

    REQUIRE(audio.SetSoundClassVolume(master.c_str(), 0.0f));
    CHECK(Near(audio.GetSoundClassProperties(sfx.c_str())->volume, 0.0f));
    CHECK(Near(audio.GetSoundClassVolume(master.c_str()), 0.0f));
    REQUIRE(audio.SetSoundClassPitch(sfx.c_str(), 1.5f));
    CHECK(Near(audio.GetSoundClassProperties(sfx.c_str())->pitch, 1.5f));
    CHECK(Near(audio.GetSoundClassProperties(master.c_str())->pitch, 1.0f));
    CHECK(!audio.LoadSoundClass(dir.File("missing.sndclass").c_str()));
}

TEST_CASE("audio: a long chain of pitched classes stays in range")
{
    kestest::TempDir dir;
    std::string parent;
    std::string last;
    for (int i = 0; i < 12; ++i)
    {
        last = dir.File(("pitch" + std::to_string(i) + ".sndclass").c_str());
        std::string text = "SoundClass {\n    Pitch = 8\n    DistanceScale = 100\n";
        if (!parent.empty())
            text += "    Parent = \"" + Slashed(parent) + "\"\n";
        WriteText(last, text + "}\n");
        parent = last;
    }
    AudioSystem audio;
    REQUIRE(audio.LoadSoundClass(last.c_str()));
    const SoundClassProperties* p = audio.GetSoundClassProperties(last.c_str());
    REQUIRE(p);
    CHECK(Near(p->pitch, kSoundClassMaxPitch));
    CHECK(Near(p->distanceScale, kSoundClassMaxDistanceScale));
}

TEST_CASE("audio: a circular sound class chain still loads")
{
    kestest::TempDir dir;
    const std::string a = dir.File("a.sndclass");
    const std::string b = dir.File("b.sndclass");
    WriteText(a, "SoundClass {\n    Parent = \"" + Slashed(b) + "\"\n    Volume = 0.5\n}\n");
    WriteText(b, "SoundClass {\n    Parent = \"" + Slashed(a) + "\"\n    Volume = 0.5\n}\n");

    AudioSystem audio;
    REQUIRE(audio.LoadSoundClass(a.c_str()));
    REQUIRE(audio.GetSoundClassProperties(a.c_str()));
    CHECK(audio.GetSoundClassProperties(a.c_str())->volume > 0.0f);
}
