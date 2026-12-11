#include "test_framework.h"
#include <algorithm>
#include "pak_file_system.h"

namespace
{
    namespace fs = std::filesystem;

    std::vector<uint8_t> Bytes(const std::string& text)
    {
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    struct PakFixture
    {
        kestest::TempDir dir;
        std::string source = dir.File("source");
        std::string out = dir.File("out");
        std::string master = (dir.Path("out") / "base_master.pak").string();
        std::vector<uint8_t> hello = Bytes("hello");
        std::vector<uint8_t> binary = { 0, 1, 2, 3, 255, 254 };
        std::vector<uint8_t> large = std::vector<uint8_t>(300, 0x5A);

        PakFixture()
        {
            fs::create_directories(fs::path(source) / "nested");
            kestest::WriteBytes((fs::path(source) / "hello.txt").string(), hello);
            kestest::WriteBytes((fs::path(source) / "nested" / "data.bin").string(), binary);
            kestest::WriteBytes((fs::path(source) / "nested" / "large.bin").string(), large);
        }

        ~PakFixture()
        {
            ClearMountedPakFiles();
            SetPakEncryptionKeyOverride("");
        }

        // Everything above 4 bytes goes to archives of at most 100 bytes.
        static PakBuildOptions SmallArchives(const std::string& key = {})
        {
            PakBuildOptions options;
            options.encryptionKeyHex = key;
            options.archiveSizeLimit = 100;
            options.inlineSizeLimit = 4;
            options.compressionLevel = 0;
            return options;
        }

        std::string Archive(int index) const
        {
            char name[32] = {};
            std::snprintf(name, sizeof(name), "base_%03d.pak", index);
            return (fs::path(out) / name).string();
        }
    };

    // One pak per tier, each with the same file, under <root>/content.
    struct TierFixture
    {
        kestest::TempDir dir;
        fs::path content = dir.Path("content");

        ~TierFixture()
        {
            ClearMountedPakFiles();
        }

        void Add(const char* name, const std::string& sharedText, const char* extraFile = nullptr)
        {
            const fs::path source = dir.Path("src") / name;
            fs::create_directories(source / "tier_test");
            kestest::WriteBytes((source / "tier_test" / "shared.txt").string(), Bytes(sharedText));
            if (extraFile)
                kestest::WriteBytes((source / "tier_test" / extraFile).string(), Bytes(name));
            std::string error;
            REQUIRE(CreatePakFile(source.string().c_str(), content.string().c_str(), name, PakBuildOptions(), &error));
        }

        std::string Shared() const
        {
            std::vector<uint8_t> bytes;
            if (!LoadAssetFileBytes("tier_test/shared.txt", bytes))
                return {};
            return std::string(bytes.begin(), bytes.end());
        }

        bool HasMessage(const char* text) const
        {
            const std::vector<std::string> messages = GetPakMountMessages();
            return std::any_of(messages.begin(), messages.end(), [text](const std::string& message)
                { return message.find(text) != std::string::npos; });
        }
    };
}

TEST_CASE("pak: names pick the tier")
{
    PakTier tier = PakTier::Base;
    CHECK(GetPakTierFromName("engine", tier) && tier == PakTier::Engine);
    CHECK(GetPakTierFromName("base", tier) && tier == PakTier::Base);
    CHECK(GetPakTierFromName("base_maps", tier) && tier == PakTier::Base);
    CHECK(GetPakTierFromName("dlc_winter", tier) && tier == PakTier::Dlc);
    CHECK(GetPakTierFromName("patch_01", tier) && tier == PakTier::Patch);
    CHECK(!GetPakTierFromName("dlc_", tier));
    CHECK(!GetPakTierFromName("game", tier));
    CHECK(!GetPakTierFromName("engine_extra", tier));
    CHECK(!GetPakTierFromName("Base", tier));
    CHECK(!GetPakTierFromName("base_a b", tier));
}

TEST_CASE("pak: extract returns the packed files")
{
    PakFixture fixture;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakBuildOptions(), &error));
    CHECK(fs::exists(fixture.master));
    CHECK(!fs::exists(fixture.Archive(0)));

    const fs::path output = fixture.dir.Path("extracted");
    REQUIRE(ExtractPakFile(fixture.master.c_str(), output.string().c_str(), &error));
    CHECK(kestest::ReadBytes((output / "hello.txt").string()) == fixture.hello);
    CHECK(kestest::ReadBytes((output / "nested" / "data.bin").string()) == fixture.binary);
    CHECK(kestest::ReadBytes((output / "nested" / "large.bin").string()) == fixture.large);
}

TEST_CASE("pak: extract accepts a trailing separator on the output directory")
{
    PakFixture fixture;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakBuildOptions(), &error));

    const std::string output = fixture.dir.File("extracted") + "/";
    REQUIRE(ExtractPakFile(fixture.master.c_str(), output.c_str(), &error));
    CHECK(kestest::ReadBytes((fs::path(output) / "hello.txt").string()) == fixture.hello);
}

TEST_CASE("pak: large files split across archives")
{
    PakFixture fixture;
    const fs::path source(fixture.source);
    const std::vector<uint8_t> chunkA(60, 'a');
    const std::vector<uint8_t> chunkB(60, 'b');
    fs::create_directories(source / "split");
    kestest::WriteBytes((source / "split" / "a.bin").string(), chunkA);
    kestest::WriteBytes((source / "split" / "b.bin").string(), chunkB);

    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(), &error));
    // binary (6), large (300) alone, a (60), b (60) -> at least three archives.
    CHECK(fs::exists(fixture.Archive(0)));
    CHECK(fs::exists(fixture.Archive(1)));
    CHECK(fs::exists(fixture.Archive(2)));

    REQUIRE(MountPakFile(fixture.master.c_str(), &error));
    std::vector<uint8_t> bytes;
    CHECK(LoadAssetFileBytes("hello.txt", bytes, &error));
    CHECK(bytes == fixture.hello);
    CHECK(LoadAssetFileBytes("nested/large.bin", bytes, &error));
    CHECK(bytes == fixture.large);
    CHECK(LoadAssetFileBytes("split/a.bin", bytes, &error));
    CHECK(bytes == chunkA);
    CHECK(LoadAssetFileBytes("split/b.bin", bytes, &error));
    CHECK(bytes == chunkB);
}

TEST_CASE("pak: rebuilding with fewer archives removes the stale ones")
{
    PakFixture fixture;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(), &error));
    REQUIRE(fs::exists(fixture.Archive(1)));

    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakBuildOptions(), &error));
    CHECK(!fs::exists(fixture.Archive(0)));
    CHECK(!fs::exists(fixture.Archive(1)));
    REQUIRE(MountPakFile(fixture.master.c_str(), &error));
}

TEST_CASE("pak: encrypted paks extract with the key and fail without it")
{
    PakFixture fixture;
    std::string error;
    const std::string key = GeneratePakEncryptionKeyHex();
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(key), &error));

    const fs::path output = fixture.dir.Path("extracted");
    REQUIRE(ExtractPakFile(fixture.master.c_str(), output.string().c_str(), &error, key.c_str()));
    CHECK(kestest::ReadBytes((output / "nested" / "data.bin").string()) == fixture.binary);
    CHECK(kestest::ReadBytes((output / "nested" / "large.bin").string()) == fixture.large);

    const std::string wrongKey = GeneratePakEncryptionKeyHex();
    CHECK(!ExtractPakFile(fixture.master.c_str(), output.string().c_str(), &error, wrongKey.c_str()));
}

TEST_CASE("pak: mounted files load by asset path")
{
    PakFixture fixture;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakBuildOptions()));

    std::string error;
    REQUIRE(MountPakFile(fixture.master.c_str(), &error));
    CHECK(GetMountedPakFileCount() == 1);
    CHECK(!MountPakFile(fixture.master.c_str()));

    std::vector<uint8_t> bytes;
    CHECK(LoadAssetFileBytes("nested/data.bin", bytes, &error));
    CHECK(bytes == fixture.binary);
    CHECK(!LoadAssetFileBytes("nested/missing.bin", bytes));

    ClearMountedPakFiles();
    CHECK(GetMountedPakFileCount() == 0);
    CHECK(!LoadAssetFileBytes("nested/data.bin", bytes));
}

TEST_CASE("pak: encrypted files need the right key")
{
    PakFixture fixture;
    const std::string key = GeneratePakEncryptionKeyHex();
    REQUIRE(key.size() == 64);
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(key)));

    const std::vector<uint8_t> stored = kestest::ReadBytes(fixture.master);
    CHECK(std::search(stored.begin(), stored.end(), fixture.hello.begin(), fixture.hello.end()) == stored.end());
    const std::vector<uint8_t> archive = kestest::ReadBytes(fixture.Archive(0));
    CHECK(std::search(archive.begin(), archive.end(), fixture.binary.begin(), fixture.binary.end()) == archive.end());

    SetPakEncryptionKeyOverride(GeneratePakEncryptionKeyHex().c_str());
    CHECK(!MountPakFile(fixture.master.c_str()));

    SetPakEncryptionKeyOverride(key.c_str());
    std::string error;
    REQUIRE(MountPakFile(fixture.master.c_str(), &error));

    std::vector<uint8_t> bytes;
    CHECK(LoadAssetFileBytes("hello.txt", bytes, &error));
    CHECK(bytes == fixture.hello);
    CHECK(LoadAssetFileBytes("nested/large.bin", bytes, &error));
    CHECK(bytes == fixture.large);
}

TEST_CASE("pak: rejects damaged headers and missing sources")
{
    PakFixture fixture;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakBuildOptions()));

    std::vector<uint8_t> damaged = kestest::ReadBytes(fixture.master);
    REQUIRE(!damaged.empty());
    damaged[0] ^= 0xFF;
    kestest::WriteBytes(fixture.master, damaged);
    CHECK(!MountPakFile(fixture.master.c_str()));

    const std::string missing = fixture.dir.File("missing");
    CHECK(!CreatePakFile(missing.c_str(), fixture.out.c_str(), "base", PakBuildOptions()));
    CHECK(!CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "game", PakBuildOptions()));
    CHECK(!MountPakFile(missing.c_str()));
}

TEST_CASE("pak: rejects truncated masters and missing or resized archives")
{
    PakFixture fixture;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives()));
    const std::vector<uint8_t> master = kestest::ReadBytes(fixture.master);
    const std::vector<uint8_t> archive = kestest::ReadBytes(fixture.Archive(1));

    std::vector<uint8_t> truncated(master.begin(), master.begin() + static_cast<std::ptrdiff_t>(master.size() / 2));
    kestest::WriteBytes(fixture.master, truncated);
    CHECK(!MountPakFile(fixture.master.c_str()));
    kestest::WriteBytes(fixture.master, master);

    std::string error;
    std::vector<uint8_t> grown = archive;
    grown.push_back(0);
    kestest::WriteBytes(fixture.Archive(1), grown);
    CHECK(!MountPakFile(fixture.master.c_str(), &error));
    CHECK(error.find("wrong size") != std::string::npos);

    fs::remove(fixture.Archive(1));
    CHECK(!MountPakFile(fixture.master.c_str(), &error));
    CHECK(error.find("Missing pak archive") != std::string::npos);

    kestest::WriteBytes(fixture.Archive(1), archive);
    CHECK(MountPakFile(fixture.master.c_str(), &error));
}

TEST_CASE("pak: a master renamed into another tier is rejected")
{
    PakFixture fixture;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakBuildOptions()));
    const fs::path renamed = fs::path(fixture.out) / "patch_01_master.pak";
    fs::rename(fixture.master, renamed);

    std::string error;
    CHECK(!MountPakFile(renamed.string().c_str(), &error));
    CHECK(error.find("tier") != std::string::npos);

    const fs::path unnamed = fs::path(fixture.out) / "game.pak";
    fs::rename(renamed, unnamed);
    CHECK(!MountPakFile(unnamed.string().c_str()));
}

TEST_CASE("pak: extract reports damaged data")
{
    PakFixture fixture;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives()));
    std::vector<uint8_t> archive = kestest::ReadBytes(fixture.Archive(0));
    REQUIRE(!archive.empty());
    archive[0] ^= 0xFF;
    kestest::WriteBytes(fixture.Archive(0), archive);

    std::string error;
    CHECK(!ExtractPakFile(fixture.master.c_str(), fixture.dir.File("extracted").c_str(), &error));
    CHECK(error.find("CRC") != std::string::npos);
}

TEST_CASE("pak: higher tiers win whatever the mount order")
{
    TierFixture fixture;
    fixture.Add("engine", "engine");
    fixture.Add("base", "base");
    fixture.Add("dlc_a", "dlc");
    fixture.Add("patch_01", "patch");

    std::string error;
    const fs::path content = fixture.content;
    REQUIRE(MountPakFile((content / "patch_01_master.pak").string().c_str(), &error));
    REQUIRE(MountPakFile((content / "base_master.pak").string().c_str(), &error));
    REQUIRE(MountPakFile((content / "dlc_a_master.pak").string().c_str(), &error));
    REQUIRE(MountPakFile((content / "engine_master.pak").string().c_str(), &error));
    CHECK(fixture.Shared() == "patch");

    ClearMountedPakFiles();
    REQUIRE(MountPakFile((content / "engine_master.pak").string().c_str(), &error));
    REQUIRE(MountPakFile((content / "base_master.pak").string().c_str(), &error));
    CHECK(fixture.Shared() == "base");
    CHECK(fixture.HasMessage("overrides 1 engine file(s)"));
}

TEST_CASE("pak: content folder mounts by tier and logs conflicts")
{
    TierFixture fixture;
    fixture.Add("base", "base", "base_only.txt");
    fixture.Add("dlc_b", "dlc_b");
    fixture.Add("dlc_a", "dlc_a", "dlc_only.txt");
    fixture.Add("engine", "engine");
    kestest::WriteBytes((fixture.content / "game.pak").string(), Bytes("old"));
    kestest::WriteBytes((fixture.content / "mystery_master.pak").string(), Bytes("old"));

    std::string error;
    REQUIRE(MountContentPakFiles(&error, fixture.dir.Root().string()));
    CHECK(GetMountedPakFileCount() == 4);
    CHECK(fixture.Shared() == "dlc_b");
    CHECK(fixture.HasMessage("Pak dlc_b overrides 1 file(s) from dlc_a in the same tier"));
    CHECK(fixture.HasMessage("Ignoring game.pak"));
    CHECK(fixture.HasMessage("Ignoring mystery_master.pak"));
    CHECK(!fixture.HasMessage("Ignoring base_"));

    const std::vector<std::string> files = ListAssetFiles("tier_test", ".txt");
    CHECK(files.size() == 3);

    ClearMountedPakFiles();
    CHECK(GetPakMountMessages().empty());
}

namespace
{
    std::vector<uint8_t> LoadMounted(const char* path)
    {
        std::vector<uint8_t> bytes;
        if (!LoadAssetFileBytes(path, bytes))
            bytes.clear();
        return bytes;
    }
}

TEST_CASE("pak: a rebuild against the previous build keeps unchanged archives byte-identical")
{
    PakFixture fixture;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(), &error));
    // hello + data in archive 0, large alone in archive 1.
    const std::vector<uint8_t> archive0 = kestest::ReadBytes(fixture.Archive(0));
    const std::vector<uint8_t> archive1 = kestest::ReadBytes(fixture.Archive(1));

    const fs::path source(fixture.source);
    const std::vector<uint8_t> newHello = Bytes("hello again");
    const std::vector<uint8_t> added(40, 'n');
    kestest::WriteBytes((source / "hello.txt").string(), newHello);
    kestest::WriteBytes((source / "added.bin").string(), added);

    const std::string next = fixture.dir.File("next");
    PakBuildOptions options = PakFixture::SmallArchives();
    options.previousMasterPath = fixture.master;
    PakBuildReport report;
    REQUIRE(CreatePakFile(fixture.source.c_str(), next.c_str(), "base", options, &error, &report));
    CHECK(report.incremental);
    CHECK(report.keptFiles == 2);
    CHECK(report.writtenFiles == 2);
    CHECK(report.unusedBytes == 5);

    const fs::path nextRoot(next);
    CHECK(kestest::ReadBytes((nextRoot / "base_000.pak").string()) == archive0);
    CHECK(kestest::ReadBytes((nextRoot / "base_001.pak").string()) == archive1);
    CHECK(fs::exists(nextRoot / "base_002.pak"));

    REQUIRE(MountPakFile((nextRoot / "base_master.pak").string().c_str(), &error));
    CHECK(LoadMounted("hello.txt") == newHello);
    CHECK(LoadMounted("added.bin") == added);
    CHECK(LoadMounted("nested/data.bin") == fixture.binary);
    CHECK(LoadMounted("nested/large.bin") == fixture.large);
}

TEST_CASE("pak: an incremental rebuild works in place and with encryption")
{
    PakFixture fixture;
    const std::string key = GeneratePakEncryptionKeyHex();
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(key), &error));
    const std::vector<uint8_t> archive1 = kestest::ReadBytes(fixture.Archive(1));

    const std::vector<uint8_t> newData = Bytes("data, longer now");
    kestest::WriteBytes((fs::path(fixture.source) / "nested" / "data.bin").string(), newData);

    PakBuildOptions options = PakFixture::SmallArchives(key);
    options.previousMasterPath = fixture.master;
    PakBuildReport report;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", options, &error, &report));
    CHECK(report.incremental);
    CHECK(kestest::ReadBytes(fixture.Archive(1)) == archive1);

    SetPakEncryptionKeyOverride(key.c_str());
    REQUIRE(MountPakFile(fixture.master.c_str(), &error));
    CHECK(LoadMounted("nested/data.bin") == newData);
    CHECK(LoadMounted("hello.txt") == fixture.hello);
    CHECK(LoadMounted("nested/large.bin") == fixture.large);

    const fs::path output = fixture.dir.Path("extracted");
    CHECK(ExtractPakFile(fixture.master.c_str(), output.string().c_str(), &error, key.c_str()));
}

TEST_CASE("pak: too much unused space, a repack request or no previous build give a full layout")
{
    PakFixture fixture;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(), &error));

    PakBuildOptions options = PakFixture::SmallArchives();
    options.previousMasterPath = fixture.master;
    options.forceRepack = true;
    PakBuildReport report;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.dir.File("repacked").c_str(), "base", options, &error, &report));
    CHECK(!report.incremental);
    CHECK(report.note == "repack requested");

    options.forceRepack = false;
    options.previousMasterPath = (fs::path(fixture.out) / "missing_master.pak").string();
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.dir.File("fresh").c_str(), "base", options, &error, &report));
    CHECK(!report.incremental);
    CHECK(report.note.find("no previous build") != std::string::npos);

    // large (300 of 311 archive bytes) changes.
    kestest::WriteBytes((fs::path(fixture.source) / "nested" / "large.bin").string(), std::vector<uint8_t>(300, 0x11));
    options.previousMasterPath = fixture.master;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.dir.File("wasteful").c_str(), "base", options, &error, &report));
    CHECK(!report.incremental);
    CHECK(report.note.find("no longer used") != std::string::npos);
    CHECK(report.unusedBytes == 0);
}

TEST_CASE("pak: an incremental rebuild refuses a previous build with other encryption")
{
    PakFixture fixture;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(), &error));

    PakBuildOptions options = PakFixture::SmallArchives(GeneratePakEncryptionKeyHex());
    options.previousMasterPath = fixture.master;
    CHECK(!CreatePakFile(fixture.source.c_str(), fixture.dir.File("next").c_str(), "base", options, &error));
    CHECK(error.find("encrypted") != std::string::npos);

    const std::string key = GeneratePakEncryptionKeyHex();
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", PakFixture::SmallArchives(key), &error));
    options = PakFixture::SmallArchives(GeneratePakEncryptionKeyHex());
    options.previousMasterPath = fixture.master;
    CHECK(!CreatePakFile(fixture.source.c_str(), fixture.dir.File("next").c_str(), "base", options, &error));
    CHECK(error.find("previous build") != std::string::npos);
}

namespace
{
    std::vector<uint8_t> NoiseBytes(size_t size)
    {
        std::vector<uint8_t> bytes(size);
        uint32_t state = 12345u;
        for (uint8_t& value : bytes)
        {
            state = state * 1664525u + 1013904223u;
            value = static_cast<uint8_t>(state >> 24u);
        }
        return bytes;
    }

    std::string TextBytes(size_t lines)
    {
        std::string text;
        for (size_t line = 0; line < lines; ++line)
            text += "material.albedo = textures/wall_" + std::to_string(line % 7) + ".tex\n";
        return text;
    }
}

TEST_CASE("pak: compressed files round-trip and incompressible ones are stored")
{
    PakFixture fixture;
    const fs::path source(fixture.source);
    const std::vector<uint8_t> text = Bytes(TextBytes(400));
    const std::vector<uint8_t> noise = NoiseBytes(9000);
    kestest::WriteBytes((source / "text.txt").string(), text);
    kestest::WriteBytes((source / "noise.bin").string(), noise);

    std::string error;
    PakBuildOptions options;
    options.inlineSizeLimit = 16;
    PakBuildReport report;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", options, &error, &report));
    CHECK(report.storedBytes < report.sourceBytes);
    // Noise can't shrink, the rest shrinks a lot.
    CHECK(report.storedBytes > noise.size());
    CHECK(report.storedBytes < noise.size() + text.size() / 4u);

    REQUIRE(MountPakFile(fixture.master.c_str(), &error));
    CHECK(LoadMounted("text.txt") == text);
    CHECK(LoadMounted("noise.bin") == noise);
    CHECK(LoadMounted("nested/large.bin") == fixture.large);
    CHECK(LoadMounted("hello.txt") == fixture.hello);

    const fs::path output = fixture.dir.Path("extracted");
    REQUIRE(ExtractPakFile(fixture.master.c_str(), output.string().c_str(), &error));
    CHECK(kestest::ReadBytes((output / "text.txt").string()) == text);
}

TEST_CASE("pak: compression works with encryption and incremental builds")
{
    PakFixture fixture;
    const fs::path source(fixture.source);
    const std::vector<uint8_t> text = Bytes(TextBytes(400));
    kestest::WriteBytes((source / "text.txt").string(), text);
    const std::string key = GeneratePakEncryptionKeyHex();

    PakBuildOptions options;
    options.encryptionKeyHex = key;
    options.inlineSizeLimit = 16;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", options, &error));
    const std::vector<uint8_t> archive0 = kestest::ReadBytes(fixture.Archive(0));

    const std::vector<uint8_t> changed = Bytes(TextBytes(50));
    kestest::WriteBytes((source / "zz_new.txt").string(), changed);
    options.previousMasterPath = fixture.master;
    PakBuildReport report;
    const std::string next = fixture.dir.File("next");
    REQUIRE(CreatePakFile(fixture.source.c_str(), next.c_str(), "base", options, &error, &report));
    CHECK(report.incremental);
    CHECK(report.keptFiles >= 2);
    const std::vector<uint8_t> nextArchive0 = kestest::ReadBytes((fs::path(next) / "base_000.pak").string());
    REQUIRE(nextArchive0.size() >= archive0.size());
    CHECK(std::equal(archive0.begin(), archive0.end(), nextArchive0.begin()));

    SetPakEncryptionKeyOverride(key.c_str());
    REQUIRE(MountPakFile((fs::path(next) / "base_master.pak").string().c_str(), &error));
    CHECK(LoadMounted("text.txt") == text);
    CHECK(LoadMounted("zz_new.txt") == changed);
}

TEST_CASE("pak: compression level is checked")
{
    PakFixture fixture;
    PakBuildOptions options;
    options.compressionLevel = 99;
    std::string error;
    CHECK(!CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", options, &error));
    CHECK(error.find("Compression level") != std::string::npos);
}

TEST_CASE("pak: verify passes a good pak and reports damage")
{
    PakFixture fixture;
    const fs::path source(fixture.source);
    kestest::WriteBytes((source / "text.txt").string(), Bytes(TextBytes(400)));
    PakBuildOptions options;
    options.inlineSizeLimit = 16;
    std::string error;
    REQUIRE(CreatePakFile(fixture.source.c_str(), fixture.out.c_str(), "base", options, &error));

    std::vector<std::string> problems;
    REQUIRE(VerifyPakFile(fixture.master.c_str(), problems, &error));
    CHECK(problems.empty());

    std::vector<uint8_t> archive = kestest::ReadBytes(fixture.Archive(0));
    REQUIRE(archive.size() > 10);
    archive[archive.size() / 2] ^= 0x40;
    kestest::WriteBytes(fixture.Archive(0), archive);
    REQUIRE(VerifyPakFile(fixture.master.c_str(), problems, &error));
    CHECK(!problems.empty());
    CHECK(std::any_of(problems.begin(), problems.end(), [](const std::string& problem)
        { return problem.find("Archive is damaged") != std::string::npos; }));
    CHECK(problems.size() >= 2);

    fs::remove(fixture.Archive(0));
    CHECK(!VerifyPakFile(fixture.master.c_str(), problems, &error));
    CHECK(error.find("Missing pak archive") != std::string::npos);
}
