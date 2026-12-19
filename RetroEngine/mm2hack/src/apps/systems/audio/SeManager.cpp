#include "pch.h"

#include "SeManager.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ApuVoice.h"
#include "ApuVoiceArbiter.h"
#include "ChannelManager.h"
#include "ISoundChannel.h"
#include "SePriority.h"
#include "SeRestorePolicy.h"
#include "SeTransportState.h"
#include "SoundChannel.h"

namespace mm2hack::apps::systems::audio
{
    SeManager::SeManager()
        : SeManager([]() { return std::make_unique<SoundChannel>(); })
    {
    }

    SeManager::SeManager(SoundChannelFactory channelFactory)
        : _channelFactory(std::move(channelFactory)), _seChannels(0)
    {
        if (!_channelFactory) return;
        for (std::size_t index = 0; index < kApuVoiceCount; ++index)
        {
            std::unique_ptr<ISoundChannel> channel = _channelFactory();
            if (!channel)
            {
                channel = std::make_unique<SoundChannel>();
            }
            _seChannels.AddChannel(std::move(channel));
        }
    }

    bool SeManager::LoadSe(
        const std::wstring& name,
        const std::vector<int>& volume,
        const std::vector<ApuVoice>& voices,
        const std::vector<SePriority> priority,
        std::vector<std::vector<std::int16_t>> pcm,
        int sampleRate,
        SeRestorePolicy restorePolicy,
        std::int64_t loopStartSample,
        SePageScrollPolicy pageScrollPolicy
        )
    {
        const auto channelCount = pcm.size();
        if (name.empty() || channelCount == 0 || channelCount != voices.size() ||
            (!priority.empty() && channelCount != priority.size()) ||
            sampleRate <= 0 || loopStartSample < -1 ||
            std::ranges::any_of(pcm, [loopStartSample](const auto& samples) {
                return samples.empty() || (loopStartSample >= 0 &&
                    static_cast<std::uint64_t>(loopStartSample) >= samples.size());
            }))
        {
            return false;
        }

        std::array<bool, kApuVoiceCount> occupied{};
        for (const ApuVoice voice : voices)
        {
            const std::size_t index = ToIndex(voice);
            if (index >= occupied.size() || occupied[index])
            {
                return false;
            }
            occupied[index] = true;
        }

        std::vector<SePriority> priorities = priority;
        if (priorities.empty())
        {
            priorities.assign(channelCount, SePriority::Normal);
        }
        if (restorePolicy == SeRestorePolicy::Continuous &&
            loopStartSample < 0)
        {
            return false;
        }
        _seData[name] = {
            volume,
            voices,
            std::move(priorities),
            restorePolicy,
            std::move(pcm),
            sampleRate,
            loopStartSample,
            pageScrollPolicy
        };
        return true;
    }

    void SeManager::StopSe(const std::wstring& name)
    {
        stopPlaybackForOwners_({ name });
        _voiceArbiter.Release(name);
    }

    void SeManager::PlaySe(const std::wstring& name, int overrideVolume)
    {
        auto it = _seData.find(name);
        if (it == _seData.end()) return;
        const auto& se = it->second;

        std::vector<ApuVoiceClaim> claims;
        claims.reserve(se.voices.size());
        for (std::size_t index = 0; index < se.voices.size(); ++index)
        {
            claims.push_back({ se.voices[index], se.priority[index] });
        }

        // Commit ownership only after every new playback channel is ready.
        ApuVoiceArbiter nextArbiter = _voiceArbiter;
        const ApuVoiceAcquisition acquisition = nextArbiter.Acquire(name, claims);
        if (!acquisition.accepted) return;

        std::vector<std::unique_ptr<ISoundChannel>> preparedChannels;
        preparedChannels.reserve(se.voices.size());
        for (std::size_t i = 0; i < se.voices.size(); ++i)
        {
            auto channel = _channelFactory ? _channelFactory() : nullptr;
            if (!channel) channel = std::make_unique<SoundChannel>();
            const bool loaded = channel->LoadPcm(se.pcm[i], se.sampleRate);
            if (!loaded || (se.loopStartSample >= 0 &&
                !channel->SetLoopStartSample(se.loopStartSample))) return;
            preparedChannels.push_back(std::move(channel));
        }

        _seChannels.EnsureChannelCount(static_cast<int>(kApuVoiceCount));
        _voiceArbiter = std::move(nextArbiter);
        stopPlaybackForOwners_(acquisition.displacedOwners);

        for (std::size_t i = 0; i < se.voices.size(); ++i)
        {
            const int chIndex = static_cast<int>(ToIndex(se.voices[i]));
            _seChannels.ReplaceChannel(chIndex, std::move(preparedChannels[i]));
            int baseVol = (i < se.volumes.size()) ? se.volumes[i] : MAX_VOLUME;
            _logicalVolumes[static_cast<std::size_t>(chIndex)] =
                overrideVolume >= 0 ? std::clamp(overrideVolume, 0, MAX_VOLUME) : baseVol;
            _pausedVoices[static_cast<std::size_t>(chIndex)] = false;
            _looping[chIndex] = se.loopStartSample >= 0;
            applyVoiceVolume_(se.voices[i]);
            if (_framePaused)
                _framePositions[chIndex] = 0;
            else
            {
                _seChannels.SetPositionMilliseconds(chIndex, 0);
                _seChannels.Play(chIndex, _looping[chIndex]);
            }

            _channelToSeName[chIndex] = name;
        }
    }

    void SeManager::StopAll()
    {
        _seChannels.StopAll();
        _channelToSeName.clear();
        _voiceArbiter.Clear();
        _logicalVolumes.fill(0);
        _pausedVoices.fill(false);
        _looping.fill(false);
        _framePositions.fill(0);
    }

    void SeManager::Release()
    {
        StopAll();
        _seChannels.Clear();
        _seData.clear();
    }

    void SeManager::SwapBank(SeManager& other)
    {
        StopAll();
        _seChannels.Clear();
        other.StopAll();
        other._seChannels.Clear();
        _seData.swap(other._seData);
    }

    void SeManager::ApplyPageScrollPolicy()
    {
        std::vector<std::wstring> stop;
        for (const auto& [index, name] : _channelToSeName)
        {
            if (_seData.at(name).pageScrollPolicy == SePageScrollPolicy::Stop)
            {
                if (std::ranges::find(stop, name) == stop.end()) stop.push_back(name);
                continue;
            }
            if (!_looping[index]) continue;
            _looping[index] = false;
            if (_framePaused || _pausedVoices[index]) continue;

            // DxLib chooses the loop mode at playback start. Switch at the
            // current sample without releasing the voice or resetting its volume.
            _seChannels.Pause(index);
            _seChannels.Resume(index, false);
        }
        // StopSe removes every stem of the effect from _channelToSeName.
        for (const auto& name : stop) StopSe(name);
    }

    void SeManager::Pause()
    {
        for (const auto& [channel_index, name] : _channelToSeName)
        {
            const auto index = static_cast<std::size_t>(channel_index);
            if (!_pausedVoices[index] && (_framePaused || _seChannels.IsPlaying(channel_index)))
            {
                if (_framePaused)
                {
                    const int rate = _seData.at(name).sampleRate;
                    _seChannels.PreparePausedSamples(channel_index,
                        static_cast<std::int64_t>(_framePositions[index]), rate);
                }
                else
                    _seChannels.Pause(channel_index);
                _pausedVoices[index] = true;

                // The Famicom has exactly one physical line per logical voice: a
                // paused (silent) SE must give that voice back to BGM, not just go
                // quiet while still blocking it. Resume() reclaims it below before
                // unpausing, so BGM ducks back out the instant the SE is audible
                // again.
                _voiceArbiter.Release(static_cast<ApuVoice>(index), name);
            }
        }
    }

    void SeManager::Resume()
    {
        // Reclaim ownership first, one atomic Acquire() per SE name (exactly like
        // PlaySe() would) so a multi-voice SE gets all its voices back together
        // rather than one call displacing the voice(s) a previous call just
        // reacquired for the same name.
        std::unordered_set<std::wstring> reacquired;
        for (const auto& [channel_index, name] : _channelToSeName)
        {
            if (!_pausedVoices[static_cast<std::size_t>(channel_index)] ||
                !reacquired.insert(name).second)
            {
                continue;
            }

            const auto data_it = _seData.find(name);
            if (data_it == _seData.end())
            {
                continue;
            }

            const auto& se = data_it->second;
            std::vector<ApuVoiceClaim> claims;
            claims.reserve(se.voices.size());
            for (std::size_t i = 0; i < se.voices.size(); ++i)
            {
                claims.push_back({ se.voices[i], se.priority[i] });
            }
            // Nothing else could have claimed these voices while everything was
            // paused together, so this is expected to always succeed; if it
            // somehow doesn't, the channel just stays silently paused rather than
            // fighting whatever now legitimately owns the voice.
            _voiceArbiter.Acquire(name, claims);
        }

        for (const auto& [channel_index, name] : _channelToSeName)
        {
            const std::size_t index = static_cast<std::size_t>(channel_index);
            const auto* owner = _voiceArbiter.GetOwner(static_cast<ApuVoice>(index));
            if (_pausedVoices[index] && owner && owner->name == name)
            {
                if (!_framePaused)
                    _seChannels.Resume(channel_index, _looping[index]);
                _pausedVoices[index] = false;
            }
        }
    }

    void SeManager::BeginFramePause()
    {
        if (_framePaused) return;
        Update();
        for (const auto& [channel, name] : _channelToSeName)
        {
            if (!_pausedVoices[channel])
                _seChannels.Pause(channel);
            _framePositions[channel] = static_cast<double>(
                _seChannels.GetPositionSamples(channel, _seData.at(name).sampleRate));
        }
        _framePaused = true;
    }

    void SeManager::EndFramePause()
    {
        if (!_framePaused) return;
        _framePaused = false;
        for (const auto& [channel, name] : _channelToSeName)
        {
            if (_pausedVoices[channel]) continue;
            const auto& data = _seData.at(name);
            _seChannels.PreparePausedSamples(channel,
                static_cast<std::int64_t>(_framePositions[channel]), data.sampleRate);
            _seChannels.Resume(channel, _looping[channel]);
        }
    }

    void SeManager::MixPausedFrame(std::span<FrameSample> samples, int outputRate)
    {
        if (!_framePaused) return;
        auto channel = _channelToSeName.begin();
        while (channel != _channelToSeName.end())
        {
            const auto& [index, name] = *channel;
            if (_pausedVoices[index])
            {
                ++channel;
                continue;
            }
            const auto voice = static_cast<ApuVoice>(index);
            const auto& data = _seData.at(name);
            const auto stem = std::ranges::find(data.voices, voice) - data.voices.begin();
            const auto& pcm = data.pcm[stem];
            const auto end = static_cast<double>(pcm.size());
            const double advance = static_cast<double>(data.sampleRate) / outputRate;
            const int volume = _seChannels.GetVolume(index);
            auto& position = _framePositions[index];
            for (auto& sample : samples)
            {
                if (position >= end) break;
                sample.pcm += pcm[static_cast<std::size_t>(position)] * volume / MAX_VOLUME;
                sample.voiceMask |= 1u << index;
                position += advance;
                if (position >= end && _looping[index])
                {
                    const double loopStart = static_cast<double>(data.loopStartSample);
                    position = loopStart + std::fmod(position - end, end - loopStart);
                }
            }
            if (position < end)
            {
                ++channel;
                continue;
            }
            _seChannels.Stop(index);
            _voiceArbiter.Release(voice, name);
            _logicalVolumes[index] = 0;
            channel = _channelToSeName.erase(channel);
        }
    }

    void SeManager::Update()
    {
        if (_framePaused) return;
        _seChannels.Update();

        for (std::size_t index = 0; index < kApuVoiceCount; ++index)
        {
            const ApuVoice voice = static_cast<ApuVoice>(index);
            const ApuVoiceOwner* owner = _voiceArbiter.GetOwner(voice);
            if (owner != nullptr && !_pausedVoices[index] &&
                !_seChannels.IsPlaying(static_cast<int>(index)))
            {
                const std::wstring owner_name = owner->name;
                _voiceArbiter.Release(voice, owner_name);
                _channelToSeName.erase(static_cast<int>(index));
                _logicalVolumes[index] = 0;
            }
        }
    }

    void SeManager::SetMasterVolume(int volume)
    {
        _masterVolume = std::clamp(volume, 0, MAX_VOLUME);

        for (const auto& entry : _channelToSeName)
            applyVoiceVolume_(static_cast<ApuVoice>(entry.first));
    }

    void SeManager::SetMutedVoices(const std::array<bool, kApuVoiceCount>& muted)
    {
        if (_mutedVoices == muted) return;
        _mutedVoices = muted;
        SetMasterVolume(_masterVolume);
    }

    bool SeManager::CaptureState(SeTransportState& state) const
    {
        SeTransportState result{};
        result.master_volume = _masterVolume;
        std::unordered_set<std::wstring> captured_names;

        for (std::size_t voice_index = 0; voice_index < kApuVoiceCount; ++voice_index)
        {
            const auto channel = _channelToSeName.find(static_cast<int>(voice_index));
            if (channel == _channelToSeName.end()) continue;
            const auto& name = channel->second;
            if (!captured_names.emplace(name).second) continue;

            const auto data_it = _seData.find(name);
            if (data_it == _seData.end()) return false;
            const SeData& data = data_it->second;
            // A loop finishing its last pass is transient, like any one-shot.
            if (!_looping[voice_index] || data.restorePolicy != SeRestorePolicy::Continuous) continue;

            ContinuousSeTransportState instance{};
            instance.name = name;
            bool paused = false;
            bool pause_status_set = false;
            for (const ApuVoice configured_voice : data.voices)
            {
                const std::size_t index = ToIndex(configured_voice);
                const auto channel_it = _channelToSeName.find(static_cast<int>(index));
                if (channel_it == _channelToSeName.end() || channel_it->second != name)
                {
                    return false;
                }
                if (pause_status_set && paused != _pausedVoices[index]) return false;
                paused = _pausedVoices[index];
                pause_status_set = true;
                const auto position = _framePaused && !_pausedVoices[index] ?
                    static_cast<std::int64_t>(_framePositions[index] * 1000 / data.sampleRate) :
                    _seChannels.GetPositionMilliseconds(static_cast<int>(index));
                instance.voices.push_back({
                    configured_voice,
                    position,
                    _logicalVolumes[index]
                    });
            }
            instance.playback_status = paused ?
                SePlaybackStatus::Paused : SePlaybackStatus::Playing;
            result.continuous_instances.push_back(std::move(instance));
        }

        if (!ValidateState(result)) return false;
        state = std::move(result);
        return true;
    }

    bool SeManager::ValidateState(const SeTransportState& state) const
    {
        if (!state.IsValid()) return false;
        for (const auto& instance : state.continuous_instances)
        {
            const auto data_it = _seData.find(instance.name);
            if (data_it == _seData.end() ||
                data_it->second.restorePolicy != SeRestorePolicy::Continuous ||
                data_it->second.voices.size() != instance.voices.size())
            {
                return false;
            }
            const auto& data = data_it->second;
            for (std::size_t i = 0; i < data.voices.size(); ++i)
            {
                const ApuVoice configured_voice = data.voices[i];
                const auto saved_voice = std::find_if(
                    instance.voices.begin(), instance.voices.end(),
                    [configured_voice](const SeVoiceTransportState& voice_state)
                    {
                        return voice_state.voice == configured_voice;
                    });
                if (saved_voice == instance.voices.end()) return false;
                const auto sample = saved_voice->position_milliseconds * data.sampleRate / 1000;
                if (static_cast<std::uint64_t>(sample) >= data.pcm[i].size()) return false;
            }
        }
        return true;
    }

    bool SeManager::RestoreState(const SeTransportState& state)
    {
        if (!ValidateState(state)) return false;

        StopAll();
        _masterVolume = state.master_volume;
        for (const auto& instance : state.continuous_instances)
        {
            PlaySe(instance.name);
            for (const auto& voice_state : instance.voices)
            {
                const std::size_t index = ToIndex(voice_state.voice);
                const ApuVoiceOwner* owner = _voiceArbiter.GetOwner(voice_state.voice);
                if (owner == nullptr || owner->name != instance.name)
                {
                    StopAll();
                    return false;
                }
                _logicalVolumes[index] = voice_state.logical_volume;
                applyVoiceVolume_(voice_state.voice);
                if (_framePaused)
                    _framePositions[index] = static_cast<double>(voice_state.position_milliseconds) *
                        _seData.at(instance.name).sampleRate / 1000;
                if (instance.playback_status == SePlaybackStatus::Paused)
                {
                    _seChannels.PreparePaused(static_cast<int>(index), voice_state.position_milliseconds);
                    _pausedVoices[index] = true;
                    _voiceArbiter.Release(voice_state.voice, instance.name);
                }
                else if (!_framePaused)
                {
                    _seChannels.SetPositionMilliseconds(
                        static_cast<int>(index), voice_state.position_milliseconds);
                }
            }
        }
        return true;
    }

    SePriority SeManager::GetCurrentMaxPriority() const
    {
        return _voiceArbiter.GetCurrentMaxPriority();
    }

    bool SeManager::IsVoiceOwnedBySe(ApuVoice voice) const
    {
        return _voiceArbiter.IsOwned(voice);
    }

    bool SeManager::CopyWaveform(const std::wstring& name, std::span<float> samples) const
    {
        std::ranges::fill(samples, 0.0f);
        const auto effect = _seData.find(name);
        if (effect == _seData.end()) return false;

        bool playing = false;
        const auto& data = effect->second;
        for (std::size_t i = 0; i < data.voices.size(); ++i)
        {
            const auto index = static_cast<int>(ToIndex(data.voices[i]));
            const auto active = _channelToSeName.find(index);
            if (active == _channelToSeName.end() || active->second != name ||
                _pausedVoices[index] || !_seChannels.IsPlaying(index))
                continue;

            playing = true;
            const auto& pcm = data.pcm[i];
            auto position = static_cast<std::size_t>(
                std::max<std::int64_t>(0, _seChannels.GetPositionMilliseconds(index)) * data.sampleRate / 1000);
            const float volume = _seChannels.GetVolume(index) / (32768.0f * MAX_VOLUME);
            for (auto& sample : samples)
            {
                if (position >= pcm.size())
                {
                    if (!_looping[index]) break;
                    const auto start = static_cast<std::size_t>(data.loopStartSample);
                    position = start + (position - pcm.size()) % (pcm.size() - start);
                }
                sample += pcm[position++] * volume;
            }
        }
        return playing;
    }

    void SeManager::applyVoiceVolume_(ApuVoice voice)
    {
        const std::size_t index = ToIndex(voice);
        if (index >= _logicalVolumes.size()) return;
        const int adjusted_volume = _mutedVoices[index] ? 0 : (_logicalVolumes[index] * _masterVolume) / MAX_VOLUME;
        _seChannels.SetVolume(static_cast<int>(index), adjusted_volume);
    }

    void SeManager::stopPlaybackForOwners_(const std::vector<std::wstring>& owners)
    {
        std::vector<int> channels_to_release;
        for (const auto& [channel_index, owner] : _channelToSeName)
        {
            if (std::find(owners.begin(), owners.end(), owner) != owners.end())
            {
                channels_to_release.push_back(channel_index);
            }
        }

        for (const int channel_index : channels_to_release)
        {
            _seChannels.Stop(channel_index);
            _logicalVolumes[static_cast<std::size_t>(channel_index)] = 0;
            _pausedVoices[static_cast<std::size_t>(channel_index)] = false;
            _channelToSeName.erase(channel_index);
        }
    }
}
