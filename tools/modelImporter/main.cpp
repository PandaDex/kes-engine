#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>
#include "file_paths.h"
#include "environment_import_api.h"
#include "model_import_api.h"
#include "sound_import_api.h"
#include "texture_import_api.h"

namespace
{
    enum class ImportKind
    {
        None,
        Model,
        Texture,
        Environment,
        Sound
    };

    ImportKind DetectImportKind(const std::string& path)
    {
        if (CanImportModelSource(path))
            return ImportKind::Model;
        if (CanImportTextureSource(path))
            return ImportKind::Texture;
        if (CanImportEnvironmentSource(path))
            return ImportKind::Environment;
        if (CanImportSoundSource(path))
            return ImportKind::Sound;
        return ImportKind::None;
    }

    const char* GetImportedExtension(ImportKind kind)
    {
        switch (kind)
        {
        case ImportKind::Model:       return ".kmodel";
        case ImportKind::Texture:     return ".ktex";
        case ImportKind::Environment: return ".kenv";
        case ImportKind::Sound:       return ".snd";
        default:                      return "";
        }
    }
}

int main(int argc, char* argv[])
{
    std::vector<std::string> args = CollectPositionalCommandLineArguments(argc, argv);
    const auto takeFlag = [&args](const char* flag)
    {
        const auto found = std::find(args.begin(), args.end(), flag);
        if (found == args.end())
            return false;
        args.erase(found);
        return true;
    };
    // --pcm keeps sounds as uncompressed float PCM instead of QOA.
    const bool soundPcm = takeFlag("--pcm");
    ModelImportOptions modelOptions;
    modelOptions.mesh = !takeFlag("--no-mesh");
    modelOptions.animations = !takeFlag("--no-anims");
    TextureImportOptions textureOptions;
    EnvironmentBakeOptions environmentOptions;
    environmentOptions.compressSky = !takeFlag("--uncompressed-sky");
    for (auto it = args.begin(); it != args.end();)
    {
        if (it->rfind("--lods=", 0) == 0)
            modelOptions.autoLodCount = std::clamp(std::atoi(it->c_str() + 7), 0, 8);
        else if (it->rfind("--anim-dir=", 0) == 0)
            modelOptions.animationDir = it->substr(11);
        else if (it->rfind("--group=", 0) == 0)
            textureOptions.group = it->substr(8);
        else if (it->rfind("--texture-groups=", 0) == 0)
            textureOptions.groupsPath = it->substr(17);
        else if (it->rfind("--sky-size=", 0) == 0)
            environmentOptions.maxSkyFaceSize = static_cast<uint32_t>(std::clamp(std::atoi(it->c_str() + 11), 16, 8192));
        else
        {
            ++it;
            continue;
        }
        it = args.erase(it);
    }
    if (args.size() < 1 || args.size() > 2)
    {
        std::cout << "Usage: model-importer [-assetpath <content-root>] [--pcm] [--no-mesh] [--no-anims] [--lods=N] [--anim-dir=<dir>]\n"
                     "                      [--group=<texture group>] [--texture-groups=<TextureGroups.ini>]\n"
                     "                      [--sky-size=N] [--uncompressed-sky] <input> [output]\n"
                     "  --no-mesh   write only the .kanim clips; if <output> exists they are matched to its nodes by name\n"
                     "  --no-anims  write only the .kmodel\n"
                     "  --anim-dir  folder for the .kanim clips (default: next to the .kmodel)\n"
                     "  --lods=N    generate N LODs (0 removes them); a re-import without it keeps the existing setting\n"
                     "  --group     texture group; without it a re-import keeps the texture's settings and a new\n"
                     "              texture's group comes from its name (_n -> WorldNormalMap, _orm -> WorldMasks, ...)\n"
                     "  --sky-size  largest sky cube face of a .hdr environment (default 2048)\n"
                     "  --uncompressed-sky  store the sky as RGBA16F instead of BC6H\n";
        return 1;
    }

    const std::string inputPath = ResolveAssetPath(args[0].c_str());
    const ImportKind importKind = DetectImportKind(inputPath);
    if (importKind == ImportKind::None)
    {
        std::cerr << "Import failed: unsupported source format.\n";
        return 2;
    }

    std::filesystem::path outputPath = args.size() >= 2
        ? std::filesystem::path(ResolveAssetWritePath(args[1].c_str()))
        : std::filesystem::path(inputPath).replace_extension(GetImportedExtension(importKind));
    if (!outputPath.has_extension())
        outputPath.replace_extension(GetImportedExtension(importKind));

    std::string error;
    bool imported = false;
    switch (importKind)
    {
    case ImportKind::Model:
        imported = ImportModelToKModel(inputPath, outputPath.string(), error, modelOptions);
        break;
    case ImportKind::Texture:
        imported = ImportTextureToKTex(inputPath, outputPath.string(), error, textureOptions);
        break;
    case ImportKind::Environment:
        imported = ImportEnvironmentToKEnv(inputPath, outputPath.string(), error, environmentOptions);
        break;
    case ImportKind::Sound:
        imported = ImportSoundToSnd(inputPath, outputPath.string(), error, !soundPcm);
        break;
    default:
        break;
    }

    if (!imported)
    {
        std::cerr << "Import failed: " << error << "\n";
        return 2;
    }

    std::cout << "Imported " << inputPath << " -> " << outputPath.string() << "\n";
    return 0;
}
