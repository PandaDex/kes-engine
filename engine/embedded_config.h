#pragma once
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

// Project config files (the game's config/: DefaultGameSettings.ini, default.imap,
// DefaultUi.ini, ...) compiled into the game executable. Development builds read them
// from <exe>/config/; builds with KES_EMBED_CONFIG (packaging) carry them inside the exe
// instead and ship no config/ folder (cmake/KesEmbedConfig.cmake generates the source
// that registers them before main()).

struct EmbeddedConfigFile
{
    const char* name; // file name inside config/, e.g. "default.imap"
    const unsigned char* data;
    size_t size;
};

// Called by the generated source; the array must outlive the program (static data).
void RegisterEmbeddedConfig(const EmbeddedConfigFile* files, size_t count);
const EmbeddedConfigFile* FindEmbeddedConfig(std::string_view name);
bool HasEmbeddedConfig();

// Text of a config file. A path in <exe>/config/ reads the embedded copy when the game
// has one; anything else, or no embedded copy, reads the file. outFromEmbedded: which one.
bool ReadConfigFile(const std::filesystem::path& path, std::string& outText, bool* outFromEmbedded = nullptr);
