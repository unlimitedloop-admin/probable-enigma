//==============================================================================
// 
//  Project: mm2hack
//  AudioManager.h
// 
//  A class that manages the execution control of all sound sources.
// 
//==============================================================================
#pragma once

#include <array>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "ApuVoice.h"
#include "AudioConfigLoader.h"
#include "AudioMixer.h"
#include "BgmTransportState.h"
#include "config/SoundConfig.h"
#include "SeManager.h"
#include "SeTransportState.h"
#include "SoundChannel.h"

namespace mm2hack::apps::systems::audio
{
    // AudioManager is the main class that manages BGM and SE playback
    class AudioManager
    {
    public:
        AudioManager();
        ~AudioManager();

        // Initialize audio system with configuration file
        bool Initialize(const std::wstring& configPath);
        // Initialize audio system with configuration file (wstring_view overload)
        bool Initialize(const std::wstring_view configPath);
        bool BeginPreviewBank(AudioConfigLoader config);
        void EndPreviewBank();
        void CopyBgmWaveform(std::span<float> samples) const;
        // PCM samples awaiting playback. Negative if unavailable.
        int GetBgmBufferedSamples() const;
        bool EnablePlaybackTrace();
        bool CopySeWaveform(const std::wstring& name, std::span<float> samples) const;

        // ==== Controlling BGM ====
        // Play the background music by name
        void PlayBgm(const std::wstring& name);
        // Stop the background music
        void StopBgm();
        bool IsFamiStudioBgmActive() const { return _famiStudioPlayer != nullptr; }
        // Fade out the background music over a specified number of frames
        void FadeOutBgm(int frames);
        // Set the BGM volume (0-100)
        void SetBgmVolume(int volume);

        // ==== Controlling SE ====
        // Play the sound effect by name
        void PlaySe(const std::wstring& name);
        // Stop the sound effect by name
        void StopSe(const std::wstring& name);
        // Set the SE volume (0-100)
        void SetSeVolume(int volume);

        // Master volume leveling
        void SetMasterVolume(int volume);
        // Mute for channels
        void MuteChannel(SoundChip chip, int index, bool mute);

        // Output current BGM master volume to debug log
        void OutputBGMMasterVolume();

        // Pause or resume the game audio transport.
        void Pause();
        void Resume();
        int PlayPausedFrame(double deltaSeconds);
        bool UpdateFrameOutput();
        // Pause SE playback only (BGM keeps playing) -- e.g. across a page-scroll
        // transition, so a continuous SE (the charge loop) doesn't keep advancing
        // while gameplay itself is frozen.
        void PauseSe();
        // Resume SE playback only (counterpart to PauseSe()).
        void ResumeSe();
        // Capture, validate, and restore logical BGM transport state.
        bool CaptureBgmState(BgmTransportState& state) const;
        bool ValidateBgmState(const BgmTransportState& state) const;
        bool RestoreBgmState(const BgmTransportState& state);
        // Capture, validate, and restore configured continuous SE instances.
        bool CaptureSeState(SeTransportState& state) const;
        bool ValidateSeState(const SeTransportState& state) const;
        bool RestoreSeState(const SeTransportState& state, bool preserveSePause);

        // Enable / disable all sounds
        void SetEnabled(bool enabled);
        bool IsEnabled() const { return _enabled; }

        // Load configuration from file
        void ApplyConfig(const config::SoundConfig& cfg);

        // Every updates
        void Update();
        // Release all resources, stop all sounds
        void Release();

        // Callbacks for sound events (e.g., when BGM starts/stops)
        std::function<void(const std::wstring&)> OnBgmStarted;
        std::function<void(const std::wstring&)> OnBgmStopped;
        std::function<void(const std::wstring&)> OnSeStarted;
        std::function<void(const std::wstring&)> OnSeStopped;

    private:
        struct FamiStudioPlayer;
        struct PreviewBank;
        struct PlaybackTrace;
        struct FrameOutput;
        void resumeTransport_();
        void traceEvent_(std::string_view event, const std::wstring& id = {}, int pending = -1);
        double famiStudioGain_() const;
        std::array<bool, kApuVoiceCount> famiStudioMutedVoices_() const;
        std::array<bool, kApuVoiceCount> seOwnedVoices_() const;
        int toDxVolume_(int uiVolume);  // Convert volume from 0-100 range to 0-255 range used by the audio system

    private:
        const std::wstring kClassName{ L"AudioManager" };

        // ==== Sound engine components ====
        SeManager _seManager;                               // SE manager
        AudioMixer _mixer;                                  // Audio mixer
        AudioConfigLoader _config;                          // Audio configuration loader
        std::unique_ptr<PreviewBank> _previousBank;
        std::unique_ptr<FamiStudioPlayer> _famiStudioPlayer;
        std::unique_ptr<PlaybackTrace> _playbackTrace;
        std::unique_ptr<FrameOutput> _frameOutput;
        double _frameSampleRemainder = 0.0;
        bool _gamePaused = false;
        bool _resumePending = false;
        std::set<std::pair<SoundChip, int>> _mutedChannels; // Set of muted channels (chip, index)
        std::array<bool, kApuVoiceCount> _mutedBySettings{};

        bool _enabled = true;
    };
}
