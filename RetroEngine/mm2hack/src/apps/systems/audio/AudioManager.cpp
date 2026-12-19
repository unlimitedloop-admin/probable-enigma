#include "pch.h"

#include "AudioManager.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <exception>
#include <fstream>
#include <iomanip>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <DxLib.h>

#include "ApuVoice.h"
#include "AudioConfigLoader.h"
#include "AudioInitializer.h"
#include "BgmTransportState.h"
#include "config/SoundConfig.h"
#include "FamiStudioApuTrack.h"
#include "NesApuOscillators.h"
#include "SeManager.h"
#include "SeTransportState.h"
#include "SoundChannel.h"
#include "utils/output_debug.h"
#include "utils/string_converter.h"

namespace mm2hack::apps::systems::audio
{
    struct AudioManager::FamiStudioPlayer
    {
        FamiStudioPlayer(std::wstring name, const FamiStudioSource& source)
            : trackName(std::move(name)), song(nes::load(source.file, source.song)), mix(std::in_place, song)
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
            playbackStart = renderedSamples;
            return AppendSamples(kTargetSamples, gain, muted, owned) &&
                DxLib::StartSoftSoundPlayer(handle) == 0;
        }

        std::int64_t EndSample() const
        {
            return nes::sampleAt(song.frames());
        }

        std::int64_t NormalizePosition(std::int64_t sample) const
        {
            const auto end = EndSample();
            if (sample < end) return sample;
            const auto loopStart = nes::sampleAt(static_cast<int64_t>(song.frames()) - song.frames(song.loop));
            return loopStart + (sample - end) % (end - loopStart);
        }

        void Seek(std::int64_t sample)
        {
            const std::array<bool, kApuVoiceCount> silent{};
            while (renderedSamples < sample)
            {
                mix->nextSample(silent, silent);
                ++renderedSamples;
            }
        }

        std::int64_t PlaybackPosition() const
        {
            if (paused) return NormalizePosition(renderedSamples);
            const int pending = BufferedSamples();
            if (pending < 0) return -1;
            return NormalizePosition(std::max(playbackStart, renderedSamples - pending));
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

        bool AdvanceFade()
        {
            return fadeTotal == 0 || --fadeRemaining != 0;
        }

        void Pause()
        {
            if (paused) return;
            const auto pendingBeforeStop = BufferedSamples();
            if (DxLib::StopSoftSoundPlayer(handle) != 0) return;
            const auto pending = BufferedSamples();
            const auto unread = std::max(0, pending >= 0 ? pending : pendingBeforeStop);
            const auto position = std::max(playbackStart, renderedSamples - unread);
            while (checkpoints.size() > 1 && checkpoints[1].position <= position)
                checkpoints.pop_front();
            if (!checkpoints.empty() && checkpoints.front().position <= position)
            {
                const auto& checkpoint = checkpoints.front();
                mix.emplace(checkpoint.mix);
                for (auto sample = checkpoint.position; sample < position; ++sample)
                    mix->nextSample(checkpoint.muted, checkpoint.owned);
                renderedSamples = position;
            }
            checkpoints.clear();
            DxLib::ResetSoftSoundPlayer(handle);
            paused = true;
        }

        std::int16_t StepSample(double gain, const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned)
        {
            ++renderedSamples;
            return static_cast<std::int16_t>(std::lround(mix->nextSample(muted, owned) * gain));
        }

        void UpdateWaveform(std::span<const std::int16_t> pcm)
        {
            const auto copied = std::min(waveform.size(), pcm.size());
            std::move(waveform.begin() + copied, waveform.end(), waveform.begin());
            std::copy_n(pcm.end() - copied, copied, waveform.end() - copied);
        }

        bool Queue(double gain, const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned, int* observedPending = nullptr)
        {
            const int pending = BufferedSamples();
            if (observedPending) *observedPending = pending;
            if (pending < 0) return false;
            const int needed = kTargetSamples - pending;
            return needed <= 0 || AppendSamples(needed, gain, muted, owned);
        }

        bool AppendSamples(int count, double gain, const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned)
        {
            const auto playback = std::max(playbackStart, renderedSamples - kTargetSamples + count);
            while (checkpoints.size() > 1 && checkpoints[1].position <= playback)
                checkpoints.pop_front();
            checkpoints.push_back({renderedSamples, *mix, muted, owned});
            std::array<std::int16_t, kTargetSamples> pcm{};
            for (int i = 0; i < count; ++i)
                pcm[i] = StepSample(gain, muted, owned);
            if (DxLib::AddDirectDataSoftSoundPlayer(handle, pcm.data(), count) != 0)
                return false;
            UpdateWaveform(std::span(pcm).first(count));
            return true;
        }

        static constexpr int kTargetSamples = nes::sampleRate * 80 / 1000;
        struct Checkpoint
        {
            std::int64_t position;
            nes::ApuMix mix;
            std::array<bool, kApuVoiceCount> muted;
            std::array<bool, kApuVoiceCount> owned;
        };

        std::wstring trackName;
        nes::Song song;
        std::optional<nes::ApuMix> mix;
        std::deque<Checkpoint> checkpoints;
        std::array<std::int16_t, 480> waveform{};
        int handle = -1;
        bool paused = false;
        std::int64_t renderedSamples = 0;
        std::int64_t playbackStart = 0;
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

    struct AudioManager::FrameOutput
    {
        int handle = DxLib::MakeSoftSoundPlayerCustom(1, 16, nes::sampleRate);
        bool started = false;

        ~FrameOutput()
        {
            if (handle >= 0) DxLib::DeleteSoftSoundPlayer(handle);
        }

        bool HasPendingAudio() const
        {
            return started && DxLib::CheckSoftSoundPlayerNoneData(handle) == FALSE;
        }

        bool Play(std::span<const std::int16_t> pcm)
        {
            if (handle < 0 || DxLib::AddDirectDataSoftSoundPlayer(
                handle, pcm.data(), static_cast<int>(pcm.size())) != 0)
                return false;
            if (!started) started = DxLib::StartSoftSoundPlayer(handle) == 0;
            return started;
        }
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
        if (!_famiStudioPlayer) return -1;
        return _famiStudioPlayer->paused ? 0 : _famiStudioPlayer->BufferedSamples();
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
                next->paused = _gamePaused;
                if (!next->Initialize() || (!next->paused &&
                    !next->Start(famiStudioGain_(), famiStudioMutedVoices_(), seOwnedVoices_())))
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
            _famiStudioPlayer->mix->interrupt(seOwnedVoices_());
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
        _resumePending = false;
        _frameOutput.reset();
        if (_gamePaused) return;
        _gamePaused = true;
        _frameSampleRemainder = 0.0;
        if (_famiStudioPlayer) _famiStudioPlayer->Pause();
        _seManager.BeginFramePause();
        traceEvent_("pause");
    }

    void AudioManager::ApplySePageScrollPolicy()
    {
        _seManager.ApplyPageScrollPolicy();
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
        _resumePending = true;
        UpdateFrameOutput();
    }

    bool AudioManager::UpdateFrameOutput()
    {
        if (!_resumePending) return true;
        if (_frameOutput && _frameOutput->HasPendingAudio()) return false;
        resumeTransport_();
        return true;
    }

    void AudioManager::resumeTransport_()
    {
        _resumePending = false;
        _gamePaused = false;
        _frameOutput.reset();
        _seManager.EndFramePause();
        if (_famiStudioPlayer && _famiStudioPlayer->paused)
        {
            auto& player = *_famiStudioPlayer;
            if (player.Start(player.Gain(famiStudioGain_()), famiStudioMutedVoices_(), seOwnedVoices_()))
                player.paused = false;
        }
        traceEvent_("resume");
    }

    int AudioManager::PlayPausedFrame(double deltaSeconds)
    {
        if (!_gamePaused || _resumePending || !std::isfinite(deltaSeconds) || deltaSeconds <= 0) return 0;
        const double exact = deltaSeconds * nes::sampleRate + _frameSampleRemainder;
        if (exact > std::numeric_limits<int>::max()) return 0;
        const int count = static_cast<int>(std::floor(exact + 1e-9));
        _frameSampleRemainder = std::max(0.0, exact - count);
        if (count == 0) return 0;

        if (_famiStudioPlayer && !_famiStudioPlayer->AdvanceFade()) StopBgm();
        auto* bgm = _famiStudioPlayer.get();
        const auto muted = famiStudioMutedVoices_();
        const double gain = bgm ? bgm->Gain(famiStudioGain_()) : 0.0;
        std::vector<SeManager::FrameSample> se(count);
        _seManager.MixPausedFrame(se, nes::sampleRate);
        std::vector<std::int16_t> pcm(count);
        for (int i = 0; i < count; ++i)
        {
            std::array<bool, kApuVoiceCount> owned{};
            for (std::size_t voice = 0; voice < owned.size(); ++voice)
                owned[voice] = (se[i].voiceMask & (1u << voice)) != 0;
            const int bgmSample = bgm ? bgm->StepSample(gain, muted, owned) : 0;
            pcm[i] = static_cast<std::int16_t>(std::clamp(bgmSample + se[i].pcm, -32768, 32767));
        }
        if (bgm) bgm->UpdateWaveform(pcm);
        if (!_frameOutput) _frameOutput = std::make_unique<FrameOutput>();
        if (!_frameOutput->Play(pcm))
        {
            _frameOutput.reset();
            traceEvent_("frame_output_error", {}, count);
            return 0;
        }
        traceEvent_("frame_step", bgm ? bgm->trackName : std::wstring{}, count);
        return count;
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
            next->paused = _gamePaused || state.playback_status == BgmPlaybackStatus::Paused;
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

    bool AudioManager::RestoreSeState(const SeTransportState& state, bool preserveSePause)
    {
        if (!_seManager.RestoreState(state)) return false;
        // Older saves also marked SE as paused when only the game was paused.
        if (!preserveSePause) _seManager.Resume();
        return true;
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
        for (std::size_t index = 0; index < _mutedBySettings.size(); ++index)
            _mutedBySettings[index] = !cfg.voiceEnabled[index];
        _seManager.SetMutedVoices(_mutedBySettings);
        traceEvent_("volume");
    }

    void AudioManager::Update()
    {
        if (_gamePaused) return;
        _seManager.Update();
        if (_famiStudioPlayer && !_famiStudioPlayer->paused)
        {
            auto& player = *_famiStudioPlayer;
            if (!player.AdvanceFade())
            {
                StopBgm();
                return;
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
        _frameOutput.reset();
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
        auto muted = _mutedBySettings;
        for (std::size_t i = 0; i < muted.size(); ++i)
        {
            muted[i] = muted[i] || _mutedChannels.contains({SoundChip::APU, static_cast<int>(i)});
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
