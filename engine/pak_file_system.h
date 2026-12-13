#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "asset_file_io.h"
#include "engine.h"

// The pak name picks the tier; a path in a higher tier wins.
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
    // Unchanged files keep their archive and offset, so unchanged archives stay byte-identical and patches small.
    std::string previousMasterPath;
    double repackWasteRatio = 0.25;
    bool forceRepack = false;
};

struct PakBuildReport
{
    bool incremental = false;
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
std::vector<std::string> GetPakMountMessages();
// Pak entries come back lower case.
std::vector<std::string> ListAssetFiles(const char* directory, const char* extension = nullptr);

std::string GeneratePakEncryptionKeyHex();
bool CreatePakFile(const char* sourceDirectory, const char* outputDirectory, const char* name, const PakBuildOptions& options,
    std::string* outError = nullptr, PakBuildReport* outReport = nullptr);
bool VerifyPakFile(const char* masterPath, std::vector<std::string>& outProblems, std::string* outError, const char* encryptionKeyHex = nullptr);
bool ExtractPakFile(const char* masterPath, const char* outputDirectory, std::string* outError, const char* encryptionKeyHex = nullptr);
