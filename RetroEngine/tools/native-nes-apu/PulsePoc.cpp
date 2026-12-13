#include <fstream>
#include <iostream>
#include <limits>

#include "../../mm2hack/src/apps/systems/audio/FamiStudioApuTrack.h"

namespace {
using namespace mm2hack::apps::systems::audio::nes;
using mm2hack::apps::systems::audio::ApuVoice;
using mm2hack::apps::systems::audio::ToIndex;

int renderFrames(const Song& song)
{
    return song.frames() + (song.loop >= 0 ? song.frames(song.loop) : 0);
}

void writeLittleEndian(std::ostream& out, std::uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out.put(static_cast<char>((value >> (8 * i)) & 0xff));
}

void writeWaveHeader(std::ostream& wav, std::int64_t samples)
{
    if (samples > (std::numeric_limits<std::uint32_t>::max() - 36) / 2)
        throw std::runtime_error("Song exceeds RIFF WAV size limit");
    const auto dataBytes = static_cast<std::uint32_t>(2 * samples);
    wav.write("RIFF", 4);
    writeLittleEndian(wav, 36 + dataBytes, 4);
    wav.write("WAVEfmt ", 8);
    writeLittleEndian(wav, 16, 4);
    writeLittleEndian(wav, 1, 2);
    writeLittleEndian(wav, 1, 2);
    writeLittleEndian(wav, sampleRate, 4);
    writeLittleEndian(wav, sampleRate * 2, 4);
    writeLittleEndian(wav, 2, 2);
    writeLittleEndian(wav, 16, 2);
    wav.write("data", 4);
    writeLittleEndian(wav, dataBytes, 4);
}

void render(const Song& song, ApuVoice voice, const std::filesystem::path& folder)
{
    const auto frames = renderFrames(song);
    const auto name = std::string(channelNames[ToIndex(voice)]);
    std::ofstream wav(folder / (name + ".wav"), std::ios::binary);
    std::ofstream trace(folder / (name + ".csv"));
    if (!wav || !trace)
        throw std::runtime_error("Cannot open WAV or CSV output");
    writeWaveHeader(wav, sampleAt(frames));

    trace << "frame,sample,slot,row,timer,volume,duty,attack\n";
    ApuTrack track(song, voice);
    ApuDac dac;
    for (int frame = 0; frame < frames; ++frame) {
        const int slot = track.slot();
        const int row = track.row();
        const auto state = track.nextFrame();
        trace << frame << ',' << sampleAt(frame) << ',' << slot << ',' << row << ','
              << state.timer << ',' << state.volume << ',' << state.duty << ',' << state.attack << '\n';
        for (auto i = sampleAt(frame); i < sampleAt(static_cast<int64_t>(frame) + 1); ++i)
        {
            const int level = track.nextLevel();
            const auto pcm = dac.sample(
                voice == ApuVoice::Pulse1 || voice == ApuVoice::Pulse2 ? level : 0,
                voice == ApuVoice::Triangle ? level : 0, voice == ApuVoice::Noise ? level : 0,
                voice == ApuVoice::Dpcm ? level : 0);
            writeLittleEndian(wav, static_cast<std::uint16_t>(pcm), 2);
        }
    }
    wav.flush();
    trace.flush();
    if (!wav || !trace)
        throw std::runtime_error("Failed writing WAV or CSV");
    std::cout << name << ": " << frames << " frames, " << sampleAt(frames) << " samples\n";
}

void renderMix(const Song& song, const std::filesystem::path& folder)
{
    const auto samples = sampleAt(renderFrames(song));
    std::ofstream wav(folder / "Mix.wav", std::ios::binary);
    if (!wav) throw std::runtime_error("Cannot open mix WAV output");
    writeWaveHeader(wav, samples);
    ApuMix mix(song);
    for (std::int64_t i = 0; i < samples; ++i)
        writeLittleEndian(wav, static_cast<std::uint16_t>(mix.nextSample({})), 2);
    wav.flush();
    if (!wav) throw std::runtime_error("Failed writing mix WAV");
}
}

int wmain(int argc, wchar_t* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: pulse-poc <FamiStudio.txt> <output directory>\n";
        return 2;
    }
    try {
        const auto song = load(argv[1]);
        const std::filesystem::path output(argv[2]);
        std::filesystem::create_directories(output);
        for (std::size_t i = 0; i < channelNames.size(); ++i)
            render(song, static_cast<ApuVoice>(i), output);
        renderMix(song, output);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
