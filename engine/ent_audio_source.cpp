#include "ent_audio_source.h"
#include "entity_components.h"
#include "game_context.h"
#include "text_parse_utils.h"

void AudioSourceComponent::OnSpawn(const EntityContext& context)
{
    if (!soundFile.empty() && (loop || autoPlay))
        Play(context.game, context.world, context.self);
}

void AudioSourceComponent::OnTeleport(const EntityContext& context)
{
    const TransformComponent* transform = context.Get<TransformComponent>();
    if (transform && context.game && context.game->audio && voice != 0 && spatial)
        context.game->audio->UpdateVoice3D(voice, transform->position, attenuation);
}

void AudioSourceComponent::OnKeysChanged(const EntityContext& context)
{
    if (IsPlaying(context.game) && soundFile != playingFile)
        Play(context.game, context.world, context.self);
    else
        OnTeleport(context);
}

void AudioSourceComponent::Play(GameContext* game, EcsWorld& world, EntityHandle self)
{
    if (!game || !game->audio || soundFile.empty())
        return;
    Stop(game);
    const TransformComponent* transform = world.Get<TransformComponent>(self);
    const Vector3 position = transform ? transform->position : Vector3{};
    playingFile = soundFile;
    voice = spatial ? game->audio->Play3D(position, attenuation, soundFile.c_str(), volume, pitch, loop, bus, spatialOptions)
                    : game->audio->Play2D(soundFile.c_str(), volume, pitch, loop, bus);
}

void AudioSourceComponent::Stop(GameContext* game)
{
    if (game && game->audio && voice != 0)
        game->audio->StopVoice(voice);
    voice = 0;
}

bool AudioSourceComponent::IsPlaying(const GameContext* game) const
{
    return game && game->audio && voice != 0 && game->audio->IsVoicePlaying(voice);
}

void AudioSourceComponent::InputToggle(const EntityInput& input)
{
    if (IsPlaying(input.game))
        Stop(input.game);
    else
        Play(input.game, input.world, input.self);
}

bool AudioSourceComponent::ApplyKey(std::string_view name, const std::string& value)
{
    if (name == "Sound")
    {
        soundFile = textparse::ParseString(value);
        return true;
    }

    if (name == "Attenuation")
    {
        attenuation = textparse::ParseFloat(value, attenuation);
        return true;
    }

    if (name == "Volume")
    {
        volume = textparse::ParseFloat(value, volume);
        return true;
    }

    if (name == "Pitch")
    {
        pitch = textparse::ParseFloat(value, pitch);
        return true;
    }

    if (name == "Loop")
    {
        loop = textparse::ParseBool(value, loop);
        return true;
    }

    if (name == "AutoPlay")
    {
        autoPlay = textparse::ParseBool(value, autoPlay);
        return true;
    }

    if (name == "Bus")
    {
        const std::string busName = textparse::ParseString(value);
        for (size_t index = 0; index < static_cast<size_t>(AudioBus::Count); ++index)
        {
            if (busName == AudioBusName(static_cast<AudioBus>(index)))
                bus = static_cast<AudioBus>(index);
        }
        return true;
    }

    if (name == "Occlusion")
    {
        spatialOptions.occlusion = textparse::ParseBool(value, spatialOptions.occlusion);
        return true;
    }

    if (name == "Reflections")
    {
        spatialOptions.reflections = textparse::ParseBool(value, spatialOptions.reflections);
        return true;
    }

    if (name == "Spatial")
    {
        spatial = textparse::ParseBool(value, spatial);
        return true;
    }

    return false;
}

void RegisterAudioSourceSystems(SystemScheduler& systems)
{
    systems.Add({ "AudioSources", SystemPhase::AudioSync, [](EcsWorld& ecs, const SystemContext& context)
        {
            AudioSystem* audio = context.game ? context.game->audio : nullptr;
            if (!audio)
                return;
            for (auto [entity, transform, source] : ecs.Query<const TransformComponent, const AudioSourceComponent>())
            {
                if (source.voice == 0)
                    continue;
                if (source.spatial)
                    audio->UpdateVoice3D(source.voice, transform.position, source.attenuation);
                audio->SetVoiceVolume(source.voice, source.volume);
                audio->SetVoicePitch(source.voice, source.pitch);
            }
        } });
}
