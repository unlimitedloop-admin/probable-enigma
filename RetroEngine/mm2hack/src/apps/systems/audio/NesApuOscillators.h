#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace mm2hack::apps::systems::audio::nes
{
    inline constexpr int sampleRate = 48000;
    inline constexpr double cpuClock = 19687500.0 / 11;

    class ApuDac
    {
    public:
        ApuDac() = default;
        explicit ApuDac(int outputRate)
            : dcDecay(std::pow(0.988, static_cast<double>(sampleRate) / outputRate))
        {
        }

        std::int16_t sample(int pulse, int triangle = 0, int noise = 0, int dpcm = 0)
        {
            const double pulseOut = 95.88 * pulse / (8128 + 100 * pulse);
            const double tnd = triangle / 8227.0 + noise / 12241.0 + dpcm / 22638.0;
            const double dac = pulseOut + 159.79 * tnd / (1 + 100 * tnd);
            // Remove the DC component from the combined DAC output.
            filtered = dac - previous + dcDecay * filtered;
            previous = dac;
            return static_cast<std::int16_t>(std::lround(filtered * 32767));
        }

    private:
        double dcDecay = 0.988;
        double previous = 0;
        double filtered = 0;
    };

    class TriangleOscillator
    {
    public:
        int nextLevel(int timer)
        {
            if (timer >= 2 && timer <= 2047)
            {
                phase += cpuClock / ((timer + 1) * sampleRate);
                if (phase >= 1.0)
                {
                    const auto steps = static_cast<int>(phase);
                    step = (step + steps) % 32;
                    phase -= steps;
                    level = step < 16 ? step : 31 - step;
                }
            }
            return level;
        }

    private:
        double phase = 0;
        int step = 0;
        int level = 0;
    };

    class NoiseOscillator
    {
    public:
        int nextLevel(int periodIndex, int volume, bool shortMode)
        {
            constexpr std::array periods{4, 8, 16, 32, 64, 96, 128, 160,
                202, 254, 380, 508, 762, 1016, 2034, 4068};
            phase += cpuClock / (periods[periodIndex] * static_cast<double>(sampleRate));
            const int tap = shortMode ? 6 : 1;
            while (phase >= 1.0)
            {
                const auto feedback = (shift ^ (shift >> tap)) & 1;
                shift = static_cast<std::uint16_t>((shift >> 1) | (feedback << 14));
                phase -= 1.0;
            }
            return (shift & 1) != 0 ? 0 : volume;
        }

    private:
        std::uint16_t shift = 1;
        double phase = 0;
    };

    class DpcmOscillator
    {
    public:
        void start(std::span<const std::uint8_t> sample, int pitch, bool loop)
        {
            constexpr std::array periods{428, 380, 340, 320, 286, 254, 226, 214,
                190, 160, 142, 128, 106, 85, 72, 54};
            data = sample;
            period = periods[pitch];
            looping = loop;
            bitIndex = 0;
            phase = 0;
        }

        void stop() { data = {}; }
        void setLevel(int value) { level = value; }

        int nextLevel()
        {
            if (data.empty()) return level;
            phase += cpuClock / (period * static_cast<double>(sampleRate));
            if (phase >= 1.0)
            {
                phase -= 1.0;
                const bool up = ((data[bitIndex / 8] >> (bitIndex % 8)) & 1) != 0;
                if (up && level <= 125)
                    level += 2;
                else if (!up && level >= 2)
                    level -= 2;
                if (++bitIndex == data.size() * 8)
                {
                    bitIndex = 0;
                    if (!looping) stop();
                }
            }
            return level;
        }

    private:
        std::span<const std::uint8_t> data;
        std::size_t bitIndex = 0;
        double phase = 0;
        int period = 428;
        int level = 0;
        bool looping = false;
    };

    class PulseOscillator
    {
    public:
        void resetPhase() { phase = 0; }

        int nextLevel(int timer, int volume, int duty, int outputRate = sampleRate)
        {
            constexpr std::array<unsigned, 4> dutyMasks{0x02, 0x06, 0x1e, 0xf9};
            int level = 0;
            if (timer >= 8 && timer <= 2047)
            {
                const auto step = static_cast<unsigned>(phase * 8);
                level = ((dutyMasks[duty] >> step) & 1) * volume;
                phase += cpuClock / (16.0 * (timer + 1) * outputRate);
                phase -= std::floor(phase);
            }
            return level;
        }

    private:
        double phase = 0;
    };
}
