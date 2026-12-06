#include <fstream>
#include <iostream>

#include "../../mm2hack/src/apps/systems/audio/FamiStudioPulseTrack.h"

namespace {
using namespace mm2hack::apps::systems::audio::nes;

void writeLittleEndian(std::ostream& out, std::uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out.put(static_cast<char>((value >> (8 * i)) & 0xff));
}

void render(const Song& song, std::size_t index, const std::filesystem::path& folder)
{
    const auto frames = (2 * song.slots - song.loop) * song.slotFrames;
    std::ofstream wav(folder / (std::string(channelNames[index]) + ".wav"), std::ios::binary);
    std::ofstream trace(folder / (std::string(channelNames[index]) + ".csv"));
    if (!wav || !trace)
        throw std::runtime_error("Cannot open WAV or CSV output");

    const auto dataBytes = static_cast<std::uint32_t>(2 * sampleAt(frames));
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

    trace << "frame,sample,slot,row,timer,volume,duty,attack\n";
    PulseTrack track(song, index);
    for (int frame = 0; frame < frames; ++frame) {
        const int slot = track.slot();
        const int row = track.row();
        const auto state = track.nextFrame();
        trace << frame << ',' << sampleAt(frame) << ',' << slot << ',' << row << ','
              << state.timer << ',' << state.volume << ',' << state.duty << ',' << state.attack << '\n';
        for (auto i = sampleAt(frame); i < sampleAt(frame + 1); ++i)
            writeLittleEndian(wav, static_cast<std::uint16_t>(track.nextSample()), 2);
    }
    wav.flush();
    trace.flush();
    if (!wav || !trace)
        throw std::runtime_error("Failed writing WAV or CSV");
    std::cout << channelNames[index] << ": " << frames << " frames, " << sampleAt(frames) << " samples\n";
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
            render(song, i, output);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
