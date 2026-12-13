#pragma once
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

// Packaged builds only (KES_EMBED_CONFIG); development builds read <exe>/config/.

struct EmbeddedConfigFile
{
    const char* name;
    const unsigned char* data;
    size_t size;
};

// The array must outlive the program (static data).
void RegisterEmbeddedConfig(const EmbeddedConfigFile* files, size_t count);
const EmbeddedConfigFile* FindEmbeddedConfig(std::string_view name);
bool HasEmbeddedConfig();

// A path in <exe>/config/ reads the embedded copy when there is one.
bool ReadConfigFile(const std::filesystem::path& path, std::string& outText, bool* outFromEmbedded = nullptr);
