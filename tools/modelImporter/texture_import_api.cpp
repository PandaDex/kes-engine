#include "texture_import_api.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>
#include <stb_image.h>
#include "texture_cook.h"
#include "texture_file.h"

namespace
{
    std::string Lowercase(std::string value)
    {
        for (char& ch : value)
        {
            if (ch >= 'A' && ch <= 'Z')
                ch = (char)(ch - 'A' + 'a');
        }
        return value;
    }
}

bool CanImportTextureSource(const std::string& path)
{
    const std::string extension = Lowercase(std::filesystem::path(path).extension().string());
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".bmp" || extension == ".tga";
}

static std::vector<TextureGroup> LoadProjectTextureGroups(const std::string& groupsPath)
{
    std::vector<TextureGroup> groups = DefaultTextureGroups();
    if (!groupsPath.empty())
    {
        std::ifstream file(std::filesystem::path(groupsPath), std::ios::binary);
        if (file)
            ParseTextureGroups(std::string(std::istreambuf_iterator<char>(file), {}), groups);
    }
    return groups;
}

bool ImportTextureToKTex(const std::string& inputPath, const std::string& outputPath, std::string& error,
    const TextureImportOptions& options)
{
    if (!CanImportTextureSource(inputPath))
    {
        error = "Unsupported source format: " + Lowercase(std::filesystem::path(inputPath).extension().string());
        return false;
    }

    TextureFileData texture = {};
    texture.sourcePath = std::filesystem::path(inputPath).filename().string();
    {
        std::ifstream source(std::filesystem::path(inputPath), std::ios::binary);
        texture.sourceData.assign(std::istreambuf_iterator<char>(source), {});
        if (texture.sourceData.empty())
        {
            error = "Failed to read source image";
            return false;
        }
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* decoded = stbi_load_from_memory(texture.sourceData.data(), (int)texture.sourceData.size(),
        &width, &height, &channels, 4);
    if (!decoded)
    {
        const char* reason = stbi_failure_reason();
        error = std::string("Failed to decode source image") + (reason ? std::string(": ") + reason : std::string());
        return false;
    }
    std::vector<uint8_t> pixels(decoded, decoded + (size_t)width * (size_t)height * 4u);
    stbi_image_free(decoded);

    // A re-import keeps the texture's settings, as in UE.
    TextureFileData existing;
    if (options.group.empty() && std::filesystem::exists(std::filesystem::path(outputPath)) &&
        LoadKTexFile(outputPath.c_str(), existing) && existing.version >= 2)
        texture.settings = existing.settings;
    else
        texture.settings.group = options.group.empty() ? GuessTextureGroup(inputPath) : options.group;

    const std::vector<TextureGroup> groups = LoadProjectTextureGroups(options.groupsPath);
    const TextureGroupSettings resolved = ResolveTextureSettings(texture.settings, groups);
    if (!CookTexture(pixels.data(), (uint32_t)width, (uint32_t)height, resolved, texture, &error))
        return false;
    return SaveKTexFile(outputPath.c_str(), texture, &error);
}

