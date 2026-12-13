//==============================================================================
// 
//  Project: mm2hack
//  ISoundChannel.h
// 
//  Multi-channel sound interface for audio playback in applications.
// 
//==============================================================================
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace mm2hack::apps::systems::audio
{
    // Interface for sound channel management
    class ISoundChannel
    {
    public:
        virtual ~ISoundChannel() = default;

        // Load a sound file
        virtual bool LoadPcm(std::span<const std::int16_t>, int) { return false; }
        virtual bool SetLoopStartSample(std::int64_t) { return false; }
        // Play the sound
        virtual void Play(bool loop = false) = 0;
        // Stop the sound
        virtual void Stop() = 0;
        // Pause the sound
        virtual void Pause() = 0;
        // Prepare resumable transport without ever starting playback.
        virtual void PreparePaused(std::int64_t position) = 0;
        // Resume the sound
        virtual void Resume(bool loop) = 0;
        // Set volume (0-255)
        virtual void SetVolume(int volume) = 0;
        // Get current volume
        virtual int GetVolume() const = 0;
        // Check if the sound is playing
        virtual bool IsPlaying() const = 0;
        // Get and set the logical playback position in milliseconds.
        virtual std::int64_t GetPositionMilliseconds() const = 0;
        virtual void SetPositionMilliseconds(std::int64_t position) = 0;
        virtual std::int64_t GetPositionSamples(int sampleRate) const
        {
            return GetPositionMilliseconds() * sampleRate / 1000;
        }
        virtual void PreparePausedSamples(std::int64_t position, int sampleRate)
        {
            PreparePaused(position * 1000 / sampleRate);
        }
        // Start fade (change to targetVolume over durationFrames)
        virtual void StartFade(int targetVolume, int durationFrames) = 0;
        // Update every frame (for fade processing, etc.)
        virtual void Update() = 0;
        // Get the handle of the sound channel (for external use)
        virtual int GetNativeHandle() const = 0;
    };
}
