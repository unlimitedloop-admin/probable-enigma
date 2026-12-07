#include "pch.h"

#include "AudioInitializer.h"

#include "ApuVoice.h"
#include "AudioConfigLoader.h"
#include "BgmManager.h"
#include "FamiStudioApuTrack.h"
#include "SeManager.h"
#include "SePriority.h"

namespace mm2hack::apps::systems::audio
{
    bool AudioInitializer::InitializeAudio(
        const AudioConfigLoader& loader,
        BgmManager& bgmManager,
        SeManager& seManager)
    {
        // Registration of BGM.
        for (const auto& [name, config] : loader.GetBgmConfigs())
        {
            if (config.famiStudio) continue;
            std::vector<std::wstring> filepaths;
            std::vector<int> volumes;
            std::vector<ApuVoice> voices;
            for (const auto& ch : config.channels)
            {
                filepaths.push_back(ch.file);
                volumes.push_back(ch.volume);
                voices.push_back(ch.voice);
            }
            if (!bgmManager.RegisterBgm(
                name, filepaths, volumes, voices, config.loopStart, config.loopEnd))
            {
                return false;
            }
        }

        // Registration of SE.
        for (const auto& [name, config] : loader.GetSeConfigs())
        {
            std::vector<std::wstring> filepaths;
            std::vector<int> volumes;
            std::vector<ApuVoice> voices;
            std::vector<SePriority> priorities;
            for (const auto& ch : config.channels)
            {
                if (!config.famiStudio) filepaths.push_back(ch.file);
                volumes.push_back(ch.volume);
                voices.push_back(ch.voice);
                priorities.push_back(ch.priority);
            }
            std::vector<std::vector<std::int16_t>> pcm;
            std::int64_t loopStartSample = -1;
            if (config.famiStudio)
            {
                try
                {
                    const auto& source = *config.famiStudio;
                    const auto song = nes::load(source.file, source.song);
                    const auto count = static_cast<std::size_t>(nes::sampleAt(song.frames()));
                    if (song.loop >= 0)
                        loopStartSample = nes::sampleAt(song.frames() - song.frames(song.loop));
                    pcm.resize(voices.size());
                    for (std::size_t index = 0; index < kApuVoiceCount; ++index)
                    {
                        const auto voice = static_cast<ApuVoice>(index);
                        const auto configured = std::ranges::find(voices, voice);
                        nes::ApuTrack track(song, voice);
                        nes::ApuDac dac;
                        std::vector<std::int16_t> samples(count);
                        for (auto& sample : samples)
                        {
                            const int level = track.nextLevel();
                            sample = dac.sample(
                                voice == ApuVoice::Pulse1 || voice == ApuVoice::Pulse2 ? level : 0,
                                voice == ApuVoice::Triangle ? level : 0, voice == ApuVoice::Noise ? level : 0,
                                voice == ApuVoice::Dpcm ? level : 0);
                        }
                        const bool audible = std::ranges::any_of(samples, [](auto value) { return value != 0; });
                        const bool declared = configured != voices.end();
                        if (audible != declared) return false;
                        if (declared) pcm[configured - voices.begin()] = std::move(samples);
                    }
                }
                catch (const std::exception&)
                {
                    return false;
                }
            }
            if (!seManager.LoadSe(
                name,
                filepaths,
                volumes,
                voices,
                priorities,
                config.loopStart,
                config.loopEnd,
                config.restorePolicy,
                std::move(pcm),
                nes::sampleRate,
                loopStartSample))
            {
                return false;
            }
        }

        return true;
    }
}
