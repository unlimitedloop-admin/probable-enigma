#include "pch.h"

#include "AudioInitializer.h"

#include <cmath>
#include <exception>
#include <numbers>
#include <numeric>

#include "ApuVoice.h"
#include "AudioConfigLoader.h"
#include "FamiStudioApuTrack.h"
#include "NesApuOscillators.h"
#include "SeManager.h"
#include "SePriority.h"

namespace mm2hack::apps::systems::audio
{
    namespace
    {
        std::vector<std::int16_t> RenderBandLimitedPulse(
            const nes::Song& song, ApuVoice voice, bool preservePhase, std::size_t count)
        {
            constexpr int oversampling = 8;
            constexpr int rate = nes::sampleRate * oversampling;
            constexpr int half = 256;
            constexpr double cutoff = 20000.0 / rate;
            constexpr double pi = std::numbers::pi;
            static const auto kernel = [] {
                std::array<double, 2 * half + 1> weights{};
                for (int k = -half; k <= half; ++k)
                {
                    const double window = 0.42 + 0.5 * std::cos(pi * k / half) +
                        0.08 * std::cos(2 * pi * k / half);
                    const double sinc = k == 0 ? 2 * cutoff : std::sin(2 * pi * cutoff * k) / (pi * k);
                    weights[k + half] = sinc * window;
                }
                const double gain = std::accumulate(weights.begin(), weights.end(), 0.0);
                for (auto& weight : weights) weight /= gain;
                return weights;
            }();

            const auto highCount = static_cast<std::size_t>(nes::sampleAt(song.frames(), rate));
            std::vector<std::int16_t> oversampled(std::max(highCount, count * oversampling) + 2 * half);
            nes::ApuTrack track(song, voice, preservePhase, rate);
            nes::ApuDac dac(rate);
            for (std::size_t i = 0; i < highCount; ++i)
                oversampled[i + half] = dac.sample(track.nextLevel());

            std::vector<std::int16_t> samples(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                const double filtered = std::inner_product(
                    kernel.begin(), kernel.end(), oversampled.data() + i * oversampling, 0.0);
                samples[i] = static_cast<std::int16_t>(std::clamp(std::lround(filtered), -32768L, 32767L));
            }
            return samples;
        }
    }

    bool AudioInitializer::InitializeAudio(
        const AudioConfigLoader& loader,
        SeManager& seManager)
    {
        // Registration of SE.
        for (const auto& [name, config] : loader.GetSeConfigs())
        {
            std::vector<int> volumes;
            std::vector<ApuVoice> voices;
            std::vector<SePriority> priorities;
            for (const auto& ch : config.channels)
            {
                volumes.push_back(ch.volume);
                voices.push_back(ch.voice);
                priorities.push_back(ch.priority);
            }
            std::vector<std::vector<std::int16_t>> pcm;
            std::int64_t loopStartSample = -1;
            try
            {
                const auto& source = config.famiStudio;
                const auto song = nes::load(source.file, source.song);
                const auto count = static_cast<std::size_t>(nes::sampleAt(song.frames()));
                if (song.loop >= 0)
                    loopStartSample = nes::sampleAt(static_cast<int64_t>(song.frames()) - song.frames(song.loop));
                pcm.resize(voices.size());
                for (std::size_t index = 0; index < kApuVoiceCount; ++index)
                {
                    const auto voice = static_cast<ApuVoice>(index);
                    const auto configured = std::ranges::find(voices, voice);
                    const bool pulse = voice == ApuVoice::Pulse1 || voice == ApuVoice::Pulse2;
                    std::vector<std::int16_t> samples;
                    if (config.bandLimitPulse && pulse && configured != voices.end())
                        samples = RenderBandLimitedPulse(song, voice, config.preservePulsePhase, count);
                    else
                    {
                        nes::ApuTrack track(song, voice, config.preservePulsePhase);
                        nes::ApuDac dac;
                        samples.resize(count);
                        for (auto& sample : samples)
                        {
                            const int level = track.nextLevel();
                            sample = dac.sample(pulse ? level : 0,
                                voice == ApuVoice::Triangle ? level : 0, voice == ApuVoice::Noise ? level : 0,
                                voice == ApuVoice::Dpcm ? level : 0);
                        }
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
            if (!seManager.LoadSe(
                name,
                volumes,
                voices,
                priorities,
                std::move(pcm),
                nes::sampleRate,
                config.restorePolicy,
                loopStartSample,
                config.pageScrollPolicy))
            {
                return false;
            }
        }

        return true;
    }
}
