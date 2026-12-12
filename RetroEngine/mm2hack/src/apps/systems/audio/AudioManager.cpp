#include "pch.h"

#include "AudioManager.h"

#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <string_view>

#include "ApuVoice.h"
#include "AudioConfigLoader.h"
#include "AudioInitializer.h"
#include "BgmTransportState.h"
#include "ChannelManager.h"
#include "config/SoundConfig.h"
#include "FamiStudioApuTrack.h"
#include "NesApuOscillators.h"
#include "SeTransportState.h"
#include "SoundChannel.h"
#include "utils/output_debug.h"
#include "utils/string_converter.h"

namespace mm2hack::apps::systems::audio
{
    struct AudioManager::FamiStudioPlayer
    {
        FamiStudioPlayer(std::wstring name, const FamiStudioSource& source)
            : trackName(std::move(name)), song(nes::load(source.file, source.song)), mix(song)
        {
            if (song.loop < 0)
                throw std::runtime_error("FamiStudio BGM requires a loop point");
            if (std::ranges::none_of(song.channels, [](const auto& channel) {
                return !channel.instances.empty();
            }))
                throw std::runtime_error("Song has no NES APU pattern instances");
        }

        ~FamiStudioPlayer()
        {
            if (handle >= 0)
                DxLib::DeleteSoftSoundPlayer(handle);
        }

        bool Initialize()
        {
            handle = DxLib::MakeSoftSoundPlayerCustom(1, 16, nes::sampleRate);
            return handle >= 0;
        }

        bool Start(double gain, const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned)
        {
            return Queue(gain, muted, owned) && DxLib::StartSoftSoundPlayer(handle) == 0;
        }

        std::int64_t EndSample() const
        {
            return nes::sampleAt(song.frames());
        }

        std::int64_t NormalizePosition(std::int64_t sample) const
        {
            const auto end = EndSample();
            if (sample < end) return sample;
            const auto loopStart = nes::sampleAt(song.frames() - song.frames(song.loop));
            return loopStart + (sample - end) % (end - loopStart);
        }

        void Seek(std::int64_t sample)
        {
            const std::array<bool, kApuVoiceCount> silent{};
            while (renderedSamples < sample)
            {
                mix.nextSample(silent, silent);
                ++renderedSamples;
            }
        }

        std::int64_t PlaybackPosition() const
        {
            if (paused) return pausedSample;
            const int pending = BufferedSamples();
            if (pending < 0) return -1;
            return NormalizePosition(std::max<std::int64_t>(0, renderedSamples - pending));
        }

        int BufferedSamples() const
        {
            int buffered = 0;
            const int queued = DxLib::GetStockDataLengthSoftSoundPlayer(handle, &buffered);
            return queued < 0 ? -1 : queued + buffered;
        }

        double Gain(double gain) const
        {
            return fadeTotal > 0 ? gain * fadeRemaining / fadeTotal : gain;
        }

        bool Queue(double gain, const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned, int* observedPending = nullptr)
        {
            constexpr int targetSamples = nes::sampleRate * 80 / 1000;
            const int pending = BufferedSamples();
            if (observedPending) *observedPending = pending;
            if (pending < 0) return false;
            const int needed = targetSamples - pending;
            if (needed <= 0) return true;

            std::array<std::int16_t, targetSamples> pcm{};
            for (int i = 0; i < needed; ++i)
                pcm[i] = static_cast<std::int16_t>(std::lround(mix.nextSample(muted, owned) * gain));
            if (DxLib::AddDirectDataSoftSoundPlayer(handle, pcm.data(), needed) != 0)
                return false;
            const auto copied = std::min(static_cast<int>(waveform.size()), needed);
            std::move(waveform.begin() + copied, waveform.end(), waveform.begin());
            std::copy_n(pcm.begin() + needed - copied, copied, waveform.end() - copied);
            renderedSamples += needed;
            return true;
        }

        std::wstring trackName;
        nes::Song song;
        nes::ApuMix mix;
        std::array<std::int16_t, 480> waveform{};
        int handle = -1;
        bool paused = false;
        std::int64_t pausedSample = 0;
        std::int64_t renderedSamples = 0;
        int fadeTotal = 0;
        int fadeRemaining = 0;
    };

    struct AudioManager::PreviewBank
    {
        AudioConfigLoader config;
        SeManager effects{SeManager::SoundChannelFactory{}};
    };

    struct AudioManager::PlaybackTrace
    {
        std::ofstream csv{"apu-game-trace.csv"};
        std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    };

    AudioManager::AudioManager()
        : _mixer(_seManager)
    {
    }

    AudioManager::~AudioManager() = default;

    bool AudioManager::Initialize(const std::wstring& configPath)
    {
        AudioConfigLoader config;
        if (!config.LoadFromFile(configPath) ||
            !AudioInitializer::InitializeAudio(config, _seManager))
            return false;
        _famiStudioPlayer.reset();
        _config = std::move(config);
        return true;
    }

    bool AudioManager::BeginPreviewBank(AudioConfigLoader config)
    {
        if (_previousBank) return false;
        auto bank = std::make_unique<PreviewBank>();
        if (!AudioInitializer::InitializeAudio(config, bank->effects)) return false;

        StopBgm();
        _seManager.SwapBank(bank->effects);
        bank->config = std::exchange(_config, std::move(config));
        _previousBank = std::move(bank);
        return true;
    }

    void AudioManager::EndPreviewBank()
    {
        if (!_previousBank) return;
        StopBgm();
        _seManager.SwapBank(_previousBank->effects);
        _config = std::move(_previousBank->config);
        _previousBank.reset();
    }

    void AudioManager::CopyBgmWaveform(std::span<float> samples) const
    {
        std::ranges::fill(samples, 0.0f);
        if (!_famiStudioPlayer || _famiStudioPlayer->paused) return;
        const auto& pcm = _famiStudioPlayer->waveform;
        const auto count = std::min(samples.size(), pcm.size());
        std::transform(pcm.end() - count, pcm.end(), samples.begin(),
            [](auto sample) { return sample / 32768.0f; });
    }

    bool AudioManager::CopySeWaveform(const std::wstring& name, std::span<float> samples) const
    {
        return _seManager.CopyWaveform(name, samples);
    }

    int AudioManager::GetBgmBufferedSamples() const
    {
        return _famiStudioPlayer ? _famiStudioPlayer->BufferedSamples() : -1;
    }

    bool AudioManager::EnablePlaybackTrace()
    {
        if (_playbackTrace) return true;
        auto trace = std::make_unique<PlaybackTrace>();
        trace->csv << "elapsed_us,event,id,pending_samples,bgm_active,se_voice_mask,master,bgm,se,enabled\n";
        if (!trace->csv) return false;
        _playbackTrace = std::move(trace);
        return true;
    }

    void AudioManager::traceEvent_(std::string_view event, const std::wstring& id, int pending)
    {
        if (!_playbackTrace) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - _playbackTrace->start).count();
        unsigned voiceMask = 0;
        for (std::size_t i = 0; i < kApuVoiceCount; ++i)
        {
            if (_seManager.IsVoiceOwnedBySe(static_cast<ApuVoice>(i)))
                voiceMask |= 1u << i;
        }
        auto& csv = _playbackTrace->csv;
        csv << elapsed << ',' << event << ',' << std::quoted(utils::wstring_to_utf8(id)) << ','
            << pending << ',' << IsFamiStudioBgmActive() << ',' << voiceMask << ','
            << _mixer.GetMasterVolume() << ',' << _mixer.GetBgmVolume() << ','
            << _mixer.GetSeVolume() << ',' << _enabled << '\n';
        if (event == "release" || event == "volume") csv.flush();
    }

    bool AudioManager::Initialize(const std::wstring_view configPath)
    {
        return Initialize(std::wstring(configPath));
    }

    void AudioManager::PlayBgm(const std::wstring& name)
    {
        const auto& tracks = _config.GetBgmConfigs();
        if (const auto it = tracks.find(name); it != tracks.end())
        {
            const auto& source = it->second.famiStudio;
            try
            {
                auto next = std::make_unique<FamiStudioPlayer>(name, source);
                if (!next->Initialize() ||
                    !next->Start(famiStudioGain_(), famiStudioMutedVoices_(), seOwnedVoices_()))
                    throw std::runtime_error("Could not start the PCM stream");
                _famiStudioPlayer = std::move(next);
                traceEvent_("bgm_start", name);
            }
            catch (const std::exception& e)
            {
                const auto reason = utils::utf8_to_wstring(e.what());
                utils::debug_log(L"FamiStudio BGM {} failed: {}", name, reason);
            }
            return;
        }
    }

    void AudioManager::StopBgm()
    {
        if (!_famiStudioPlayer) return;
        _famiStudioPlayer.reset();
        traceEvent_("bgm_stop");
    }

    void AudioManager::FadeOutBgm(int frames)
    {
        if (_famiStudioPlayer)
        {
            if (frames <= 0)
                StopBgm();
            else
                _famiStudioPlayer->fadeTotal = _famiStudioPlayer->fadeRemaining =
                    std::min(frames, BgmTransportState::kMaxFadeFrames);
            return;
        }
    }

    void AudioManager::SetBgmVolume(int volume)
    {
        _mixer.SetBgmVolume(toDxVolume_(volume));
    }

    void AudioManager::PlaySe(const std::wstring& name)
    {
        _seManager.PlaySe(name);
        if (_famiStudioPlayer)
            _famiStudioPlayer->mix.interrupt(seOwnedVoices_());
        traceEvent_("se_request", name);
    }

    void AudioManager::StopSe(const std::wstring& name)
    {
        _seManager.StopSe(name);
    }

    void AudioManager::SetSeVolume(int volume)
    {
        _mixer.SetSeVolume(toDxVolume_(volume));
    }

    void AudioManager::SetMasterVolume(int volume)
    {
        _mixer.SetMasterVolume(toDxVolume_(volume));
    }

    void AudioManager::OutputBGMMasterVolume()
    {
        const auto gain = famiStudioGain_();
        utils::debug_log(L"[AudioManager] BGM gain: {}", gain);
    }

    void AudioManager::MuteChannel(SoundChip chip, int index, bool mute)
    {
        auto key = std::make_pair(chip, index);
        if (mute) _mutedChannels.insert(key);
        else _mutedChannels.erase(key);

    }

    void AudioManager::Pause()
    {
        if (_famiStudioPlayer && !_famiStudioPlayer->paused &&
            DxLib::StopSoftSoundPlayer(_famiStudioPlayer->handle) == 0)
        {
            _famiStudioPlayer->pausedSample = _famiStudioPlayer->PlaybackPosition();
            _famiStudioPlayer->paused = true;
        }
        _seManager.Pause();
    }

    void AudioManager::PauseSe()
    {
        _seManager.Pause();
    }

    void AudioManager::ResumeSe()
    {
        _seManager.Resume();
    }

    void AudioManager::Resume()
    {
        _seManager.Resume();
        if (_famiStudioPlayer && _famiStudioPlayer->paused)
        {
            auto& player = *_famiStudioPlayer;
            if (player.Start(player.Gain(famiStudioGain_()), famiStudioMutedVoices_(), seOwnedVoices_()))
                player.paused = false;
        }
    }

    bool AudioManager::CaptureBgmState(BgmTransportState& state) const
    {
        if (!_famiStudioPlayer)
        {
            state = {};
            state.master_volume = static_cast<int>(std::lround(
                famiStudioGain_() * config::SystemConfig::kAudioMaxVolume));
            return true;
        }

        const auto& player = *_famiStudioPlayer;
        BgmTransportState captured{};
        captured.track_name = player.trackName;
        captured.playback_status = player.paused ? BgmPlaybackStatus::Paused : BgmPlaybackStatus::Playing;
        captured.fami_studio_sample = player.PlaybackPosition();
        captured.master_volume = static_cast<int>(std::lround(
            famiStudioGain_() * config::SystemConfig::kAudioMaxVolume));
        captured.is_fading = player.fadeTotal > 0;
        captured.fade_frames_remaining = player.fadeRemaining;
        captured.fami_studio_fade_total = player.fadeTotal;
        if (!captured.IsValid()) return false;
        state = std::move(captured);
        return true;
    }

    bool AudioManager::ValidateBgmState(const BgmTransportState& state) const
    {
        if (!state.IsValid()) return false;
        const auto track = _config.GetBgmConfigs().find(state.track_name);
        if (state.playback_status == BgmPlaybackStatus::Stopped) return true;
        if (track == _config.GetBgmConfigs().end()) return false;
        try
        {
            const FamiStudioPlayer player(state.track_name, track->second.famiStudio);
            return !state.fami_studio_sample || *state.fami_studio_sample < player.EndSample();
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    bool AudioManager::RestoreBgmState(const BgmTransportState& state)
    {
        if (!state.IsValid()) return false;
        const auto track = _config.GetBgmConfigs().find(state.track_name);
        if (state.playback_status == BgmPlaybackStatus::Stopped)
        {
            StopBgm();
            return true;
        }
        if (track == _config.GetBgmConfigs().end()) return false;
        try
        {
            auto next = std::make_unique<FamiStudioPlayer>(state.track_name, track->second.famiStudio);
            std::int64_t sample = 0;
            if (state.fami_studio_sample)
            {
                sample = *state.fami_studio_sample;
                if (sample >= next->EndSample()) return false;
            }
            else
            {
                // Legacy WAV stems were saved independently. Use the lowest-numbered voice as the playhead.
                const auto voice = std::ranges::min_element(state.voices, {}, &BgmVoiceTransportState::voice);
                sample = next->NormalizePosition(voice->position_milliseconds * nes::sampleRate / 1000);
            }
            next->Seek(sample);
            next->fadeRemaining = state.fade_frames_remaining;
            next->fadeTotal = state.fami_studio_sample ?
                state.fami_studio_fade_total : state.fade_frames_remaining;
            next->paused = state.playback_status == BgmPlaybackStatus::Paused;
            next->pausedSample = sample;
            if (!next->Initialize() || (!next->paused &&
                !next->Start(next->Gain(famiStudioGain_()), famiStudioMutedVoices_(), seOwnedVoices_())))
                return false;
            _famiStudioPlayer = std::move(next);
            return true;
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    bool AudioManager::CaptureSeState(SeTransportState& state) const
    {
        return _seManager.CaptureState(state);
    }

    bool AudioManager::ValidateSeState(const SeTransportState& state) const
    {
        return _seManager.ValidateState(state);
    }

    bool AudioManager::RestoreSeState(const SeTransportState& state)
    {
        return _seManager.RestoreState(state);
    }

    void AudioManager::SetEnabled(bool enabled)
    {
        _enabled = enabled;
        _mixer.SetEnabled(enabled);
    }

    void AudioManager::ApplyConfig(const config::SoundConfig& cfg)
    {
        SetMasterVolume(cfg.master);
        SetBgmVolume(cfg.bgm);
        SetSeVolume(cfg.se);
        SetEnabled(cfg.enabled);
        traceEvent_("volume");
    }

    void AudioManager::Update()
    {
        _seManager.Update();
        if (_famiStudioPlayer && !_famiStudioPlayer->paused)
        {
            auto& player = *_famiStudioPlayer;
            if (player.fadeTotal > 0)
            {
                if (--player.fadeRemaining == 0)
                {
                    StopBgm();
                    return;
                }
            }
            int pending = -1;
            const bool queued = player.Queue(player.Gain(famiStudioGain_()), famiStudioMutedVoices_(),
                seOwnedVoices_(), _playbackTrace ? &pending : nullptr);
            if (_playbackTrace) traceEvent_(queued ? "refill" : "queue_error", player.trackName, pending);
            if (!queued)
            {
                utils::debug_log(L"FamiStudio BGM: PCM queue failed");
                _famiStudioPlayer.reset();
            }
        }
    }

    void AudioManager::Release()
    {
        _famiStudioPlayer.reset();
        _config = {};
        _seManager.Release();
        _previousBank.reset();
        _mutedChannels.clear();
        traceEvent_("release");
    }

    double AudioManager::famiStudioGain_() const
    {
        if (!_enabled)
            return 0.0;
        constexpr double max = config::SystemConfig::kAudioMaxVolume;
        return (_mixer.GetMasterVolume() / max) * (_mixer.GetBgmVolume() / max);
    }

    std::array<bool, kApuVoiceCount> AudioManager::famiStudioMutedVoices_() const
    {
        std::array<bool, kApuVoiceCount> muted{};
        for (std::size_t i = 0; i < muted.size(); ++i)
        {
            muted[i] = _mutedChannels.contains({SoundChip::APU, static_cast<int>(i)});
        }
        return muted;
    }

    std::array<bool, kApuVoiceCount> AudioManager::seOwnedVoices_() const
    {
        std::array<bool, kApuVoiceCount> owned{};
        for (std::size_t i = 0; i < owned.size(); ++i)
            owned[i] = _seManager.IsVoiceOwnedBySe(static_cast<ApuVoice>(i));
        return owned;
    }

    int AudioManager::toDxVolume_(int uiVolume)
    {
        uiVolume = std::clamp(uiVolume, 0, 100);
        return (uiVolume * config::SystemConfig::kAudioMaxVolume + 50) / 100;     // Convert 0-100 to 0-255 range (50 is for rounding)
    }
}
