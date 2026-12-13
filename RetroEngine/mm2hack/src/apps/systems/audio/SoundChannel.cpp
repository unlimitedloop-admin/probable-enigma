#include "pch.h"

#include "SoundChannel.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

namespace mm2hack::apps::systems::audio
{
    SoundChannel::SoundChannel() = default;

    SoundChannel::~SoundChannel()
    {
        if (_handle != -1)
        {
            DxLib::DeleteSoundMem(_handle);
            _handle = -1;
        }
    }

    bool SoundChannel::LoadPcm(std::span<const std::int16_t> samples, int sampleRate)
    {
        if (samples.empty()) return false;
        const int buffer = DxLib::MakeSoftSoundCustom(1, 16, sampleRate, samples.size());
        if (buffer < 0) return false;
        void* destination = DxLib::GetSoftSoundDataImage(buffer);
        int next = -1;
        if (destination)
        {
            std::memcpy(destination, samples.data(), samples.size_bytes());
            next = DxLib::LoadSoundMemFromSoftSound(buffer, 1);
        }
        DxLib::DeleteSoftSound(buffer);
        if (next < 0) return false;
        if (_handle >= 0) DxLib::DeleteSoundMem(_handle);
        _handle = next;
        _pausedPositionSamples = 0;
        _sampleRate = sampleRate;
        _wasPaused = false;
        return true;
    }

    bool SoundChannel::SetLoopStartSample(std::int64_t position)
    {
        return _handle >= 0 && DxLib::SetLoopSamplePosSoundMem(position, _handle) == 0;
    }

    void SoundChannel::Play(bool loop)
    {
        if (_handle != -1)
        {
            _wasPaused = false;
            DxLib::PlaySoundMem(_handle, loop ? DX_PLAYTYPE_LOOP : DX_PLAYTYPE_BACK);
            //utils::debug_log(L"[SoundChannel] Play: handle={}, loop={}", _handle, loop);
        }
    }

    void SoundChannel::Stop()
    {
        if (_handle != -1)
        {
            DxLib::StopSoundMem(_handle);
        }
        _pausedPositionSamples = 0;
        _wasPaused = false;
    }

    void SoundChannel::Pause()
    {
        if (_wasPaused) return; // Repeated pause must preserve resumable transport.
        if (_handle != -1)
        {
            if (DxLib::CheckSoundMem(_handle) == 1)
            {
                PreparePausedSamples(GetPositionSamples(_sampleRate), _sampleRate);
            }
            else
            {
                _wasPaused = false;
            }
        }
    }

    void SoundChannel::PreparePaused(std::int64_t position)
    {
        PreparePausedSamples(position * _sampleRate / 1000, _sampleRate);
    }

    void SoundChannel::PreparePausedSamples(std::int64_t position, int)
    {
        if (_handle == -1 || position < 0) return;
        DxLib::StopSoundMem(_handle);
        _pausedPositionSamples = position;
        DxLib::SetSoundCurrentPosition(position * sizeof(std::int16_t), _handle);
        _wasPaused = true;
    }

    void SoundChannel::Resume(bool loop)
    {
        if (_handle != -1 && _wasPaused)
        {
            DxLib::SetSoundCurrentPosition(_pausedPositionSamples * sizeof(std::int16_t), _handle);
            DxLib::PlaySoundMem(_handle, loop ? DX_PLAYTYPE_LOOP : DX_PLAYTYPE_BACK, FALSE);
            _wasPaused = false;
        }
    }

    void SoundChannel::SetVolume(int volume)
    {
        _volume = std::clamp(volume, 0, MAX_VOLUME);
        if (_handle != -1)
        {
            auto i = DxLib::ChangeVolumeSoundMem(_volume, _handle);
        }
        //utils::debug_log(L"[SoundChannel] SetVolume: vol={}, handle={}", volume, _handle);
    }

    int SoundChannel::GetVolume() const
    {
        return _volume;
    }

    bool SoundChannel::IsPlaying() const
    {
        return (_handle != -1 && DxLib::CheckSoundMem(_handle) == 1);
    }

    std::int64_t SoundChannel::GetPositionMilliseconds() const
    {
        if (_handle == -1) return 0;
        return _wasPaused ? _pausedPositionSamples * 1000 / _sampleRate : DxLib::GetSoundCurrentTime(_handle);
    }

    void SoundChannel::SetPositionMilliseconds(std::int64_t position)
    {
        if (_handle != -1 && position >= 0)
        {
            _pausedPositionSamples = position * _sampleRate / 1000;
            DxLib::SetSoundCurrentTime(position, _handle);
        }
    }

    std::int64_t SoundChannel::GetPositionSamples(int) const
    {
        if (_handle == -1) return 0;
        if (_wasPaused) return _pausedPositionSamples;
        const auto bytes = DxLib::GetSoundCurrentPosition(_handle);
        return bytes >= 0 ? bytes / static_cast<int>(sizeof(std::int16_t)) :
            std::max<std::int64_t>(0, DxLib::GetSoundCurrentTime(_handle)) * _sampleRate / 1000;
    }

    void SoundChannel::StartFade(int targetVolume, int durationFrames)
    {
        _fade_target = std::clamp(targetVolume, 0, MAX_VOLUME);
        _fade_frames_remaining = std::max(1, durationFrames);
        int diff = _fade_target - _volume;
        _fade_step = diff / _fade_frames_remaining;
    }

    void SoundChannel::Update()
    {
        if (_fade_frames_remaining > 0)
        {
            _volume += _fade_step;
            _fade_frames_remaining--;
            SetVolume(_volume);
            if (_fade_frames_remaining == 0)
            {
                SetVolume(_fade_target);
            }
        }
    }

    void SoundChannel::SetChipInfo(SoundChip chip, int index)
    {
        _chip = chip;
        _chipIndex = index;
    }

    ChannelInfo SoundChannel::GetChipInfo() const
    {
        return { _chip, _chipIndex };
    }
}
