//==============================================================================
// 
//  Project: mm2hack
//  SoundChannel.h
// 
//  Sound channel implementation for audio playback in applications.
// 
//==============================================================================
#pragma once

#include "ISoundChannel.h"

#include <cstdint>
#include <string>

#include "config/SystemConfig.h"

namespace mm2hack::apps::systems::audio
{
    enum class SoundChip { APU, VRC6, MMC5, N163 };

    struct ChannelInfo
    {
        SoundChip chip;
        int index;
    };

    // Sound channel implementation
    class SoundChannel : public ISoundChannel
    {
    public:
        SoundChannel();
        ~SoundChannel() override;

        // Load a sound file
        bool LoadPcm(std::span<const std::int16_t> samples, int sampleRate) override;
        bool SetLoopStartSample(std::int64_t position) override;
        // Play the sound
        void Play(bool loop) override;
        // Stop the sound
        void Stop() override;
        // Pause the sound
        void Pause() override;
        void PreparePaused(std::int64_t position) override;
        // Resume the sound
        void Resume(bool loop) override;
        // Set volume (0-255)
        void SetVolume(int volume) override;
        // Get current volume
        int  GetVolume() const override;
        // Check if the sound is playing
        bool IsPlaying() const override;
        // Get and set the logical playback position in milliseconds.
        std::int64_t GetPositionMilliseconds() const override;
        void SetPositionMilliseconds(std::int64_t position) override;
        std::int64_t GetPositionSamples(int sampleRate) const override;
        void PreparePausedSamples(std::int64_t position, int sampleRate) override;

        // Start fade (change to targetVolume over durationFrames)
        void StartFade(int targetVolume, int durationFrames) override;
        // Update every frame (for fade processing, etc.)
        void Update() override;

        // Set and get sound chip info
        void SetChipInfo(SoundChip chip, int index);
        ChannelInfo GetChipInfo() const;

        // Get the handle of the sound channel (for external use)
        int GetNativeHandle() const override { return _handle; }

    private:
        const std::wstring kClassName{ L"SoundChannel" };

        const int MAX_VOLUME = config::SystemConfig::kAudioMaxVolume;

        int _handle = -1;
        int _volume = MAX_VOLUME;
        std::int64_t _pausedPositionSamples = 0;
        int _sampleRate = 0;
        bool _wasPaused = false;

        // Additional fade control variables
        int _fade_target = MAX_VOLUME;
        int _fade_step = 0;
        int _fade_frames_remaining = 0;

        SoundChip _chip = SoundChip::APU;
        int _chipIndex = 0;
    };
}
