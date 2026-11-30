#include "environment_import_api.h"
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>
#include "environment_file.h"

bool CanImportEnvironmentSource(const std::string& path)
{
    std::string extension = std::filesystem::path(path).extension().string();
    for (char& ch : extension)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return extension == ".hdr";
}

bool ImportEnvironmentToKEnv(const std::string& inputPath, const std::string& outputPath, std::string& error,
    const EnvironmentBakeOptions& options)
{
    std::vector<uint8_t> source;
    {
        std::ifstream file(std::filesystem::path(inputPath), std::ios::binary);
        source.assign(std::istreambuf_iterator<char>(file), {});
    }
    if (source.empty())
    {
        error = "Failed to read source image";
        return false;
    }

    HdrImage image;
    if (!DecodeRadianceHdr(source.data(), source.size(), image, &error))
        return false;

    EnvironmentFileData env;
    if (!BakeEnvironment(image, options, env, &error))
        return false;
    env.sourcePath = std::filesystem::path(inputPath).filename().string();
    env.sourceData = std::move(source);
    return SaveKEnvFile(outputPath.c_str(), env, &error);
}
