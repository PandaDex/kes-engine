#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "asset_file_io.h"
#include "engine.h"

// A pak is <name>_master.pak (header, index, small files) plus <name>_000.pak,
// <name>_001.pak, ... holding the rest. The name picks the tier; a path in a
// higher tier wins, and within a tier the later mount (by name) wins.
enum class PakTier : uint32_t
{
    Engine = 0, // "engine"
    Base = 1,   // "base", "base_*"
    Dlc = 2,    // "dlc_*"
    Patch = 3,  // "patch_*"
};

struct PakBuildOptions
{
    std::string encryptionKeyHex;
    uint64_t archiveSizeLimit = 200ull * 1024u * 1024u;
    uint64_t inlineSizeLimit = 4096u;
    // zstd level, 0 stores files as they are.
    int compressionLevel = 9;
    // An earlier build's <name>_master.pak. Unchanged files keep their archive
    // and offset and everything else is appended, so unchanged archives stay
    // byte-identical and patches stay small. Missing file: full layout.
    std::string previousMasterPath;
    // Share of archive bytes no longer referenced above which a full layout is written instead.
    double repackWasteRatio = 0.25;
    bool forceRepack = false;
};

struct PakBuildReport
{
    bool incremental = false;
    // Why a full layout was written although a previous build was given.
    std::string note;
    size_t keptFiles = 0;
    size_t writtenFiles = 0;
    uint64_t appendedBytes = 0;
    uint64_t archiveBytes = 0;
    uint64_t unusedBytes = 0;
    uint64_t sourceBytes = 0;
    uint64_t storedBytes = 0;
};

bool GetPakTierFromName(std::string_view name, PakTier& outTier);
const char* GetPakTierName(PakTier tier);
std::string GetPakMasterFileName(std::string_view name);

void ClearMountedPakFiles();
void SetPakEncryptionKeyOverride(const char* hexKey);
std::string GetPakEncryptionKeyOverride();
bool MountPakFile(const char* masterPath, std::string* outError = nullptr);
bool MountContentPakFiles(std::string* outError = nullptr, String executablePath = "");
std::size_t GetMountedPakFileCount();
std::vector<std::string> GetMountedPakFilePaths();
// Overrides inside a tier, engine files replaced by game paks, ignored files.
std::vector<std::string> GetPakMountMessages();
// Files directly in a content directory, loose and in paks. Pak entries come
// back lower case. `extension` includes the dot.
std::vector<std::string> ListAssetFiles(const char* directory, const char* extension = nullptr);

std::string GeneratePakEncryptionKeyHex();
// Writes <outputDirectory>/<name>_master.pak and its archives, removing stale
// archives of the same name. The output may be the previous build's folder.
bool CreatePakFile(const char* sourceDirectory, const char* outputDirectory, const char* name, const PakBuildOptions& options,
    std::string* outError = nullptr, PakBuildReport* outReport = nullptr);
// Checks every archive's CRC and every file's CRC after decompression.
bool VerifyPakFile(const char* masterPath, std::vector<std::string>& outProblems, std::string* outError, const char* encryptionKeyHex = nullptr);
bool ExtractPakFile(const char* masterPath, const char* outputDirectory, std::string* outError, const char* encryptionKeyHex = nullptr);
