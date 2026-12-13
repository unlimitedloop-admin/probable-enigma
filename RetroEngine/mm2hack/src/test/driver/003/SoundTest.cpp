#include "pch.h"

#include "SoundTest.h"

#include <array>
#include <cstdint>
#include <DxLib.h>

#include "apps/runtime/GameContext.h"
#include "apps/systems/audio/ApuVoice.h"
#include "apps/systems/audio/ApuVoiceArbiter.h"
#include "apps/systems/audio/FamiStudioApuTrack.h"
#include "apps/systems/audio/NesApuOscillators.h"
#include "apps/systems/audio/SePriority.h"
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
    }

    struct SoundTest::PreemptionDemo
    {
        using Voice = systems::audio::ApuVoice;
        static constexpr auto voice = systems::audio::ToIndex(Voice::Pulse2);
        static constexpr int cycleFrames = 200;
        static constexpr int seStart = 88;
        static constexpr int seEnd = 120;

        static nes::Song MakeSong()
        {
            nes::Song song;
            song.slots = 1;
            song.slotFrames = {cycleFrames};
            song.loop = 0;
            song.instruments["pulse"] = {};
            const auto makeNote = [](const char* frame, const char* note, const char* duration, const char* volume) {
                return nes::Fields{{"Time", frame}, {"Value", note}, {"Duration", duration},
                    {"Volume", volume}, {"Instrument", "pulse"}, {"DutyCycle", "2"}};
            };
            auto& pulse1 = song.channels[systems::audio::ToIndex(Voice::Pulse1)];
            pulse1.instances.emplace(0, "cue");
            pulse1.patterns.emplace("cue", std::vector{makeNote("0", "C2", "200", "4")});
            auto& pulse2 = song.channels[voice];
            pulse2.instances.emplace(0, "melody");
            pulse2.patterns.emplace("melody", std::vector<nes::Fields>{
                makeNote("0", "C3", "128", "9"), {{"Time", "124"}, {"Volume", "8"}},
                makeNote("128", "E3", "56", "9")});
            return song;
        }

        std::int16_t NextSample()
        {
            if (sample == nes::sampleAt(frame))
            {
                const auto row = frame % cycleFrames;
                if (row == seStart)
                    arbiter.Acquire(L"test_se", {{Voice::Pulse2, systems::audio::SePriority::High}});
                else if (row == seEnd)
                    arbiter.Release(L"test_se");
                ++frame;
            }
            ++sample;
            std::array<bool, systems::audio::kApuVoiceCount> owned{};
            std::array<int, systems::audio::kApuVoiceCount> levels{};
            owned[voice] = arbiter.IsOwned(Voice::Pulse2);
            if (owned[voice])
                levels[voice] = effect.nextLevel(105, 12, 0);
            return bgm.nextSample({}, owned, levels);
        }

        nes::Song song = MakeSong();
        nes::ApuMix bgm{song};
        nes::PulseOscillator effect;
        systems::audio::ApuVoiceArbiter arbiter;
        std::int64_t frame = 0;
        std::int64_t sample = 0;
    };

    SoundTest::SoundTest(Mode mode) : _mode(mode) {}

    SoundTest::SoundTest(std::wstring songId, std::wstring songTitle)
        : _mode(Mode::FamiStudioSong), _songId(std::move(songId)), _songTitle(std::move(songTitle)) {}

    SoundTest::~SoundTest() = default;

    bool SoundTest::Initialize()
    {
        if (_mode == Mode::NesPulse || _mode == Mode::ApuPreemption)
        {
            StartPulse();
            return true;
        }

        // Initialize audio systems here
        auto& audio = runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager();
        if (!audio.Initialize(std::wstring(L"assets\\_exams\\audio\\json\\audio_config.json")))
            return false;
        if (_mode == Mode::FamiStudioSfx)
            return true;
        audio.PlayBgm(_songId);
        _isPlayThisTrack = true;
        return true;
    }

    void SoundTest::Update()
    {
        using namespace core::assembly;
        // Update audio systems, handle input for playing/stopping sounds, etc.
        auto& input = runtime::GameContext::GetInstance().Input();
        if (_mode == Mode::NesPulse || _mode == Mode::ApuPreemption)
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
        if (input.PressedFrames(Key16::A) == 1)
            audio.PlaySe(L"plink_ring");
        if (input.PressedFrames(Key16::B) == 1)
            audio.PlaySe(L"hit_attack");
        if (_mode == Mode::FamiStudioSfx)
        {
            const bool compareReset = input.PressedFrames(Key16::LEFT) == 1;
            const bool compareKeep = input.PressedFrames(Key16::RIGHT) == 1;
            const bool compareUnfiltered = input.PressedFrames(Key16::UP) == 1;
            const bool compareBandLimited = input.PressedFrames(Key16::DOWN) == 1;
            if (compareUnfiltered || compareBandLimited)
            {
                audio.PlaySe(compareBandLimited ? L"enter_band_limited" : L"enter_unfiltered");
                _isPlayThisTrack = false;
            }
            else if (compareReset || compareKeep)
            {
                audio.PlaySe(compareKeep ? L"terrible_scatter_keep" : L"terrible_scatter_reset");
                _isPlayThisTrack = false;
            }
            if (input.PressedFrames(Key16::B) == 1)
                _isPlayThisTrack = false;
            if (input.PressedFrames(Key16::X) == 1)
            {
                if (_isPlayThisTrack)
                    audio.StopSe(L"rock_buster_charge");
                else
                    audio.PlaySe(L"rock_buster_charge");
                _isPlayThisTrack = !_isPlayThisTrack;
            }
            audio.Update();
            return;
        }
        if (input.PressedFrames(Key16::X) == 1)
        {
            if (audio.IsFamiStudioBgmActive())
            {
                audio.StopBgm();
                _isPlayThisTrack = false;
            }
            else
            {
                audio.PlayBgm(_songId);
                _isPlayThisTrack = true;
            }
        }
        audio.Update();
    }

    void SoundTest::RenderWorld()
    {
        // Draw any UI elements related to the sound test
    }

    void SoundTest::RenderOverlay()
    {
        if (_mode == Mode::FamiStudioSfx)
        {
            const auto white = DxLib::GetColor(255, 255, 255);
            DxLib::DrawString(20, 36, L"FamiStudio SFX Test", white);
            DxLib::DrawString(20, 56, L"A: Plink (SQ2) / B: Hit (SQ2 + Noise)", white);
            DxLib::DrawString(20, 76, L"X: Toggle charge loop (SQ2)", white);
            DxLib::DrawString(20, 96, L"TerribleScatter: Left resets phase, Right keeps phase", white);
            DxLib::DrawString(20, 116, L"Enter: Up original, Down band-limited", white);
            return;
        }
        if (_mode == Mode::FamiStudioSong)
        {
            const auto& audio = runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager();
            const auto white = DxLib::GetColor(255, 255, 255);
            const auto* status = audio.IsFamiStudioBgmActive() ? L"NES APU: playing" :
                _isPlayThisTrack ? L"Playback failed" : L"Stopped";
            DxLib::DrawString(20, 36, _songTitle.c_str(), white);
            DxLib::DrawString(20, 56, status, white);
            DxLib::DrawString(20, 76, L"X (keyboard default: L): Toggle BGM", white);
            DxLib::DrawString(20, 96, L"A: Plink / B: Hit", white);
            return;
        }

        const auto white = DxLib::GetColor(255, 255, 255);
        if (_mode == Mode::ApuPreemption)
        {
            DxLib::DrawString(20, 36, L"APU Voice Priority Test", white);
            DxLib::DrawString(20, 56, L"SQ1: constant low tone", white);
            DxLib::DrawString(20, 76, L"SQ2: BGM -> SE (88-119) -> silence (120-127)", white);
            DxLib::DrawString(20, 96, L"SQ2 resumes on the note at frame 128", white);
            DxLib::DrawString(20, 116, _pulseFailed ? L"Playback failed" :
                _pulsePlayer >= 0 ? L"Playing / X to stop" : L"Stopped / X to restart", white);
            return;
        }
        const auto* status = _pulseFailed ? L"Pulse 1: playback failed" :
            _pulsePlayer >= 0 ? L"Pulse 1: playing (A4, 25% duty)" : L"Pulse 1: stopped";
        DxLib::DrawString(20, 36, status, white);
        DxLib::DrawString(20, 56, L"X (default: L): Toggle NES Pulse 1", white);
    }

    void SoundTest::StartPulse()
    {
        if (_mode == Mode::ApuPreemption)
            _preemption = std::make_unique<PreemptionDemo>();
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
        if (_mode == Mode::FamiStudioSfx || _mode == Mode::FamiStudioSong)
        {
            auto& audio = runtime::GameContext::GetInstance().GetResourceManager().GetAudioManager();
            audio.StopSe(L"plink_ring");
            audio.StopSe(L"hit_attack");
            audio.StopSe(L"rock_buster_charge");
            audio.StopSe(L"terrible_scatter_reset");
            audio.StopSe(L"terrible_scatter_keep");
            audio.StopSe(L"enter_unfiltered");
            audio.StopSe(L"enter_band_limited");
        }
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

        std::array<std::int16_t, pulseBufferSamples> pcm{};
        for (int i = 0; i < neededSamples; ++i)
        {
            pcm[i] = _preemption ? _preemption->NextSample() :
                _pulseDac.sample(_pulse.nextLevel(pulseTimer, pulseVolume, pulseDuty));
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
