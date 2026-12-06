//==============================================================================
// 
//  Project: mm2hack
//  SoundTest.h
// 
//  Sound test scene for testing sound functionalities.
// 
//==============================================================================
#pragma once

#include <string>
#include <utility>

#include "apps/systems/audio/NesApuOscillators.h"
#include "test/driver/ITestDriver.h"

namespace mm2hack::apps::scenes
{
    class SoundTest final : public ITestDriver
    {
    public:
        enum class Mode { SampleAudio, NesPulse, FamiStudioSong };
        explicit SoundTest(Mode mode = Mode::SampleAudio) : _mode(mode) {}
        SoundTest(std::wstring songId, std::wstring songTitle)
            : _mode(Mode::FamiStudioSong), _songId(std::move(songId)), _songTitle(std::move(songTitle)) {}

        bool Initialize() override;
        void Update() override;
        void RenderWorld() override;
        void RenderOverlay() override;
        void Finalize() override;

    private:
        void StartPulse();
        bool QueuePulseSamples();
        void StopPulse();

        const Mode _mode;
        const std::wstring _songId;
        const std::wstring _songTitle;
        bool _isPlayThisTrack = false;
        int _pulsePlayer = -1;
        bool _pulseFailed = false;
        systems::audio::nes::PulseOscillator _pulse;
        systems::audio::nes::ApuDac _pulseDac;
    };
}
