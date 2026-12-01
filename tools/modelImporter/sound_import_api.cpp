#include "sound_import_api.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "audio_decoders.h"
#include "sound_file.h"

namespace
{
    std::string Lowercase(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
            [](unsigned char ch)
            {
                return static_cast<char>(std::tolower(ch));
            });
        return value;
    }

    bool DecodeWav(const std::vector<uint8_t>& data, SoundFileData& sound)
    {
        unsigned int channels = 0;
        unsigned int sampleRate = 0;
        drwav_uint64 frames = 0;
        float* decoded = drwav_open_memory_and_read_pcm_frames_f32(data.data(), data.size(), &channels, &sampleRate, &frames, nullptr);
        if (!decoded)
            return false;
        sound.channels = channels;
        sound.sampleRate = sampleRate;
        sound.samples.assign(decoded, decoded + frames * channels);
        drwav_free(decoded, nullptr);
        return true;
    }

    bool DecodeMp3(const std::vector<uint8_t>& data, SoundFileData& sound)
    {
        drmp3_config config = {};
        drmp3_uint64 frames = 0;
        float* decoded = drmp3_open_memory_and_read_pcm_frames_f32(data.data(), data.size(), &config, &frames, nullptr);
        if (!decoded)
            return false;
        sound.channels = config.channels;
        sound.sampleRate = config.sampleRate;
        sound.samples.assign(decoded, decoded + frames * config.channels);
        drmp3_free(decoded, nullptr);
        return true;
    }

    bool DecodeOgg(const std::vector<uint8_t>& data, SoundFileData& sound)
    {
        int vorbisError = 0;
        stb_vorbis* vorbis = stb_vorbis_open_memory(data.data(), static_cast<int>(data.size()), &vorbisError, nullptr);
        if (!vorbis)
            return false;
        const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
        sound.channels = static_cast<uint32_t>(info.channels);
        sound.sampleRate = info.sample_rate;

        std::vector<float> block(4096u * static_cast<size_t>(info.channels));
        for (;;)
        {
            const int frames = stb_vorbis_get_samples_float_interleaved(vorbis, info.channels, block.data(), static_cast<int>(block.size()));
            if (frames <= 0)
                break;
            sound.samples.insert(sound.samples.end(), block.begin(), block.begin() + static_cast<ptrdiff_t>(frames) * info.channels);
        }
        stb_vorbis_close(vorbis);
        return true;
    }
}

bool CanImportSoundSource(const std::string& path)
{
    const std::string extension = Lowercase(std::filesystem::path(path).extension().string());
    return extension == ".wav" || extension == ".mp3" || extension == ".ogg";
}

bool ImportSoundToSnd(const std::string& inputPath, const std::string& outputPath, std::string& error, bool compress)
{
    const std::string extension = Lowercase(std::filesystem::path(inputPath).extension().string());
    if (!CanImportSoundSource(inputPath))
    {
        error = "Unsupported source format: " + extension;
        return false;
    }

    std::vector<uint8_t> data;
    {
        std::ifstream source(std::filesystem::path(inputPath), std::ios::binary);
        data.assign(std::istreambuf_iterator<char>(source), {});
    }
    if (data.empty())
    {
        error = "Failed to read source audio";
        return false;
    }

    SoundFileData sound = {};
    sound.sourcePath = std::filesystem::path(inputPath).filename().string();

    bool decoded = false;
    if (extension == ".wav")
        decoded = DecodeWav(data, sound);
    else if (extension == ".mp3")
        decoded = DecodeMp3(data, sound);
    else
        decoded = DecodeOgg(data, sound);
    if (!decoded)
    {
        error = "Failed to decode source audio";
        return false;
    }

    if (sound.sampleRate == 0 || sound.channels == 0 || sound.channels > 2)
    {
        error = "Only mono and stereo sounds with a valid sample rate are supported";
        return false;
    }
    if (sound.samples.empty())
    {
        error = "Source audio has no samples";
        return false;
    }

    sound.frameCount = static_cast<uint32_t>(sound.samples.size() / sound.channels);
    if (compress)
        sound.encoding = SoundEncoding::Qoa;
    return SaveSndFile(outputPath.c_str(), sound, &error);
}
