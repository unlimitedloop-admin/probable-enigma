#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace mm2hack::apps::systems::audio::nes
{
    inline constexpr int sampleRate = 48000;
    inline constexpr double cpuClock = 19687500.0 / 11;

    class PulseOscillator
    {
    public:
        void resetPhase() { phase = 0; }

        std::int16_t sample(int timer, int volume, int duty)
        {
            constexpr std::array<unsigned, 4> dutyMasks{0x02, 0x06, 0x1e, 0xf9};
            double level = 0;
            if (timer >= 8 && timer <= 2047)
            {
                const auto step = static_cast<unsigned>(phase * 8);
                level = ((dutyMasks[duty] >> step) & 1) * volume;
                phase += cpuClock / (16 * (timer + 1) * sampleRate);
                phase -= std::floor(phase);
            }
            const double dac = 95.88 * level / (8128 + 100 * level);
            // Remove the pulse DAC's DC component for listening.
            filtered = dac - previous + 0.988 * filtered;
            previous = dac;
            return static_cast<std::int16_t>(std::lround(filtered * 32767));
        }

    private:
        double phase = 0;
        double previous = 0;
        double filtered = 0;
    };
}
