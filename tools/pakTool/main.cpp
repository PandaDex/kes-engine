#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "environment_file.h"
#include "pak_file_system.h"
#include "texture_format.h"

namespace
{
    bool StartsWithOption(const std::string& value, std::string_view option)
    {
        return value.size() > option.size() &&
            value.compare(0, option.size(), option) == 0 &&
            value[option.size()] == '=';
    }

    void PrintUsage()
    {
        std::cout << "Usage:\n";
        std::cout << "  Pack:   pak-tool <source-dir> <output-dir> --name <name> [--archive-size <MB>] [--compression <0-22>] [--previous <dir> [--repack]] [--encrypt <hex-key> | --generate-key]\n";
        std::cout << "  Unpack: pak-tool --unpack <name>_master.pak <output-dir> [--decrypt <hex-key>]\n";
        std::cout << "  Verify: pak-tool --verify <name>_master.pak [--decrypt <hex-key>]\n";
        std::cout << "  Strip:  pak-tool --strip-texture-sources <dir>   (removes editor-only source images from every .tex and .env)\n";
        std::cout << "  Find:   pak-tool --find-references <dir> <text>...   (lists files containing any text, case-insensitive, \\ read as /)\n";
        std::cout << "\nNames: engine, base, base_*, dlc_*, patch_*. Priority: patch > dlc > base > engine.\n";
        std::cout << "--previous: folder of a shipped build; unchanged files keep their place so patches stay small.\n";
        std::cout << "--compression: zstd level, 0 stores files uncompressed (default 9).\n";
        std::cout << "\nExamples:\n";
        std::cout << "  pak-tool game/content out/content --name base\n";
        std::cout << "  pak-tool dlc/winter out/content --name dlc_winter --archive-size 500\n";
        std::cout << "  pak-tool game/content out/content --name base --encrypt 001122...\n";
        std::cout << "  pak-tool --unpack out/content/base_master.pak extracted/ --decrypt 001122...\n";
    }

    enum class Mode { Pack, Unpack, Verify };

    std::string LowerSlashes(std::string_view text)
    {
        std::string out(text);
        for (char& ch : out)
            ch = ch == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return out;
    }

    int FindReferences(const std::filesystem::path& dir, const std::vector<std::string>& texts)
    {
        namespace fs = std::filesystem;
        std::vector<std::string> needles;
        for (const std::string& text : texts)
            needles.push_back(LowerSlashes(text));

        std::vector<std::pair<std::string, std::string>> hits;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dir))
        {
            if (!entry.is_regular_file())
                continue;
            std::string bytes;
            {
                std::ifstream in(entry.path(), std::ios::binary);
                bytes.assign(std::istreambuf_iterator<char>(in), {});
            }
            bytes = LowerSlashes(bytes);
            for (const std::string& needle : needles)
            {
                if (std::search(bytes.begin(), bytes.end(), std::boyer_moore_horspool_searcher(needle.begin(), needle.end())) != bytes.end())
                {
                    hits.emplace_back(fs::relative(entry.path(), dir).generic_string(), needle);
                    break;
                }
            }
        }
        std::sort(hits.begin(), hits.end());
        for (const auto& [file, needle] : hits)
            std::cout << file << ": " << needle << "\n";
        return 0;
    }

    int StripTextureSources(const std::filesystem::path& dir)
    {
        namespace fs = std::filesystem;
        size_t stripped = 0;
        uint64_t saved = 0;
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator(dir))
        {
            const bool isTexture = entry.path().extension() == ".tex";
            const bool isEnvironment = entry.path().extension() == ".env";
            if (!entry.is_regular_file() || (!isTexture && !isEnvironment))
                continue;
            std::vector<uint8_t> bytes;
            {
                std::ifstream in(entry.path(), std::ios::binary);
                bytes.assign(std::istreambuf_iterator<char>(in), {});
            }
            std::string error;
            std::vector<uint8_t> out;
            bool written = false;
            if (isTexture)
            {
                TextureFileData texture;
                if (!ReadKTex(bytes.data(), bytes.size(), texture, &error))
                {
                    std::cerr << "Invalid texture " << entry.path().string() << ": " << error << "\n";
                    return 1;
                }
                if (texture.version < 2 || texture.sourceData.empty())
                    continue;
                written = WriteKTex(texture, out, &error, true);
            }
            else
            {
                EnvironmentFileData environment;
                if (!ReadKEnv(bytes.data(), bytes.size(), environment, &error))
                {
                    std::cerr << "Invalid environment " << entry.path().string() << ": " << error << "\n";
                    return 1;
                }
                if (environment.sourceData.empty())
                    continue;
                written = WriteKEnv(environment, out, &error, true);
            }
            if (!written)
            {
                std::cerr << "Failed to rewrite " << entry.path().string() << ": " << error << "\n";
                return 1;
            }
            std::ofstream file(entry.path(), std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
            if (!file.good())
            {
                std::cerr << "Failed to write " << entry.path().string() << "\n";
                return 1;
            }
            ++stripped;
            saved += bytes.size() - out.size();
        }
        std::cout << "Stripped texture sources from " << stripped << " file(s), " << saved / 1024 << " KiB\n";
        return 0;
    }
}

int main(int argc, char* argv[])
{
    std::vector<std::string> positional;
    std::string encryptionKeyHex;
    std::string decryptionKeyHex;
    std::string pakName;
    std::string previousDir;
    bool repack = false;
    uint64_t archiveSizeMB = 0;
    int compressionLevel = -1;
    bool generateKey = false;
    Mode mode = Mode::Pack;

    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index] ? argv[index] : "";

        if (argument == "--strip-texture-sources")
        {
            if (index + 1 >= argc || !argv[index + 1] || !argv[index + 1][0])
            {
                PrintUsage();
                return 1;
            }
            return StripTextureSources(std::filesystem::path(argv[index + 1]));
        }

        if (argument == "--find-references")
        {
            if (index + 2 >= argc)
            {
                PrintUsage();
                return 1;
            }
            std::vector<std::string> texts;
            for (int textIndex = index + 2; textIndex < argc; ++textIndex)
                if (argv[textIndex] && argv[textIndex][0])
                    texts.emplace_back(argv[textIndex]);
            return FindReferences(std::filesystem::path(argv[index + 1]), texts);
        }

        if (argument == "--unpack")
        {
            mode = Mode::Unpack;
            continue;
        }

        if (argument == "--verify")
        {
            mode = Mode::Verify;
            continue;
        }

        if (argument == "--generate-key")
        {
            generateKey = true;
            continue;
        }

        if (argument == "--decrypt" || StartsWithOption(argument, "--decrypt"))
        {
            if (StartsWithOption(argument, "--decrypt"))
            {
                decryptionKeyHex = argument.substr(std::string_view("--decrypt=").size());
            }
            else
            {
                if (index + 1 >= argc || !argv[index + 1] || !argv[index + 1][0])
                {
                    std::cerr << "Missing value for " << argument << "\n";
                    PrintUsage();
                    return 1;
                }
                decryptionKeyHex = argv[++index];
            }
            continue;
        }

        if (argument == "--repack")
        {
            repack = true;
            continue;
        }

        if (argument == "--name" || argument == "--archive-size" || argument == "--previous" || argument == "--compression")
        {
            if (index + 1 >= argc || !argv[index + 1] || !argv[index + 1][0])
            {
                std::cerr << "Missing value for " << argument << "\n";
                PrintUsage();
                return 1;
            }
            const std::string value = argv[++index];
            if (argument == "--name")
            {
                pakName = value;
            }
            else if (argument == "--previous")
            {
                previousDir = value;
            }
            else if (argument == "--compression")
            {
                try
                {
                    compressionLevel = std::stoi(value);
                }
                catch (...)
                {
                    compressionLevel = -1;
                }
                if (compressionLevel < 0 || compressionLevel > 22)
                {
                    std::cerr << "--compression takes a zstd level from 0 (off) to 22\n";
                    return 1;
                }
            }
            else
            {
                try
                {
                    archiveSizeMB = std::stoull(value);
                }
                catch (...)
                {
                    archiveSizeMB = 0;
                }
                if (archiveSizeMB == 0)
                {
                    std::cerr << "--archive-size takes a whole number of MB above zero\n";
                    return 1;
                }
            }
            continue;
        }

        const bool isEncryptFlag = (argument == "--encrypt") || StartsWithOption(argument, "--encrypt");

        if (isEncryptFlag)
        {
            if (StartsWithOption(argument, "--encrypt"))
            {
                const std::string prefix = "--encrypt=";
                encryptionKeyHex = argument.substr(prefix.size());
            }
            else
            {
                if (index + 1 >= argc || !argv[index + 1] || !argv[index + 1][0])
                {
                    std::cerr << "Missing value for " << argument << "\n";
                    PrintUsage();
                    return 1;
                }
                encryptionKeyHex = argv[++index];
            }
            continue;
        }

        if (!argument.empty() && argument[0] == '-')
        {
            std::cerr << "Unknown option: " << argument << "\n";
            PrintUsage();
            return 1;
        }

        positional.push_back(argument);
    }

    if (mode == Mode::Verify)
    {
        if (positional.size() != 1)
        {
            PrintUsage();
            return 1;
        }
        std::string error;
        std::vector<std::string> problems;
        if (!VerifyPakFile(positional[0].c_str(), problems, &error, decryptionKeyHex.c_str()))
        {
            std::cerr << "Pak verify failed: " << error << "\n";
            return 2;
        }
        for (const std::string& problem : problems)
            std::cerr << problem << "\n";
        if (!problems.empty())
        {
            std::cerr << problems.size() << " problem(s) in " << positional[0] << "\n";
            return 2;
        }
        std::cout << "OK: " << positional[0] << "\n";
        return 0;
    }

    if (generateKey && mode == Mode::Unpack)
    {
        std::cerr << "--generate-key cannot be used with --unpack\n";
        return 1;
    }

    if (generateKey && !encryptionKeyHex.empty())
    {
        std::cerr << "Use either --encrypt <hex-key> or --generate-key, not both\n";
        return 1;
    }

    if (positional.size() != 2)
    {
        PrintUsage();
        return 1;
    }

    if (mode == Mode::Unpack)
    {
        std::string error;
        if (!ExtractPakFile(positional[0].c_str(), positional[1].c_str(), &error, decryptionKeyHex.c_str()))
        {
            std::cerr << "Pak unpack failed: " << error << "\n";
            return 2;
        }

        std::cout << "Unpacked " << positional[0] << " -> " << positional[1] << "\n";
        return 0;
    }

    if (pakName.empty())
    {
        std::cerr << "Packing needs --name <name>\n";
        PrintUsage();
        return 1;
    }

    if (generateKey)
        encryptionKeyHex = GeneratePakEncryptionKeyHex();

    PakBuildOptions options;
    options.encryptionKeyHex = encryptionKeyHex;
    if (archiveSizeMB > 0)
        options.archiveSizeLimit = archiveSizeMB * 1024u * 1024u;
    if (compressionLevel >= 0)
        options.compressionLevel = compressionLevel;
    if (repack && previousDir.empty())
    {
        std::cerr << "--repack only applies with --previous\n";
        return 1;
    }
    if (!previousDir.empty())
    {
        if (!std::filesystem::is_directory(previousDir))
        {
            std::cerr << "Previous build folder does not exist: " << previousDir << "\n";
            return 1;
        }
        options.previousMasterPath = (std::filesystem::path(previousDir) / GetPakMasterFileName(pakName)).string();
        options.forceRepack = repack;
    }

    std::string error;
    PakBuildReport report;
    if (!CreatePakFile(positional[0].c_str(), positional[1].c_str(), pakName.c_str(), options, &error, &report))
    {
        std::cerr << "Pak build failed: " << error << "\n";
        return 2;
    }

    std::cout << "Packed " << positional[0] << " -> " << (std::filesystem::path(positional[1]) / GetPakMasterFileName(pakName)).string() << "\n";
    const auto kib = [](uint64_t bytes) { return std::to_string((bytes + 1023u) / 1024u) + " KiB"; };
    std::cout << "Stored " << kib(report.sourceBytes) << " as " << kib(report.storedBytes);
    if (report.sourceBytes > 0)
        std::cout << " (" << (report.storedBytes * 100u / report.sourceBytes) << "%)";
    std::cout << "\n";
    if (report.incremental)
    {
        std::cout << "Layout: incremental, " << report.keptFiles << " file(s) kept in place, " << report.writtenFiles
                  << " written (" << kib(report.appendedBytes) << " appended), " << kib(report.unusedBytes) << " of "
                  << kib(report.archiveBytes) << " archive space unused\n";
    }
    else if (!previousDir.empty())
    {
        std::cout << "Layout: full (" << report.note << "); patches against the previous build will be large\n";
    }
    if (encryptionKeyHex.empty())
    {
        std::cout << "Encryption: disabled\n";
    }
    else
    {
        std::cout << "Encryption: enabled\n";
        std::cout << "Pak key: " << encryptionKeyHex << "\n";
        std::cout << "Set ENGINE_PAK_ENCRYPTION_KEY_HEX to this value in engine_configuration.\n";
    }

    return 0;
}