#include "embedded_config.h"
#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>
#include "file_paths.h"

namespace
{
    std::vector<EmbeddedConfigFile>& Registry()
    {
        // Function-local: the generated source registers during static initialization.
        static std::vector<EmbeddedConfigFile> files;
        return files;
    }

    bool SameName(std::string_view a, std::string_view b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        return true;
    }

    // The file name when `path` is directly inside <exe>/config/, else empty.
    std::string ExeConfigName(const std::filesystem::path& path)
    {
        std::error_code ec;
        const std::filesystem::path config = std::filesystem::weakly_canonical(GetExecutableDirectory() / "config", ec);
        const std::filesystem::path parent = std::filesystem::weakly_canonical(std::filesystem::absolute(path, ec).parent_path(), ec);
        if (ec || parent != config)
            return {};
        return path.filename().string();
    }
}

void RegisterEmbeddedConfig(const EmbeddedConfigFile* files, size_t count)
{
    std::vector<EmbeddedConfigFile>& registry = Registry();
    registry.insert(registry.end(), files, files + count);
}

const EmbeddedConfigFile* FindEmbeddedConfig(std::string_view name)
{
    for (const EmbeddedConfigFile& file : Registry())
        if (SameName(file.name, name))
            return &file;
    return nullptr;
}

bool HasEmbeddedConfig()
{
    return !Registry().empty();
}

bool ReadConfigFile(const std::filesystem::path& path, std::string& outText, bool* outFromEmbedded)
{
    if (outFromEmbedded)
        *outFromEmbedded = false;
    if (HasEmbeddedConfig())
    {
        const std::string name = ExeConfigName(path);
        if (const EmbeddedConfigFile* file = name.empty() ? nullptr : FindEmbeddedConfig(name))
        {
            outText.assign(reinterpret_cast<const char*>(file->data), file->size);
            if (outFromEmbedded)
                *outFromEmbedded = true;
            return true;
        }
    }

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
        return false;
    std::ostringstream stream;
    stream << file.rdbuf();
    outText = stream.str();
    return true;
}
