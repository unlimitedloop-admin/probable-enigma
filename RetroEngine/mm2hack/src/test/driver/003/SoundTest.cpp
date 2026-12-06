#include "pch.h"

#include "SoundTest.h"

#include <array>
#include <cstdint>

#include "apps/runtime/GameContext.h"
#include "core/assembly/InputTypes.h"
#include "input/Jpbtn.h"

namespace mm2hack::apps::scenes
{
    namespace
    {
        namespace nes = systems::audio::nes;
        constexpr int pulseBufferSamples = nes::sampleRate * 80 / 1000;
        constexpr int pulseTimer = static_cast<int>(nes::cpuClock / (16 * 440) - 0.5);
        constexpr int pulseVolume = 10;
        constexpr int pulseDuty = 1; // 25%
        const std::wstring songId = L"walk_the_invisible";
    }

    bool SoundTest::Initialize()
    {
        if (_mode == Mode::NesPulse)
        {
            StartPulse();
            return true;
        }

        // Initialize audio systems here
        auto& audio = runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager();
        if (!audio.Initialize(std::wstring(L"assets\\_exams\\audio\\json\\audio_config.json")))
            return false;
        if (_mode == Mode::FamiStudioSong)
        {
            audio.PlayBgm(songId);
            _isPlayThisTrack = true;
        }
        return true;
    }

    void SoundTest::Update()
    {
        using namespace core::assembly;
        // Update audio systems, handle input for playing/stopping sounds, etc.
        auto& input = runtime::GameContext::GetInstance().Input();
        if (_mode == Mode::NesPulse)
        {
            if (input.PressedFrames(Key16::X) == 1)
            {
                if (_pulsePlayer >= 0)
                    StopPulse();
                else
                    StartPulse();
            }
            else if (_pulsePlayer >= 0 && !QueuePulseSamples())
            {
                _pulseFailed = true;
                StopPulse();
            }
            return;
        }

        auto& audio = runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager();
        if (_mode == Mode::FamiStudioSong)
        {
            if (input.PressedFrames(Key16::X) == 1)
            {
                if (audio.IsFamiStudioBgmActive())
                {
                    audio.StopBgm();
                    _isPlayThisTrack = false;
                }
                else
                {
                    audio.PlayBgm(songId);
                    _isPlayThisTrack = true;
                }
            }
            audio.Update();
            return;
        }

        if (input.PressedFrames(Key16::START) == 1)
        {
            if (_isPlayThisTrack)
            {
                audio.StopBgm();
                _isPlayThisTrack = false;
            }
            else
            {
                audio.PlayBgm(L"sample1");
                _isPlayThisTrack = true;
            }
        }

        if (input.PressedFrames(Key16::A) == 1)
        {
            audio.PlaySe(L"1up");
        }

        if (input.PressedFrames(Key16::B) == 1)
        {
            audio.PlaySe(L"icarus_block");
        }

        // Ex. Check for input to play a specific track
        if (_isPlayThisTrack)
        {
            audio.Update();
        }
    }

    void SoundTest::RenderWorld()
    {
        // Draw any UI elements related to the sound test
    }

    void SoundTest::RenderOverlay()
    {
        if (_mode == Mode::FamiStudioSong)
        {
            const auto& audio = runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager();
            const auto white = DxLib::GetColor(255, 255, 255);
            const auto* status = audio.IsFamiStudioBgmActive() ? L"NES APU: playing (5 voices)" :
                _isPlayThisTrack ? L"Playback failed" : L"Stopped";
            DxLib::DrawString(20, 36, L"walk the invisible (FamiStudio TXT)", white);
            DxLib::DrawString(20, 56, status, white);
            DxLib::DrawString(20, 76, L"X (keyboard default: L): Toggle BGM", white);
            return;
        }

        if (_mode == Mode::NesPulse)
        {
            const auto white = DxLib::GetColor(255, 255, 255);
            const auto* status = _pulseFailed ? L"Pulse 1: playback failed" :
                _pulsePlayer >= 0 ? L"Pulse 1: playing (A4, 25% duty)" : L"Pulse 1: stopped";
            DxLib::DrawString(20, 36, status, white);
            DxLib::DrawString(20, 56, L"X (default: L): Toggle NES Pulse 1", white);
            return;
        }

        // Draw any overlay elements, such as debug information or instructions
        DxLib::DrawString(20, 36, L"Press START to toggle sample BGM", DxLib::GetColor(255, 255, 255));
        DxLib::DrawString(20, 56, L"Press A to play '1up' sound effect", DxLib::GetColor(255, 255, 255));
        DxLib::DrawString(20, 76, L"Press B to play 'AppearingBlock' sound effect", DxLib::GetColor(255, 255, 255));
        DxLib::DrawString(20, 96, L"The BGM channel will be muted while a sound effect", DxLib::GetColor(255, 255, 255));
        DxLib::DrawString(20, 116, L"that overlaps with the BGM is being played.", DxLib::GetColor(255, 255, 255));
    }

    void SoundTest::StartPulse()
    {
        _pulse = {};
        _pulseDac = {};
        _pulsePlayer = DxLib::MakeSoftSoundPlayerCustom(1, 16, nes::sampleRate);
        _pulseFailed = _pulsePlayer < 0 || !QueuePulseSamples() ||
            DxLib::StartSoftSoundPlayer(_pulsePlayer) < 0;
        if (_pulseFailed)
        {
            StopPulse();
        }
    }

    void SoundTest::Finalize()
    {
        StopPulse();
        if (_isPlayThisTrack)
        {
            runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager().StopBgm();
        }
    }

    bool SoundTest::QueuePulseSamples()
    {
        int bufferedSamples = 0;
        const int queuedSamples = DxLib::GetStockDataLengthSoftSoundPlayer(_pulsePlayer, &bufferedSamples);
        if (queuedSamples < 0)
        {
            return false;
        }

        const int neededSamples = pulseBufferSamples - (queuedSamples + bufferedSamples);
        if (neededSamples <= 0)
        {
            return true;
        }

        std::array<std::int16_t, pulseBufferSamples> pcm;
        for (int i = 0; i < neededSamples; ++i)
        {
            pcm[i] = _pulseDac.sample(_pulse.nextLevel(pulseTimer, pulseVolume, pulseDuty));
        }
        return DxLib::AddDirectDataSoftSoundPlayer(_pulsePlayer, pcm.data(), neededSamples) == 0;
    }

    void SoundTest::StopPulse()
    {
        if (_pulsePlayer >= 0)
        {
            DxLib::DeleteSoftSoundPlayer(_pulsePlayer);
            _pulsePlayer = -1;
        }
    }
}
