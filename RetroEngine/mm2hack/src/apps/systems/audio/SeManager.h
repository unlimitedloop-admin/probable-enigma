//==============================================================================
// 
//  Project: mm2hack
//  SeManager.h
// 
//  Contains the sound effect (SE) manager for audio playback.
// 
//==============================================================================
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "ApuVoice.h"
#include "ApuVoiceArbiter.h"
#include "ChannelManager.h"
#include "config/SystemConfig.h"
#include "ISoundChannel.h"
#include "SePriority.h"
#include "SeRestorePolicy.h"
#include "SeTransportState.h"

namespace mm2hack::apps::systems::audio
{

    // Sound Effect (SE) Manager
    class SeManager
    {
    public:
        using SoundChannelFactory = std::function<std::unique_ptr<ISoundChannel>()>;

        SeManager();
        explicit SeManager(SoundChannelFactory channelFactory);
        ~SeManager() = default;

        // Load SE data from file
        bool LoadSe(
            const std::wstring& name,
            const std::vector<int>& volume,
            const std::vector<ApuVoice>& voices,
            const std::vector<SePriority> priority,
            std::vector<std::vector<std::int16_t>> pcm,
            int sampleRate,
            SeRestorePolicy restorePolicy = SeRestorePolicy::Transient,
            std::int64_t loopStartSample = -1,
            SePageScrollPolicy pageScrollPolicy = SePageScrollPolicy::Finish
        );
        // Play SE (search for an available channel, if none found, stop the oldest one and use it)
        void PlaySe(const std::wstring& name, int volume = -1);
        // Stop all channels currently playing the named SE.
        void StopSe(const std::wstring& name);
        // Stop all SE
        void StopAll();
        // Release playback resources and registered SE definitions.
        void Release();
        void SwapBank(SeManager& other);
        // Stop selected effects and let the others finish their current pass.
        void ApplyPageScrollPolicy();
        // Pause all SE
        void Pause();
        // Resume all SE
        void Resume();
        void BeginFramePause();
        void EndFramePause();

        struct FrameSample
        {
            int pcm = 0;
            unsigned voiceMask = 0;
        };
        void MixPausedFrame(std::span<FrameSample> samples, int outputRate);
        // Update (check for SE end + restore BGM channel)
        void Update();
        // Volume control
        void SetMasterVolume(int volume);
        void SetMutedVoices(const std::array<bool, kApuVoiceCount>& muted);

        // Capture, validate, and restore backend-independent continuous SE transport.
        bool CaptureState(SeTransportState& state) const;
        bool ValidateState(const SeTransportState& state) const;
        bool RestoreState(const SeTransportState& state);

        // Get the highest priority among currently playing SE
        SePriority GetCurrentMaxPriority() const;

        // Check if an SE currently owns a logical APU voice.
        bool IsVoiceOwnedBySe(ApuVoice voice) const;
        bool CopyWaveform(const std::wstring& name, std::span<float> samples) const;


    private:
        // SE data structure
        struct SeData
        {
            std::vector<int> volumes;               // SE volumes
            std::vector<ApuVoice> voices;           // Logical APU voices occupied by the SE stems
            std::vector<SePriority> priority;       // SE priorities
            SeRestorePolicy restorePolicy = SeRestorePolicy::Transient;
            std::vector<std::vector<std::int16_t>> pcm;
            int sampleRate = 0;
            std::int64_t loopStartSample = -1;
            SePageScrollPolicy pageScrollPolicy = SePageScrollPolicy::Finish;
        };

        void applyVoiceVolume_(ApuVoice voice);
        void stopPlaybackForOwners_(const std::vector<std::wstring>& owners);

    private:
        const std::wstring kClassName{ L"SeManager" };

        const int MAX_VOLUME = config::SystemConfig::kAudioMaxVolume;

        int _masterVolume = MAX_VOLUME;
        SoundChannelFactory _channelFactory;
        ChannelManager _seChannels;                                 // SE channels manager
        ApuVoiceArbiter _voiceArbiter;                              // Exclusive logical APU voice ownership
        std::unordered_map<std::wstring, SeData> _seData;           // Name -> SE data
        std::unordered_map<int, std::wstring> _channelToSeName;     // Channel index -> SE name mapping
        std::array<int, kApuVoiceCount> _logicalVolumes{};          // Per-voice volume before SE master volume
        std::array<bool, kApuVoiceCount> _mutedVoices{};
        std::array<bool, kApuVoiceCount> _looping{}; // Per playback, independent of the bank definition
        std::array<bool, kApuVoiceCount> _pausedVoices{};           // Per-voice logical pause state
        std::array<double, kApuVoiceCount> _framePositions{};
        bool _framePaused = false;

    };
}
