#include "pch.h"

#include "AudioManager.h"

#include <array>
#include <cmath>
#include <exception>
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
        explicit FamiStudioPlayer(nes::Song source)
            : song(std::move(source)), mix(song)
        {
        }

        ~FamiStudioPlayer()
        {
            if (handle >= 0)
                DxLib::DeleteSoftSoundPlayer(handle);
        }

        bool Start(double gain, const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned)
        {
            handle = DxLib::MakeSoftSoundPlayerCustom(1, 16, nes::sampleRate);
            return handle >= 0 && Queue(gain, muted, owned) && DxLib::StartSoftSoundPlayer(handle) == 0;
        }

        bool Queue(double gain, const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned)
        {
            constexpr int targetSamples = nes::sampleRate * 80 / 1000;
            int buffered = 0;
            const int queued = DxLib::GetStockDataLengthSoftSoundPlayer(handle, &buffered);
            if (queued < 0) return false;
            const int needed = targetSamples - (queued + buffered);
            if (needed <= 0) return true;

            std::array<std::int16_t, targetSamples> pcm{};
            for (int i = 0; i < needed; ++i)
                pcm[i] = static_cast<std::int16_t>(std::lround(mix.nextSample(muted, owned) * gain));
            return DxLib::AddDirectDataSoftSoundPlayer(handle, pcm.data(), needed) == 0;
        }

        nes::Song song;
        nes::ApuMix mix;
        int handle = -1;
        bool paused = false;
        int fadeTotal = 0;
        int fadeRemaining = 0;
    };

    AudioManager::AudioManager()
        : _bgmChannels(static_cast<int>(kApuVoiceCount)),
        _bgmManager(_bgmChannels), _seManager(),
        _mixer(_bgmManager, _seManager)
    {
        // Link BGM manager with SE manager.
        _bgmManager.SetSeManager(&_seManager);
        _seManager.SetBgmManager(&_bgmManager);
    }

    AudioManager::~AudioManager() = default;

    bool AudioManager::Initialize(const std::wstring& configPath)
    {
        AudioConfigLoader config;
        if (!config.LoadFromFile(configPath) ||
            !AudioInitializer::InitializeAudio(config, _bgmManager, _seManager))
            return false;
        _famiStudioPlayer.reset();
        _config = std::move(config);
        return true;
    }

    bool AudioManager::Initialize(const std::wstring_view configPath)
    {
        return Initialize(std::wstring(configPath));
    }

    void AudioManager::PlayBgm(const std::wstring& name)
    {
        const auto& tracks = _config.GetBgmConfigs();
        if (const auto it = tracks.find(name); it != tracks.end() && it->second.famiStudio)
        {
            const auto& source = *it->second.famiStudio;
            try
            {
                auto song = nes::load(source.file, source.song);
                if (song.loop < 0)
                    throw std::runtime_error("FamiStudio BGM requires a loop point");
                if (std::ranges::none_of(song.channels, [](const auto& channel) {
                    return !channel.instances.empty();
                }))
                    throw std::runtime_error("Song has no NES APU pattern instances");
                auto next = std::make_unique<FamiStudioPlayer>(std::move(song));
                if (!next->Start(famiStudioGain_(), famiStudioMutedVoices_(), seOwnedVoices_()))
                    throw std::runtime_error("Could not start the PCM stream");
                _bgmManager.Stop();
                _famiStudioPlayer = std::move(next);
            }
            catch (const std::exception& e)
            {
                const auto reason = utils::utf8_to_wstring(e.what());
                utils::debug_log(L"FamiStudio BGM {} failed: {}", name, reason);
            }
            return;
        }
        if (_bgmManager.Play(name))
            _famiStudioPlayer.reset();
    }

    void AudioManager::StopBgm()
    {
        _famiStudioPlayer.reset();
        _bgmManager.Stop();
    }

    void AudioManager::FadeOutBgm(int frames)
    {
        if (_famiStudioPlayer)
        {
            if (frames <= 0)
                StopBgm();
            else
                _famiStudioPlayer->fadeTotal = _famiStudioPlayer->fadeRemaining = frames;
            return;
        }
        _bgmManager.FadeOut(frames);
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
        for (int i = 0; i < _bgmChannels.GetChannelCount(); ++i)
        {
            int vol = _bgmChannels.GetVolume(i);
            utils::debug_log(L"[AudioManager] BGM Channel {} Master Volume: {}", i, vol);
        }
    }

    void AudioManager::MuteChannel(SoundChip chip, int index, bool mute)
    {
        auto key = std::make_pair(chip, index);
        if (mute) _mutedChannels.insert(key);
        else _mutedChannels.erase(key);

        // Only the 2A03's own five voices are backed by real BGM channels today;
        // expansion chips (VRC6/MMC5/N163) are recorded above but have nothing to mute yet.
        if (chip == SoundChip::APU && index >= 0 && index < static_cast<int>(kApuVoiceCount))
        {
            _bgmManager.SetVoiceMuted(static_cast<ApuVoice>(index), mute);
        }
    }

    void AudioManager::Pause()
    {
        if (_famiStudioPlayer && !_famiStudioPlayer->paused &&
            DxLib::StopSoftSoundPlayer(_famiStudioPlayer->handle) == 0)
            _famiStudioPlayer->paused = true;
        _bgmManager.Pause();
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
        if (_famiStudioPlayer && _famiStudioPlayer->paused &&
            DxLib::StartSoftSoundPlayer(_famiStudioPlayer->handle) == 0)
            _famiStudioPlayer->paused = false;
        _bgmManager.Resume();
        _seManager.Resume();
    }

    bool AudioManager::CaptureBgmState(BgmTransportState& state) const
    {
        return !_famiStudioPlayer && _bgmManager.CaptureState(state);
    }

    bool AudioManager::ValidateBgmState(const BgmTransportState& state) const
    {
        return _bgmManager.ValidateState(state);
    }

    bool AudioManager::RestoreBgmState(const BgmTransportState& state)
    {
        if (!_bgmManager.RestoreState(state)) return false;
        _famiStudioPlayer.reset();
        return true;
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
    }

    void AudioManager::Update()
    {
        _seManager.Update();
        _bgmManager.Update();
        if (_famiStudioPlayer && !_famiStudioPlayer->paused)
        {
            auto& player = *_famiStudioPlayer;
            double gain = famiStudioGain_();
            if (player.fadeTotal > 0)
            {
                if (--player.fadeRemaining == 0)
                {
                    _famiStudioPlayer.reset();
                    return;
                }
                gain *= static_cast<double>(player.fadeRemaining) / player.fadeTotal;
            }
            if (!player.Queue(gain, famiStudioMutedVoices_(), seOwnedVoices_()))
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
        _bgmManager.Release();
        _seManager.Release();
        _mutedChannels.clear();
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
