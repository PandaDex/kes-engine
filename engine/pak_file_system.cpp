#include "pak_file_system.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

#include <zstd.h>

#include "binary_reader.h"
#include "engine_configuration.h"
#include "file_paths.h"
#include "profiler.h"

namespace
{
    namespace fs = std::filesystem;

    constexpr uint32_t kPakMagic = 0x4B41504Bu; // KPAK
    constexpr uint32_t kPakIndexMagic = 0x58444E49u; // INDX
    constexpr uint32_t kPakVersion = 3u;
    constexpr uint8_t kPakCodecNone = 0u;
    constexpr uint8_t kPakCodecZstd = 1u;
    constexpr size_t kPakMinCompressSize = 64u;
    constexpr uint32_t kPakFlagEncrypted = 1u << 0;
    constexpr size_t kPakEncryptionKeySize = 32u;
    constexpr size_t kPakNonceSize = 12u;
    constexpr uint64_t kPakHeaderSize = 64u;
    constexpr uint64_t kPakArchiveRecordSize = 24u;
    constexpr uint16_t kPakInlineArchive = 0xFFFFu;
    constexpr uint32_t kPakMaxArchives = 0xFFFFu;
    constexpr std::string_view kPakMasterSuffix = "_master.pak";

    using PakEncryptionKey = std::array<uint8_t, kPakEncryptionKeySize>;
    using PakNonce = std::array<uint8_t, kPakNonceSize>;

    struct PakHeader
    {
        uint32_t flags = 0;
        PakTier tier = PakTier::Base;
        uint32_t archiveCount = 0;
        uint32_t fileCount = 0;
        uint64_t archiveTableOffset = 0;
        uint64_t indexOffset = 0;
        uint64_t indexSize = 0;
        PakNonce nonce = {};
    };

    struct PakArchive
    {
        std::string path;
        uint64_t size = 0;
        uint32_t crc = 0;
        PakNonce nonce = {};
    };

    struct MountedPakEntry
    {
        std::string path;
        uint32_t crc = 0; // of the uncompressed data
        uint16_t archive = kPakInlineArchive;
        uint8_t codec = kPakCodecNone;
        uint64_t offset = 0;
        uint64_t storedSize = 0;
        uint64_t size = 0;
    };

    struct PakStream
    {
        std::mutex lock;
        std::ifstream file;
    };

    struct MountedPakFile
    {
        std::string masterPath;
        std::string name;
        PakTier tier = PakTier::Base;
        bool encrypted = false;
        PakEncryptionKey key = {};
        PakNonce nonce = {};
        std::vector<PakArchive> archives;
        std::vector<MountedPakEntry> entries;
        // One per archive, then the master; opened on first read.
        std::vector<std::unique_ptr<PakStream>> streams;
    };

    struct MountedPakLocation
    {
        size_t pakIndex = 0;
        size_t entryIndex = 0;
    };

    std::vector<MountedPakFile> gMountedPaks;
    std::unordered_map<std::string, MountedPakLocation> gMountedPakLookup;
    std::vector<std::string> gPakMountMessages;
    std::string gPakEncryptionKeyOverride;

    template<typename T>
    bool ReadValue(std::istream& stream, T& value)
    {
        stream.read(reinterpret_cast<char*>(&value), sizeof(T));
        return stream.good();
    }

    template<typename T>
    bool WriteValue(std::ostream& stream, const T& value)
    {
        stream.write(reinterpret_cast<const char*>(&value), sizeof(T));
        return stream.good();
    }

    bool PathComponentEquals(const fs::path& a, const fs::path& b)
    {
        const std::string left = a.generic_string();
        const std::string right = b.generic_string();
        if (left.size() != right.size())
            return false;

        for (size_t index = 0; index < left.size(); ++index)
        {
            if (std::tolower(static_cast<unsigned char>(left[index])) !=
                std::tolower(static_cast<unsigned char>(right[index])))
            {
                return false;
            }
        }

        return true;
    }

    bool PathStartsWith(const fs::path& path, const fs::path& prefix)
    {
        auto pathPart = path.begin();
        auto prefixPart = prefix.begin();
        for (; prefixPart != prefix.end(); ++prefixPart, ++pathPart)
        {
            if (pathPart == path.end() || !PathComponentEquals(*pathPart, *prefixPart))
                return false;
        }

        return true;
    }

    fs::path StripPathPrefix(const fs::path& path, const fs::path& prefix)
    {
        fs::path stripped;
        auto pathPart = path.begin();
        auto prefixPart = prefix.begin();
        while (pathPart != path.end() && prefixPart != prefix.end())
        {
            ++pathPart;
            ++prefixPart;
        }

        for (; pathPart != path.end(); ++pathPart)
            stripped /= *pathPart;
        return stripped;
    }

    fs::path GetConfiguredContentDirectory()
    {
        return fs::path(ENGINE_CONTENT_DIRECTORY).lexically_normal();
    }

    fs::path GetConfiguredContentRoot()
    {
        const std::string overridePath = GetAssetRootOverride();
        if (!overridePath.empty())
            return fs::path(overridePath).lexically_normal();

        const fs::path contentDirectory = GetConfiguredContentDirectory();
        if (contentDirectory.is_absolute())
            return contentDirectory;

        const fs::path executableDirectory = GetExecutableDirectory();
        if (executableDirectory.empty())
            return {};
        if (contentDirectory.empty() || contentDirectory == ".")
            return executableDirectory;
        return (executableDirectory / contentDirectory).lexically_normal();
    }

    fs::path NormalizeAssetRelativePath(const fs::path& path)
    {
        const fs::path normalized = path.lexically_normal();
        const fs::path contentDirectory = GetConfiguredContentDirectory();
        if (!contentDirectory.empty() && PathStartsWith(normalized, contentDirectory))
            return StripPathPrefix(normalized, contentDirectory);

        const fs::path legacyContentRoot = fs::path("game") / contentDirectory;
        if (!contentDirectory.empty() && PathStartsWith(normalized, legacyContentRoot))
            return StripPathPrefix(normalized, legacyContentRoot);

        return normalized;
    }

    std::string NormalizePakEntryPath(const fs::path& path)
    {
        const fs::path normalized = path.lexically_normal();
        std::string generic = normalized.generic_string();
        while (!generic.empty() && generic.front() == '/')
            generic.erase(generic.begin());
        while (generic.size() >= 2 && generic[0] == '.' && generic[1] == '/')
            generic.erase(0, 2);
        std::transform(generic.begin(), generic.end(), generic.begin(),
            [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
        return generic;
    }

    std::string BuildPakLookupPath(const char* path)
    {
        if (!path || !path[0])
            return {};

        const fs::path requested(path);
        if (requested.is_absolute())
        {
            const fs::path normalized = requested.lexically_normal();
            const fs::path contentRoot = GetConfiguredContentRoot();
            if (!contentRoot.empty() && PathStartsWith(normalized, contentRoot))
                return NormalizePakEntryPath(StripPathPrefix(normalized, contentRoot));
            return {};
        }

        return NormalizePakEntryPath(NormalizeAssetRelativePath(requested));
    }

    bool LoadDiskFileBytes(const fs::path& path, std::vector<uint8_t>& outData)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
            return false;

        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        file.seekg(0, std::ios::beg);
        if (size < 0)
            return false;

        outData.resize(static_cast<size_t>(size));
        if (size > 0)
            file.read(reinterpret_cast<char*>(outData.data()), size);
        return file.good() || file.eof();
    }

    bool ParseHexNibble(char ch, uint8_t& outValue)
    {
        if (ch >= '0' && ch <= '9')
        {
            outValue = static_cast<uint8_t>(ch - '0');
            return true;
        }
        if (ch >= 'a' && ch <= 'f')
        {
            outValue = static_cast<uint8_t>(10 + (ch - 'a'));
            return true;
        }
        if (ch >= 'A' && ch <= 'F')
        {
            outValue = static_cast<uint8_t>(10 + (ch - 'A'));
            return true;
        }
        return false;
    }

    bool ParsePakEncryptionKeyHex(std::string_view hexValue, PakEncryptionKey& outKey, std::string* outError)
    {
        outKey.fill(0);
        if (hexValue.empty())
            return true;

        if (hexValue.size() != kPakEncryptionKeySize * 2u)
        {
            if (outError)
                *outError = "Encryption key must be 64 hex characters";
            return false;
        }

        for (size_t index = 0; index < outKey.size(); ++index)
        {
            uint8_t high = 0;
            uint8_t low = 0;
            if (!ParseHexNibble(hexValue[index * 2u], high) || !ParseHexNibble(hexValue[index * 2u + 1u], low))
            {
                if (outError)
                    *outError = "Encryption key contains invalid hex digits";
                return false;
            }
            outKey[index] = static_cast<uint8_t>((high << 4u) | low);
        }

        return true;
    }

    std::string GetEffectivePakEncryptionKeyHex()
    {
        if (!gPakEncryptionKeyOverride.empty())
            return gPakEncryptionKeyOverride;
        return ENGINE_PAK_ENCRYPTION_KEY_HEX;
    }

    uint32_t LoadU32LE(const uint8_t* data)
    {
        return static_cast<uint32_t>(data[0]) |
            (static_cast<uint32_t>(data[1]) << 8u) |
            (static_cast<uint32_t>(data[2]) << 16u) |
            (static_cast<uint32_t>(data[3]) << 24u);
    }

    uint32_t RotateLeft(uint32_t value, int bits)
    {
        return (value << bits) | (value >> (32 - bits));
    }

    void QuarterRound(uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d)
    {
        a += b;
        d ^= a;
        d = RotateLeft(d, 16);
        c += d;
        b ^= c;
        b = RotateLeft(b, 12);
        a += b;
        d ^= a;
        d = RotateLeft(d, 8);
        c += d;
        b ^= c;
        b = RotateLeft(b, 7);
    }

    void GenerateChaCha20Block(const PakEncryptionKey& key, const PakNonce& nonce, uint32_t counter, uint8_t outBlock[64])
    {
        uint32_t state[16] = {
            0x61707865u, 0x3320646Eu, 0x79622D32u, 0x6B206574u,
            0, 0, 0, 0,
            0, 0, 0, 0,
            counter,
            0, 0, 0
        };

        for (int index = 0; index < 8; ++index)
            state[4 + index] = LoadU32LE(key.data() + index * 4);
        state[13] = LoadU32LE(nonce.data() + 0);
        state[14] = LoadU32LE(nonce.data() + 4);
        state[15] = LoadU32LE(nonce.data() + 8);

        uint32_t working[16] = {};
        std::copy(std::begin(state), std::end(state), std::begin(working));

        for (int round = 0; round < 10; ++round)
        {
            QuarterRound(working[0], working[4], working[8], working[12]);
            QuarterRound(working[1], working[5], working[9], working[13]);
            QuarterRound(working[2], working[6], working[10], working[14]);
            QuarterRound(working[3], working[7], working[11], working[15]);

            QuarterRound(working[0], working[5], working[10], working[15]);
            QuarterRound(working[1], working[6], working[11], working[12]);
            QuarterRound(working[2], working[7], working[8], working[13]);
            QuarterRound(working[3], working[4], working[9], working[14]);
        }

        for (int index = 0; index < 16; ++index)
            working[index] += state[index];

        for (int index = 0; index < 16; ++index)
        {
            const uint32_t value = working[index];
            outBlock[index * 4 + 0] = static_cast<uint8_t>(value & 0xFFu);
            outBlock[index * 4 + 1] = static_cast<uint8_t>((value >> 8u) & 0xFFu);
            outBlock[index * 4 + 2] = static_cast<uint8_t>((value >> 16u) & 0xFFu);
            outBlock[index * 4 + 3] = static_cast<uint8_t>((value >> 24u) & 0xFFu);
        }
    }

    void XorChaCha20(const PakEncryptionKey& key, const PakNonce& nonce, uint64_t streamOffset, uint8_t* data, size_t size)
    {
        uint64_t blockIndex = streamOffset / 64u;
        size_t blockOffset = static_cast<size_t>(streamOffset % 64u);

        while (size > 0)
        {
            uint8_t keystream[64] = {};
            GenerateChaCha20Block(key, nonce, static_cast<uint32_t>(blockIndex), keystream);

            const size_t chunk = std::min<size_t>(size, 64u - blockOffset);
            for (size_t index = 0; index < chunk; ++index)
                data[index] ^= keystream[blockOffset + index];

            data += chunk;
            size -= chunk;
            blockOffset = 0;
            ++blockIndex;
        }
    }

    uint32_t UpdateCrc32(uint32_t crc, const uint8_t* data, size_t size)
    {
        static const std::array<uint32_t, 256> table = []
        {
            std::array<uint32_t, 256> values = {};
            for (uint32_t index = 0; index < 256u; ++index)
            {
                uint32_t value = index;
                for (int bit = 0; bit < 8; ++bit)
                    value = (value & 1u) ? (0xEDB88320u ^ (value >> 1u)) : (value >> 1u);
                values[index] = value;
            }
            return values;
        }();

        crc = ~crc;
        for (size_t index = 0; index < size; ++index)
            crc = table[(crc ^ data[index]) & 0xFFu] ^ (crc >> 8u);
        return ~crc;
    }

    std::string ToLower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
        return value;
    }

    bool EndsWith(std::string_view value, std::string_view suffix)
    {
        return value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    PakNonce GenerateNonce()
    {
        std::random_device randomDevice;
        PakNonce nonce = {};
        for (uint8_t& value : nonce)
            value = static_cast<uint8_t>(randomDevice() & 0xFFu);
        return nonce;
    }

    std::string GetPakArchiveFileName(std::string_view name, size_t index)
    {
        char suffix[16] = {};
        std::snprintf(suffix, sizeof(suffix), "_%03zu.pak", index);
        return std::string(name) + suffix;
    }

    // "<name>_NNN.pak" -> NNN, for any name.
    bool ParsePakArchiveIndex(std::string_view fileName, std::string_view name, size_t& outIndex)
    {
        if (fileName.size() < name.size() + 1u + 4u || fileName.compare(0, name.size(), name) != 0 || fileName[name.size()] != '_' || !EndsWith(fileName, ".pak"))
            return false;
        const std::string_view digits = fileName.substr(name.size() + 1u, fileName.size() - name.size() - 1u - 4u);
        if (digits.size() < 3u || digits.size() > 5u)
            return false;
        size_t index = 0;
        for (char ch : digits)
        {
            if (ch < '0' || ch > '9')
                return false;
            index = index * 10u + static_cast<size_t>(ch - '0');
        }
        outIndex = index;
        return true;
    }

    bool RangeFits(uint64_t offset, uint64_t size, uint64_t begin, uint64_t end)
    {
        return offset >= begin && end >= begin && size <= end - begin && offset - begin <= end - begin - size;
    }

    ZSTD_DCtx* GetDecompressionContext()
    {
        struct Context
        {
            ZSTD_DCtx* value = ZSTD_createDCtx();
            ~Context() { ZSTD_freeDCtx(value); }
        };
        thread_local Context context;
        return context.value;
    }

    bool ReadPakEntryBytes(const MountedPakFile& pak, const MountedPakEntry& entry, std::vector<uint8_t>& outData, std::string* outError)
    {
        const bool inlineEntry = entry.archive == kPakInlineArchive;
        const size_t streamIndex = inlineEntry ? pak.archives.size() : entry.archive;
        const std::string& filePath = inlineEntry ? pak.masterPath : pak.archives[entry.archive].path;
        PakStream& stream = *pak.streams[streamIndex];

        std::vector<uint8_t> compressed;
        std::vector<uint8_t>& stored = entry.codec == kPakCodecNone ? outData : compressed;
        stored.resize(static_cast<size_t>(entry.storedSize));
        {
            std::lock_guard<std::mutex> guard(stream.lock);
            if (!stream.file.is_open())
            {
                stream.file.open(fs::path(filePath), std::ios::binary);
                if (!stream.file.is_open())
                {
                    if (outError)
                        *outError = "Failed to open pak file: " + filePath;
                    return false;
                }
            }

            stream.file.clear();
            stream.file.seekg(static_cast<std::streamoff>(entry.offset), std::ios::beg);
            if (entry.storedSize > 0)
                stream.file.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(entry.storedSize));
            if (!stream.file.good())
            {
                stream.file.clear();
                if (outError)
                    *outError = "Failed to read pak entry " + entry.path + " from " + filePath;
                return false;
            }
        }

        if (pak.encrypted && !stored.empty())
            XorChaCha20(pak.key, inlineEntry ? pak.nonce : pak.archives[entry.archive].nonce, entry.offset, stored.data(), stored.size());

        if (entry.codec == kPakCodecZstd)
        {
            outData.resize(static_cast<size_t>(entry.size));
            const size_t result = ZSTD_decompressDCtx(GetDecompressionContext(), outData.data(), outData.size(), compressed.data(), compressed.size());
            if (ZSTD_isError(result) || result != entry.size)
            {
                if (outError)
                    *outError = "Pak entry is damaged (decompression failed): " + entry.path;
                return false;
            }
        }
        return true;
    }

    bool TryLoadMountedPakBytes(const std::string& lookupPath, std::vector<uint8_t>& outData, std::string* outError)
    {
        const auto found = gMountedPakLookup.find(lookupPath);
        if (found == gMountedPakLookup.end())
            return false;

        const MountedPakLocation& location = found->second;
        if (location.pakIndex >= gMountedPaks.size())
            return false;

        const MountedPakFile& pak = gMountedPaks[location.pakIndex];
        if (location.entryIndex >= pak.entries.size())
            return false;

        return ReadPakEntryBytes(pak, pak.entries[location.entryIndex], outData, outError);
    }

    bool ReadPakHeader(std::istream& stream, PakHeader& outHeader, std::string* outError)
    {
        const auto fail = [outError](const std::string& message)
        {
            if (outError)
                *outError = message;
            return false;
        };

        uint32_t magic = 0;
        uint32_t version = 0;
        uint32_t tier = 0;
        uint32_t reserved = 0;
        if (!ReadValue(stream, magic) ||
            !ReadValue(stream, version) ||
            !ReadValue(stream, outHeader.flags) ||
            !ReadValue(stream, tier) ||
            !ReadValue(stream, outHeader.archiveCount) ||
            !ReadValue(stream, outHeader.fileCount) ||
            !ReadValue(stream, outHeader.archiveTableOffset) ||
            !ReadValue(stream, outHeader.indexOffset) ||
            !ReadValue(stream, outHeader.indexSize))
        {
            return fail("Invalid pak header");
        }

        stream.read(reinterpret_cast<char*>(outHeader.nonce.data()), outHeader.nonce.size());
        if (!stream.good() || !ReadValue(stream, reserved))
            return fail("Invalid pak header");
        if (magic != kPakMagic)
            return fail("Invalid pak header");
        if (version != kPakVersion)
            return fail("Unsupported pak version " + std::to_string(version) + " (expected " + std::to_string(kPakVersion) + "); rebuild it with pak-tool");
        if (tier > static_cast<uint32_t>(PakTier::Patch))
            return fail("Invalid pak tier");
        if (outHeader.archiveCount > kPakMaxArchives)
            return fail("Pak has too many archives");

        outHeader.tier = static_cast<PakTier>(tier);
        return true;
    }

    bool WritePakHeader(std::ostream& stream, const PakHeader& header)
    {
        const uint32_t reserved = 0;
        return WriteValue(stream, kPakMagic) &&
            WriteValue(stream, kPakVersion) &&
            WriteValue(stream, header.flags) &&
            WriteValue(stream, static_cast<uint32_t>(header.tier)) &&
            WriteValue(stream, header.archiveCount) &&
            WriteValue(stream, header.fileCount) &&
            WriteValue(stream, header.archiveTableOffset) &&
            WriteValue(stream, header.indexOffset) &&
            WriteValue(stream, header.indexSize) &&
            static_cast<bool>(stream.write(reinterpret_cast<const char*>(header.nonce.data()), header.nonce.size())) &&
            WriteValue(stream, reserved);
    }

    // Reads the master file's header, archive table and index, and checks the
    // archives are there with the sizes the master expects.
    bool LoadPakDescription(const char* masterPath, const std::string& keyHex, MountedPakFile& outPak, std::string* outError)
    {
        const auto fail = [outError](const std::string& message)
        {
            if (outError)
                *outError = message;
            return false;
        };

        const fs::path master = fs::path(masterPath).lexically_normal();
        const std::string fileName = master.filename().string();
        if (!EndsWith(ToLower(fileName), kPakMasterSuffix))
            return fail("Pak index files are named <name>_master.pak: " + master.string());

        // Archive names keep the master's case; tier and lookups use lower case.
        const std::string fileStem = fileName.substr(0, fileName.size() - kPakMasterSuffix.size());
        outPak.name = ToLower(fileStem);
        if (!GetPakTierFromName(outPak.name, outPak.tier))
            return fail("Pak name must be engine, base, base_*, dlc_* or patch_*: " + master.string());

        std::ifstream file(master, std::ios::binary);
        if (!file.is_open())
            return fail("Failed to open pak file: " + master.string());

        PakHeader header;
        std::string headerError;
        if (!ReadPakHeader(file, header, &headerError))
            return fail(headerError + ": " + master.string());
        if (header.tier != outPak.tier)
            return fail(std::string("Pak header says tier ") + GetPakTierName(header.tier) + " but the file name says " + GetPakTierName(outPak.tier) + ": " + master.string());

        outPak.masterPath = master.string();
        outPak.encrypted = (header.flags & kPakFlagEncrypted) != 0;
        outPak.nonce = header.nonce;
        if (outPak.encrypted)
        {
            if (keyHex.empty())
                return fail("Pak is encrypted and no key was given (ENGINE_PAK_ENCRYPTION_KEY_HEX is empty): " + master.string());
            if (!ParsePakEncryptionKeyHex(keyHex, outPak.key, outError))
                return false;
        }

        file.seekg(0, std::ios::end);
        const uint64_t masterSize = static_cast<uint64_t>(file.tellg());
        const uint64_t tableSize = static_cast<uint64_t>(header.archiveCount) * kPakArchiveRecordSize;
        if (!RangeFits(header.archiveTableOffset, tableSize, kPakHeaderSize, masterSize) ||
            !RangeFits(header.indexOffset, header.indexSize, kPakHeaderSize, masterSize))
        {
            return fail("Pak index range is invalid: " + master.string());
        }

        file.seekg(static_cast<std::streamoff>(header.archiveTableOffset), std::ios::beg);
        outPak.archives.resize(header.archiveCount);
        for (size_t index = 0; index < outPak.archives.size(); ++index)
        {
            PakArchive& archive = outPak.archives[index];
            uint32_t reserved = 0;
            if (!ReadValue(file, archive.size) || !ReadValue(file, archive.crc))
                return fail("Failed to read pak archive table: " + master.string());
            file.read(reinterpret_cast<char*>(archive.nonce.data()), archive.nonce.size());
            if (!file.good() || !ReadValue(file, reserved))
                return fail("Failed to read pak archive table: " + master.string());

            const fs::path archivePath = master.parent_path() / GetPakArchiveFileName(fileStem, index);
            archive.path = archivePath.string();
            std::error_code sizeError;
            const uint64_t actualSize = fs::file_size(archivePath, sizeError);
            if (sizeError)
                return fail("Missing pak archive: " + archive.path);
            if (actualSize != archive.size)
                return fail("Pak archive has the wrong size (expected " + std::to_string(archive.size) + " bytes, found " + std::to_string(actualSize) + "): " + archive.path);
        }

        file.seekg(static_cast<std::streamoff>(header.indexOffset), std::ios::beg);
        std::vector<uint8_t> indexBytes(static_cast<size_t>(header.indexSize));
        if (header.indexSize > 0)
            file.read(reinterpret_cast<char*>(indexBytes.data()), static_cast<std::streamsize>(header.indexSize));
        if (!file.good())
            return fail("Failed to read pak index: " + master.string());
        if (outPak.encrypted && !indexBytes.empty())
            XorChaCha20(outPak.key, outPak.nonce, header.indexOffset, indexBytes.data(), indexBytes.size());

        BinaryReader index(indexBytes);
        const uint32_t indexMagic = index.u32();
        const uint32_t indexedFileCount = index.u32();
        if (!index.ok() || indexMagic != kPakIndexMagic || indexedFileCount != header.fileCount)
            return fail("Pak index header is invalid (wrong key?): " + master.string());
        if (!index.count(header.fileCount, 35))
            return fail("Failed to parse pak index: " + master.string());

        outPak.entries.resize(header.fileCount);
        for (MountedPakEntry& entry : outPak.entries)
        {
            entry.path = index.string();
            entry.crc = index.u32();
            entry.archive = index.read<uint16_t>();
            entry.codec = index.u8();
            entry.offset = index.read<uint64_t>();
            entry.storedSize = index.read<uint64_t>();
            entry.size = index.read<uint64_t>();
            if (!index.ok())
                return fail("Failed to parse pak index: " + master.string());

            entry.path = NormalizePakEntryPath(entry.path);
            if (entry.path.empty())
                return fail("Pak contains an empty file path: " + master.string());

            if (entry.codec > kPakCodecZstd || (entry.codec == kPakCodecNone && entry.storedSize != entry.size))
                return fail("Pak entry has an invalid codec for " + entry.path + ": " + master.string());
            const bool fits = entry.archive == kPakInlineArchive
                ? RangeFits(entry.offset, entry.storedSize, kPakHeaderSize, header.archiveTableOffset)
                : entry.archive < outPak.archives.size() && RangeFits(entry.offset, entry.storedSize, 0, outPak.archives[entry.archive].size);
            if (!fits)
                return fail("Pak entry range is invalid for " + entry.path + ": " + master.string());
        }

        outPak.streams.clear();
        for (size_t streamIndex = 0; streamIndex <= outPak.archives.size(); ++streamIndex)
            outPak.streams.push_back(std::make_unique<PakStream>());
        return true;
    }

    void AppendBytes(std::vector<uint8_t>& buffer, const void* data, size_t size)
    {
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        buffer.insert(buffer.end(), bytes, bytes + size);
    }

    template<typename T>
    void AppendValue(std::vector<uint8_t>& buffer, const T& value)
    {
        AppendBytes(buffer, &value, sizeof(T));
    }

    void AppendString(std::vector<uint8_t>& buffer, const std::string& value)
    {
        const uint32_t length = static_cast<uint32_t>(value.size());
        AppendValue(buffer, length);
        if (length > 0)
            AppendBytes(buffer, value.data(), length);
    }
}

bool GetPakTierFromName(std::string_view name, PakTier& outTier)
{
    if (name.empty())
        return false;
    for (char ch : name)
    {
        const bool valid = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (!valid)
            return false;
    }

    const auto hasPrefix = [name](std::string_view prefix)
    {
        return name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0;
    };

    if (name == "engine")
        outTier = PakTier::Engine;
    else if (name == "base" || hasPrefix("base_"))
        outTier = PakTier::Base;
    else if (hasPrefix("dlc_"))
        outTier = PakTier::Dlc;
    else if (hasPrefix("patch_"))
        outTier = PakTier::Patch;
    else
        return false;
    return true;
}

const char* GetPakTierName(PakTier tier)
{
    switch (tier)
    {
    case PakTier::Engine: return "engine";
    case PakTier::Base: return "base";
    case PakTier::Dlc: return "dlc";
    case PakTier::Patch: return "patch";
    }
    return "unknown";
}

std::string GetPakMasterFileName(std::string_view name)
{
    return std::string(name) + std::string(kPakMasterSuffix);
}

bool LoadAssetFileBytes(const char* path, std::vector<uint8_t>& outData, std::string* outError)
{
    KES_ZONE_FN(IO);
    KES_ZONE_TEXTF(IO, "%s", path ? path : "<null>");
    outData.clear();
    if (!path || !path[0])
    {
        if (outError)
            *outError = "Missing file path";
        return false;
    }

    const fs::path requested(path);
    if (requested.is_absolute() && fs::exists(requested))
    {
        if (LoadDiskFileBytes(requested.lexically_normal(), outData))
            return true;
        if (outError)
            *outError = "Failed to read file: " + requested.lexically_normal().string();
        return false;
    }

    if (!requested.is_absolute() && fs::exists(requested))
    {
        if (LoadDiskFileBytes(requested.lexically_normal(), outData))
            return true;
        if (outError)
            *outError = "Failed to read file: " + requested.lexically_normal().string();
        return false;
    }

    const std::string resolvedPath = ResolveAssetPath(path);
    if (!resolvedPath.empty())
    {
        const fs::path resolved(resolvedPath);
        if (fs::exists(resolved))
        {
            if (LoadDiskFileBytes(resolved.lexically_normal(), outData))
                return true;
            if (outError)
                *outError = "Failed to read file: " + resolved.lexically_normal().string();
            return false;
        }
    }

    std::string pakLookupPath = BuildPakLookupPath(path);
    if (pakLookupPath.empty() && !resolvedPath.empty())
        pakLookupPath = BuildPakLookupPath(resolvedPath.c_str());

    if (!pakLookupPath.empty() && TryLoadMountedPakBytes(pakLookupPath, outData, outError))
        return true;

    if (outError)
        *outError = "Failed to load file: " + std::string(path);
    return false;
}

std::vector<std::string> ListAssetFiles(const char* directory, const char* extension)
{
    std::vector<std::string> names;
    if (!directory)
        return names;

    const std::string wantedExtension = NormalizePakEntryPath(fs::path(extension ? extension : ""));
    auto addName = [&](const std::string& name)
    {
        const std::string lower = NormalizePakEntryPath(fs::path(name));
        if (!wantedExtension.empty() &&
            (lower.size() <= wantedExtension.size() || lower.compare(lower.size() - wantedExtension.size(), wantedExtension.size(), wantedExtension) != 0))
            return;
        const bool seen = std::any_of(names.begin(), names.end(), [&](const std::string& existing)
            { return NormalizePakEntryPath(fs::path(existing)) == lower; });
        if (!seen)
            names.push_back(name);
    };

    std::error_code error;
    const fs::path looseDirectory(ResolveAssetPath(directory));
    if (!looseDirectory.empty() && fs::is_directory(looseDirectory, error))
    {
        for (const fs::directory_entry& entry : fs::directory_iterator(looseDirectory, error))
        {
            if (!entry.is_regular_file(error))
                continue;
            const std::u8string name = entry.path().filename().u8string();
            addName(std::string(name.begin(), name.end()));
        }
    }

    std::string prefix = BuildPakLookupPath(directory);
    if (!prefix.empty() && prefix.back() != '/')
        prefix.push_back('/');
    for (const MountedPakFile& pak : gMountedPaks)
    {
        for (const MountedPakEntry& entry : pak.entries)
        {
            if (entry.path.size() <= prefix.size() || entry.path.compare(0, prefix.size(), prefix) != 0)
                continue;
            if (entry.path.find('/', prefix.size()) != std::string::npos)
                continue;
            addName(entry.path.substr(prefix.size()));
        }
    }
    return names;
}

bool LoadAssetFileText(const char* path, std::string& outText, std::string* outError)
{
    KES_ZONE_FN(IO);
    KES_ZONE_TEXTF(IO, "%s", path ? path : "<null>");
    outText.clear();

    std::vector<uint8_t> bytes;
    if (!LoadAssetFileBytes(path, bytes, outError))
        return false;

    outText.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return true;
}

void ClearMountedPakFiles()
{
    gMountedPaks.clear();
    gMountedPakLookup.clear();
    gPakMountMessages.clear();
}

void SetPakEncryptionKeyOverride(const char* hexKey)
{
    gPakEncryptionKeyOverride = hexKey ? hexKey : "";
}

std::string GetPakEncryptionKeyOverride()
{
    return gPakEncryptionKeyOverride;
}

bool MountPakFile(const char* masterPath, std::string* outError)
{
    KES_ZONE_FN(IO);
    KES_ZONE_TEXTF(IO, "%s", masterPath ? masterPath : "<null>");
    if (!masterPath || !masterPath[0])
    {
        if (outError)
            *outError = "Missing pak path";
        return false;
    }

    MountedPakFile pak;
    if (!LoadPakDescription(masterPath, GetEffectivePakEncryptionKeyHex(), pak, outError))
        return false;

    for (const MountedPakFile& mounted : gMountedPaks)
    {
        if (mounted.name == pak.name)
        {
            if (outError)
                *outError = "A pak named " + pak.name + " is already mounted (" + mounted.masterPath + ")";
            return false;
        }
    }

    const size_t pakIndex = gMountedPaks.size();
    gMountedPaks.push_back(std::move(pak));
    const MountedPakFile& added = gMountedPaks[pakIndex];

    struct Overrides
    {
        size_t count = 0;
        std::string example;
    };
    std::map<size_t, Overrides> sameTier;
    Overrides engineFiles;

    for (size_t entryIndex = 0; entryIndex < added.entries.size(); ++entryIndex)
    {
        const std::string& path = added.entries[entryIndex].path;
        const auto [found, inserted] = gMountedPakLookup.try_emplace(path, MountedPakLocation{ pakIndex, entryIndex });
        if (inserted)
            continue;

        const size_t previousIndex = found->second.pakIndex;
        const PakTier previousTier = gMountedPaks[previousIndex].tier;
        if (previousTier > added.tier)
            continue;

        Overrides* overrides = nullptr;
        if (previousTier == added.tier)
            overrides = &sameTier[previousIndex];
        else if (previousTier == PakTier::Engine)
            overrides = &engineFiles;
        if (overrides && overrides->count++ == 0)
            overrides->example = path;
        found->second = { pakIndex, entryIndex };
    }

    for (const auto& [previousIndex, overrides] : sameTier)
    {
        gPakMountMessages.push_back("Pak " + added.name + " overrides " + std::to_string(overrides.count) +
            " file(s) from " + gMountedPaks[previousIndex].name + " in the same tier, e.g. " + overrides.example);
    }
    if (engineFiles.count > 0)
    {
        gPakMountMessages.push_back("Pak " + added.name + " overrides " + std::to_string(engineFiles.count) +
            " engine file(s), e.g. " + engineFiles.example);
    }
    return true;
}

bool MountContentPakFiles(std::string* outError, String executablePath)
{
    KES_ZONE_FN(IO);
    ClearMountedPakFiles();
    // <exe dir>/<content dir>
    const fs::path pakRoot = executablePath.value.empty()
        ? fs::path(ENGINE_CONTENT_DIRECTORY)
        : fs::path(executablePath.value) / ENGINE_CONTENT_DIRECTORY;

    if (pakRoot.empty())
        return true;

    std::error_code error;
    if (!fs::exists(pakRoot, error) || error)
        return true;

    struct MasterFile
    {
        fs::path path;
        std::string name;
        PakTier tier = PakTier::Base;
    };
    std::vector<MasterFile> masters;
    std::vector<fs::path> otherPaks;
    for (const fs::directory_entry& entry : fs::directory_iterator(pakRoot, error))
    {
        if (error)
            break;
        if (!entry.is_regular_file())
            continue;

        const std::string fileName = ToLower(entry.path().filename().string());
        if (!EndsWith(fileName, ".pak"))
            continue;
        if (!EndsWith(fileName, kPakMasterSuffix))
        {
            otherPaks.push_back(entry.path());
            continue;
        }

        MasterFile master;
        master.path = entry.path();
        master.name = fileName.substr(0, fileName.size() - kPakMasterSuffix.size());
        if (!GetPakTierFromName(master.name, master.tier))
        {
            gPakMountMessages.push_back("Ignoring " + entry.path().filename().string() + ": pak names are engine, base, base_*, dlc_* or patch_*");
            continue;
        }
        masters.push_back(std::move(master));
    }

    if (error)
    {
        if (outError)
            *outError = "Failed to enumerate pak directory: " + pakRoot.string();
        ClearMountedPakFiles();
        return false;
    }

    std::sort(masters.begin(), masters.end(),
        [](const MasterFile& left, const MasterFile& right)
        {
            if (left.tier != right.tier)
                return left.tier < right.tier;
            return left.name < right.name;
        });

    for (const MasterFile& master : masters)
    {
        if (!MountPakFile(master.path.string().c_str(), outError))
        {
            ClearMountedPakFiles();
            return false;
        }
    }

    std::vector<std::string> archiveNames;
    for (const MountedPakFile& pak : gMountedPaks)
    {
        for (const PakArchive& archive : pak.archives)
            archiveNames.push_back(ToLower(fs::path(archive.path).filename().string()));
    }
    std::sort(otherPaks.begin(), otherPaks.end());
    for (const fs::path& path : otherPaks)
    {
        const std::string fileName = ToLower(path.filename().string());
        if (std::find(archiveNames.begin(), archiveNames.end(), fileName) == archiveNames.end())
            gPakMountMessages.push_back("Ignoring " + path.filename().string() + ": no _master.pak lists it");
    }

    return true;
}

std::size_t GetMountedPakFileCount()
{
    return gMountedPaks.size();
}

std::vector<std::string> GetMountedPakFilePaths()
{
    std::vector<std::string> paths;
    paths.reserve(gMountedPaks.size());
    for (const MountedPakFile& pak : gMountedPaks)
        paths.push_back(pak.masterPath);
    return paths;
}

std::vector<std::string> GetPakMountMessages()
{
    return gPakMountMessages;
}

std::string GeneratePakEncryptionKeyHex()
{
    std::random_device randomDevice;
    static constexpr char kHexDigits[] = "0123456789abcdef";

    std::string hexValue;
    hexValue.resize(kPakEncryptionKeySize * 2u);
    for (size_t index = 0; index < kPakEncryptionKeySize; ++index)
    {
        const uint8_t value = static_cast<uint8_t>(randomDevice() & 0xFFu);
        hexValue[index * 2u + 0u] = kHexDigits[(value >> 4u) & 0x0Fu];
        hexValue[index * 2u + 1u] = kHexDigits[value & 0x0Fu];
    }
    return hexValue;
}

bool CreatePakFile(const char* sourceDirectory, const char* outputDirectory, const char* name, const PakBuildOptions& options,
    std::string* outError, PakBuildReport* outReport)
{
    const auto fail = [outError](const std::string& message)
    {
        if (outError)
            *outError = message;
        return false;
    };

    if (!sourceDirectory || !sourceDirectory[0] || !outputDirectory || !outputDirectory[0] || !name)
        return fail("Usage requires a source directory, an output directory and a pak name");

    PakTier tier = PakTier::Base;
    if (!GetPakTierFromName(name, tier))
        return fail(std::string("Pak name must be engine, base, base_*, dlc_* or patch_* (lower case, digits, '_' or '-'): ") + name);
    if (options.archiveSizeLimit == 0)
        return fail("Archive size limit must be above zero");
    if (options.compressionLevel < 0 || options.compressionLevel > ZSTD_maxCLevel())
        return fail("Compression level must be 0 (off) to " + std::to_string(ZSTD_maxCLevel()));

    const fs::path sourceRoot = fs::absolute(fs::path(sourceDirectory)).lexically_normal();
    if (!fs::exists(sourceRoot) || !fs::is_directory(sourceRoot))
        return fail("Source directory does not exist");

    fs::path outputRoot = fs::absolute(fs::path(outputDirectory)).lexically_normal();
    if (!outputRoot.has_filename())
        outputRoot = outputRoot.parent_path();
    std::error_code createError;
    fs::create_directories(outputRoot, createError);
    if (createError)
        return fail("Failed to create output directory: " + outputRoot.string());

    PakEncryptionKey key = {};
    const bool encrypted = !options.encryptionKeyHex.empty();
    if (encrypted && !ParsePakEncryptionKeyHex(options.encryptionKeyHex, key, outError))
        return false;

    struct SourceFile
    {
        fs::path file;
        std::string path;
        const MountedPakEntry* reuse = nullptr;
    };
    std::vector<SourceFile> filesToPack;
    std::error_code walkError;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(sourceRoot, walkError))
    {
        if (walkError)
            break;
        if (!entry.is_regular_file())
            continue;

        const fs::path filePath = entry.path().lexically_normal();
        if (filePath.parent_path() == outputRoot && ToLower(filePath.extension().string()) == ".pak")
            continue;

        std::error_code relativeError;
        fs::path relativePath = fs::relative(filePath, sourceRoot, relativeError);
        if (relativeError)
            continue;

        const std::string archivePath = NormalizePakEntryPath(relativePath);
        if (!archivePath.empty())
            filesToPack.push_back({ filePath, archivePath });
    }
    if (walkError)
        return fail("Failed to enumerate source directory");

    std::sort(filesToPack.begin(), filesToPack.end(),
        [](const SourceFile& left, const SourceFile& right)
        {
            return left.path < right.path;
        });

    PakBuildReport report;
    MountedPakFile previous;
    if (!options.previousMasterPath.empty())
    {
        std::error_code existsError;
        if (options.forceRepack)
        {
            report.note = "repack requested";
        }
        else if (!fs::exists(options.previousMasterPath, existsError))
        {
            report.note = "no previous build of " + std::string(name);
        }
        else
        {
            std::string previousError;
            if (!LoadPakDescription(options.previousMasterPath.c_str(), options.encryptionKeyHex, previous, &previousError))
                return fail("Can't read the previous build (" + previousError + "). Use the same key, or write a full layout");
            if (previous.name != name)
                return fail("The previous build is pak " + previous.name + ", not " + name);
            if (previous.encrypted != encrypted)
                return fail(std::string("The previous build ") + (previous.encrypted ? "is" : "isn't") + " encrypted and this one " +
                    (encrypted ? "is" : "isn't") + ". Write a full layout");
            report.incremental = true;
        }
    }

    // A file keeps its place when path, size and CRC match an archived file of the previous build.
    if (report.incremental)
    {
        std::unordered_map<std::string, const MountedPakEntry*> previousEntries;
        for (const MountedPakEntry& entry : previous.entries)
        {
            if (entry.archive != kPakInlineArchive)
                previousEntries.emplace(entry.path, &entry);
        }

        uint64_t previousBytes = 0;
        for (const PakArchive& archive : previous.archives)
            previousBytes += archive.size;

        uint64_t keptBytes = 0;
        for (SourceFile& file : filesToPack)
        {
            const auto found = previousEntries.find(file.path);
            if (found == previousEntries.end())
                continue;
            std::error_code sizeError;
            const uint64_t size = fs::file_size(file.file, sizeError);
            if (sizeError || size != found->second->size)
                continue;

            std::vector<uint8_t> data;
            if (!LoadDiskFileBytes(file.file, data))
                return fail("Failed to read source file for packing: " + file.file.string());
            if (UpdateCrc32(0, data.data(), data.size()) == found->second->crc)
            {
                file.reuse = found->second;
                keptBytes += found->second->storedSize;
            }
        }

        const uint64_t unusedBytes = previousBytes - keptBytes;
        if (previousBytes > 0 && static_cast<double>(unusedBytes) > options.repackWasteRatio * static_cast<double>(previousBytes))
        {
            report.note = std::to_string(unusedBytes * 100u / previousBytes) + "% of the previous archives is no longer used";
            report.incremental = false;
            for (SourceFile& file : filesToPack)
                file.reuse = nullptr;
        }
    }

    std::vector<PakArchive> archives;
    if (report.incremental)
    {
        for (size_t index = 0; index < previous.archives.size(); ++index)
        {
            PakArchive archive = previous.archives[index];
            const fs::path target = outputRoot / GetPakArchiveFileName(name, index);
            std::error_code sameError;
            if (!fs::equivalent(archive.path, target, sameError))
            {
                std::error_code copyError;
                fs::copy_file(archive.path, target, fs::copy_options::overwrite_existing, copyError);
                if (copyError)
                    return fail("Failed to copy " + archive.path + " to " + target.string());
            }
            archive.path = target.string();
            archives.push_back(std::move(archive));
        }
    }

    std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> compressor(nullptr, &ZSTD_freeCCtx);
    if (options.compressionLevel > 0)
        compressor.reset(ZSTD_createCCtx());

    const fs::path masterPath = outputRoot / GetPakMasterFileName(name);
    std::ofstream master(masterPath, std::ios::binary | std::ios::trunc);
    if (!master.is_open())
        return fail("Failed to open " + masterPath.string());

    PakHeader header;
    header.flags = encrypted ? kPakFlagEncrypted : 0u;
    header.tier = tier;
    header.fileCount = static_cast<uint32_t>(filesToPack.size());
    if (encrypted)
        header.nonce = GenerateNonce();
    if (!WritePakHeader(master, header))
        return fail("Failed to write pak header");

    // Only the last archive is ever written to: appended to if it has room, else a new one is started.
    std::ofstream archiveFile;
    const auto closeArchive = [&]() -> bool
    {
        if (!archiveFile.is_open())
            return true;
        archiveFile.close();
        return !archiveFile.fail();
    };
    const auto openArchiveFor = [&](uint64_t size) -> bool
    {
        const bool full = !archives.empty() && archives.back().size > 0 && archives.back().size + size > options.archiveSizeLimit;
        if (!archives.empty() && !full && archiveFile.is_open())
            return true;
        if (!closeArchive())
            return fail("Failed to write " + archives.back().path);

        if (archives.empty() || full)
        {
            if (archives.size() >= kPakMaxArchives)
                return fail("Pak needs more than 65535 archives; raise the archive size limit");
            PakArchive next;
            next.path = (outputRoot / GetPakArchiveFileName(name, archives.size())).string();
            if (encrypted)
                next.nonce = GenerateNonce();
            archives.push_back(std::move(next));
            archiveFile.open(fs::path(archives.back().path), std::ios::binary | std::ios::trunc);
        }
        else
        {
            archiveFile.open(fs::path(archives.back().path), std::ios::binary | std::ios::in | std::ios::out);
            archiveFile.seekp(0, std::ios::end);
            if (archiveFile.is_open() && static_cast<uint64_t>(archiveFile.tellp()) != archives.back().size)
                return fail("Archive changed size while packing: " + archives.back().path);
        }
        if (!archiveFile.is_open())
            return fail("Failed to open " + archives.back().path);
        return true;
    };

    std::vector<MountedPakEntry> entries;
    entries.reserve(filesToPack.size());
    for (const SourceFile& file : filesToPack)
    {
        if (file.reuse)
        {
            entries.push_back(*file.reuse);
            ++report.keptFiles;
            report.sourceBytes += file.reuse->size;
            report.storedBytes += file.reuse->storedSize;
            continue;
        }

        std::vector<uint8_t> data;
        if (!LoadDiskFileBytes(file.file, data))
            return fail("Failed to read source file for packing: " + file.file.string());

        MountedPakEntry entry;
        entry.path = file.path;
        entry.size = static_cast<uint64_t>(data.size());
        entry.crc = UpdateCrc32(0, data.data(), data.size());

        // Kept only when it saves at least 1/16 of the file.
        if (compressor && data.size() >= kPakMinCompressSize)
        {
            std::vector<uint8_t> compressed(ZSTD_compressBound(data.size()));
            const size_t written = ZSTD_compressCCtx(compressor.get(), compressed.data(), compressed.size(), data.data(), data.size(), options.compressionLevel);
            if (ZSTD_isError(written))
                return fail("Failed to compress " + file.path + ": " + ZSTD_getErrorName(written));
            if (written <= data.size() - data.size() / 16u)
            {
                compressed.resize(written);
                data.swap(compressed);
                entry.codec = kPakCodecZstd;
            }
        }
        entry.storedSize = static_cast<uint64_t>(data.size());
        report.sourceBytes += entry.size;
        report.storedBytes += entry.storedSize;

        std::ostream* out = &master;
        const PakNonce* nonce = &header.nonce;
        PakArchive* archive = nullptr;
        if (entry.storedSize > options.inlineSizeLimit)
        {
            if (!openArchiveFor(entry.storedSize))
                return false;
            archive = &archives.back();
            out = &archiveFile;
            nonce = &archive->nonce;
            entry.archive = static_cast<uint16_t>(archives.size() - 1u);
            entry.offset = archive->size;
        }
        else
        {
            entry.archive = kPakInlineArchive;
            entry.offset = static_cast<uint64_t>(master.tellp());
        }

        if (encrypted && !data.empty())
            XorChaCha20(key, *nonce, entry.offset, data.data(), data.size());
        if (!data.empty())
            out->write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out->good())
            return fail("Failed to write pak data for " + entry.path);
        if (archive)
        {
            archive->crc = UpdateCrc32(archive->crc, data.data(), data.size());
            archive->size += entry.storedSize;
            report.appendedBytes += entry.storedSize;
        }

        ++report.writtenFiles;
        entries.push_back(std::move(entry));
    }
    if (!closeArchive())
        return fail("Failed to write " + archives.back().path);

    header.archiveCount = static_cast<uint32_t>(archives.size());
    header.archiveTableOffset = static_cast<uint64_t>(master.tellp());
    for (const PakArchive& archive : archives)
    {
        const uint32_t reserved = 0;
        if (!WriteValue(master, archive.size) || !WriteValue(master, archive.crc) ||
            !master.write(reinterpret_cast<const char*>(archive.nonce.data()), archive.nonce.size()) ||
            !WriteValue(master, reserved))
        {
            return fail("Failed to write pak archive table");
        }
        report.archiveBytes += archive.size;
    }

    std::vector<uint8_t> indexBytes;
    AppendValue(indexBytes, kPakIndexMagic);
    AppendValue(indexBytes, static_cast<uint32_t>(entries.size()));
    uint64_t referencedBytes = 0;
    for (const MountedPakEntry& entry : entries)
    {
        AppendString(indexBytes, entry.path);
        AppendValue(indexBytes, entry.crc);
        AppendValue(indexBytes, entry.archive);
        AppendValue(indexBytes, entry.codec);
        AppendValue(indexBytes, entry.offset);
        AppendValue(indexBytes, entry.storedSize);
        AppendValue(indexBytes, entry.size);
        if (entry.archive != kPakInlineArchive)
            referencedBytes += entry.storedSize;
    }
    report.unusedBytes = report.archiveBytes - referencedBytes;

    header.indexOffset = static_cast<uint64_t>(master.tellp());
    header.indexSize = static_cast<uint64_t>(indexBytes.size());
    if (encrypted)
        XorChaCha20(key, header.nonce, header.indexOffset, indexBytes.data(), indexBytes.size());
    master.write(reinterpret_cast<const char*>(indexBytes.data()), static_cast<std::streamsize>(indexBytes.size()));
    if (!master.good())
        return fail("Failed to write pak index");

    master.seekp(0, std::ios::beg);
    if (!WritePakHeader(master, header))
        return fail("Failed to finalize pak header");
    master.close();
    if (master.fail())
        return fail("Failed to write " + masterPath.string());

    // Archives left over from an earlier, larger build of this pak.
    std::error_code listError;
    for (const fs::directory_entry& entry : fs::directory_iterator(outputRoot, listError))
    {
        size_t archiveIndex = 0;
        if (entry.is_regular_file() && ParsePakArchiveIndex(entry.path().filename().string(), name, archiveIndex) && archiveIndex >= archives.size())
        {
            std::error_code removeError;
            fs::remove(entry.path(), removeError);
            if (removeError)
                return fail("Failed to remove stale archive " + entry.path().string());
        }
    }

    if (outReport)
        *outReport = std::move(report);
    return true;
}

bool ExtractPakFile(const char* masterPath, const char* outputDirectory, std::string* outError, const char* encryptionKeyHex)
{
    if (!masterPath || !masterPath[0] || !outputDirectory || !outputDirectory[0])
    {
        if (outError)
            *outError = "Usage requires an input pak path and output directory";
        return false;
    }

    const std::string keyHex = encryptionKeyHex && encryptionKeyHex[0] ? std::string(encryptionKeyHex) : GetEffectivePakEncryptionKeyHex();
    MountedPakFile pak;
    if (!LoadPakDescription(masterPath, keyHex, pak, outError))
        return false;

    // A trailing separator would leave an empty last path element.
    fs::path outputRoot = fs::absolute(fs::path(outputDirectory)).lexically_normal();
    if (!outputRoot.has_filename())
        outputRoot = outputRoot.parent_path();

    for (const MountedPakEntry& entry : pak.entries)
    {
        const fs::path entryRelative = fs::path(entry.path).lexically_normal();
        if (entryRelative.is_absolute() || entryRelative.begin()->string() == "..")
        {
            if (outError)
                *outError = "Pak entry path is unsafe: " + entry.path;
            return false;
        }

        const fs::path destPath = (outputRoot / entryRelative).lexically_normal();
        if (!PathStartsWith(destPath, outputRoot))
        {
            if (outError)
                *outError = "Pak entry path escapes output directory: " + entry.path;
            return false;
        }

        std::error_code mkdirError;
        fs::create_directories(destPath.parent_path(), mkdirError);
        if (mkdirError)
        {
            if (outError)
                *outError = "Failed to create output directory for: " + entry.path;
            return false;
        }

        std::vector<uint8_t> data;
        if (!ReadPakEntryBytes(pak, entry, data, outError))
            return false;
        if (UpdateCrc32(0, data.data(), data.size()) != entry.crc)
        {
            if (outError)
                *outError = "Pak entry is damaged (CRC mismatch): " + entry.path;
            return false;
        }

        std::ofstream outFile(destPath, std::ios::binary | std::ios::trunc);
        if (!outFile.is_open())
        {
            if (outError)
                *outError = "Failed to open output file: " + destPath.string();
            return false;
        }

        if (!data.empty())
            outFile.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!outFile.good())
        {
            if (outError)
                *outError = "Failed to write output file: " + destPath.string();
            return false;
        }
    }
    return true;
}

bool VerifyPakFile(const char* masterPath, std::vector<std::string>& outProblems, std::string* outError, const char* encryptionKeyHex)
{
    outProblems.clear();
    if (!masterPath || !masterPath[0])
    {
        if (outError)
            *outError = "Missing pak path";
        return false;
    }

    const std::string keyHex = encryptionKeyHex && encryptionKeyHex[0] ? std::string(encryptionKeyHex) : GetEffectivePakEncryptionKeyHex();
    MountedPakFile pak;
    if (!LoadPakDescription(masterPath, keyHex, pak, outError))
        return false;

    std::vector<char> buffer(1u << 20u);
    for (const PakArchive& archive : pak.archives)
    {
        std::ifstream file(fs::path(archive.path), std::ios::binary);
        uint32_t crc = 0;
        while (file)
        {
            file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            crc = UpdateCrc32(crc, reinterpret_cast<const uint8_t*>(buffer.data()), static_cast<size_t>(file.gcount()));
        }
        if (!file.eof())
            outProblems.push_back("Failed to read " + archive.path);
        else if (crc != archive.crc)
            outProblems.push_back("Archive is damaged (CRC mismatch): " + archive.path);
    }

    for (const MountedPakEntry& entry : pak.entries)
    {
        std::vector<uint8_t> data;
        std::string entryError;
        if (!ReadPakEntryBytes(pak, entry, data, &entryError))
            outProblems.push_back(entryError);
        else if (UpdateCrc32(0, data.data(), data.size()) != entry.crc)
            outProblems.push_back("File is damaged (CRC mismatch): " + entry.path);
    }
    return true;
}
