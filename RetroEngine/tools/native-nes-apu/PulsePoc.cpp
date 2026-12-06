#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <numbers>
#include <regex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using Fields = std::map<std::string, std::string>;
constexpr int sampleRate = 48000;
constexpr double cpuClock = 19687500.0 / 11;
constexpr std::array<const char*, 2> channelNames{"Square1", "Square2"};

int number(const Fields& fields, const std::string& key, int fallback = 0)
{
    auto field = fields.find(key);
    if (field == fields.end())
        return fallback;
    std::size_t consumed = 0;
    const int value = std::stoi(field->second, &consumed);
    if (consumed != field->second.size())
        throw std::runtime_error("Invalid integer for " + key);
    return value;
}

struct Envelope {
    std::vector<int> values;
    int loop = -1;
    bool relative = false;
};

struct Channel {
    std::map<std::string, std::vector<Fields>> patterns;
    std::map<int, std::string> instances;
};

struct Song {
    int slots = 0;
    int slotFrames = 0;
    int loop = 0;
    std::map<std::string, std::map<std::string, Envelope>> instruments;
    std::array<Channel, 2> channels;
};

Song load(const std::filesystem::path& path)
{
    std::ifstream input(path);
    if (!input)
        throw std::runtime_error("Cannot open input TXT");

    const std::regex attribute(R"attr((\w+)="([^"]*)")attr");
    Song song;
    std::string instrument;
    std::string pattern;
    Channel* channel = nullptr;
    for (std::string line; std::getline(input, line);) {
        const auto start = line.find_first_not_of(" \t");
        if (start == std::string::npos)
            continue;
        const auto tag = line.substr(start, line.find(' ', start) - start);
        Fields fields;
        for (std::sregex_iterator it(line.begin(), line.end(), attribute), end; it != end; ++it)
            fields.emplace((*it)[1].str(), (*it)[2].str());

        if (tag == "Project" && fields.at("TempoMode") != "FamiStudio")
            throw std::runtime_error("Expected FamiStudio tempo mode");
        if (tag == "Instrument") {
            instrument = fields.at("Name");
            song.instruments.try_emplace(instrument);
        } else if (tag == "Envelope" && song.slots == 0) {
            Envelope envelope;
            const auto& values = fields.at("Values");
            std::size_t startValue = 0;
            do {
                const auto comma = values.find(',', startValue);
                envelope.values.push_back(std::stoi(values.substr(startValue, comma - startValue)));
                if (comma == std::string::npos)
                    break;
                startValue = comma + 1;
            } while (true);
            envelope.loop = number(fields, "Loop", -1);
            envelope.relative = fields.contains("Relative") && fields.at("Relative") == "True";
            if (envelope.loop < -1 || envelope.loop >= static_cast<int>(envelope.values.size()))
                throw std::runtime_error("Invalid envelope loop");
            song.instruments.at(instrument).emplace(fields.at("Type"), std::move(envelope));
        } else if (tag == "Song") {
            if (song.slots != 0)
                break;
            song.slots = number(fields, "Length");
            song.loop = number(fields, "LoopPoint", -1);
            const int noteLength = number(fields, "NoteLength");
            const int patternLength = number(fields, "PatternLength");
            if (song.slots <= 0 || song.slots > 256 || song.loop < 0 || song.loop >= song.slots ||
                noteLength <= 0 || noteLength > 60 || patternLength <= 0 || patternLength > 256 ||
                number(fields, "Groove") != noteLength)
                throw std::runtime_error("Expected a looped song with a constant groove");
            song.slotFrames = noteLength * patternLength;
        } else if (tag == "PatternCustomSettings") {
            throw std::runtime_error("Custom pattern settings are outside this PoC");
        } else if (tag == "Channel") {
            channel = nullptr;
            for (std::size_t i = 0; i < channelNames.size(); ++i) {
                if (fields.at("Type") == channelNames[i])
                    channel = &song.channels[i];
            }
        } else if (channel && tag == "Pattern") {
            pattern = fields.at("Name");
            channel->patterns.try_emplace(pattern);
        } else if (channel && tag == "Note") {
            channel->patterns.at(pattern).push_back(std::move(fields));
        } else if (channel && tag == "PatternInstance") {
            channel->instances.emplace(number(fields, "Time"), fields.at("Pattern"));
        }
    }
    if (song.slots == 0)
        throw std::runtime_error("No song in input");
    return song;
}

int semitone(const std::string& note)
{
    constexpr std::array<int, 7> offsets{9, 11, 0, 2, 4, 5, 7};
    if (note.size() < 2 || note[0] < 'A' || note[0] > 'G' || note.back() < '0' || note.back() > '8' ||
        (note.size() != 2 && (note.size() != 3 || note[1] != '#')))
        throw std::runtime_error("Unsupported pulse note " + note);
    return 12 * (note.back() - '0' + 2) + offsets[note[0] - 'A'] + (note.size() == 3);
}

struct EnvelopeCursor {
    const Envelope* envelope = nullptr;
    int index = 0;
    int sum = 0;
    bool finished = false;

    int next(int fallback)
    {
        if (!envelope)
            return fallback;
        if (finished)
            return sum;
        const int value = envelope->values[index];
        if (envelope->relative)
            sum += value;
        if (index + 1 < static_cast<int>(envelope->values.size()))
            ++index;
        else if (envelope->loop >= 0)
            index = envelope->loop;
        else if (envelope->relative)
            finished = true;
        return envelope->relative ? sum : value;
    }
};

struct PulseFrame {
    int timer = 0;
    int volume = 0;
    int duty = 0;
    bool attack = false;
};

struct PulseSequencer {
    std::map<std::string, EnvelopeCursor> envelopes;
    std::string instrument;
    int note = 69;
    int until = 0;
    int volume = 15;
    int duty = 0;
    int finePitch = 0;
    int vibratoSpeed = 0;
    int vibratoDepth = 0;
    int vibratoPhase = 0;
    bool attack = false;

    void apply(const Song& song, const Fields& event, int frame)
    {
        volume = number(event, "Volume", volume);
        duty = number(event, "DutyCycle", duty);
        finePitch = number(event, "FinePitch", finePitch);
        vibratoSpeed = number(event, "VibratoSpeed", vibratoSpeed);
        vibratoDepth = number(event, "VibratoDepth", vibratoDepth);
        if (!event.contains("Value"))
            return;
        if (event.at("Value") == "Stop") {
            until = frame;
            return;
        }
        attack = frame > until || !event.contains("Attack") || event.at("Attack") != "False";
        note = semitone(event.at("Value"));
        until = frame + number(event, "Duration", 1);
        const auto& nextInstrument = event.at("Instrument");
        if (attack || instrument != nextInstrument) {
            envelopes.clear();
            instrument = nextInstrument;
            for (const auto& [type, envelope] : song.instruments.at(instrument))
                envelopes.emplace(type, EnvelopeCursor{&envelope});
        }
    }

    PulseFrame tick(int frame)
    {
        PulseFrame result;
        result.attack = std::exchange(attack, false);
        if (frame >= until)
            return result;
        const int pitch = note + envelopes["Arpeggio"].next(0);
        const double frequency = 440 * std::exp2((pitch - 69) / 12.0);
        // Approximate tracker vibrato until the frame trace is calibrated against FamiStudio.
        const int vibrato = static_cast<int>(std::lround(vibratoDepth *
            std::sin(2 * std::numbers::pi * vibratoPhase / 64)));
        vibratoPhase = (vibratoPhase + vibratoSpeed) % 64;
        result.timer = static_cast<int>(std::lround(cpuClock / (16 * frequency) - 1)) +
            envelopes["Pitch"].next(0) + finePitch + vibrato;
        const int envelopeVolume = std::clamp(envelopes["Volume"].next(15), 0, 15);
        const int channelVolume = std::clamp(volume, 0, 15);
        if (envelopeVolume > 0 && channelVolume > 0)
            result.volume = std::max(1, envelopeVolume * channelVolume / 15);
        result.duty = std::clamp(envelopes["DutyCycle"].next(duty), 0, 3);
        return result;
    }
};

struct PulseOscillator {
    double phase = 0;
    double previous = 0;
    double filtered = 0;

    std::int16_t sample(const PulseFrame& frame)
    {
        constexpr std::array<unsigned, 4> dutyMasks{0x02, 0x06, 0x1e, 0xf9};
        double level = 0;
        if (frame.timer >= 8 && frame.timer <= 2047) {
            const auto step = static_cast<unsigned>(phase * 8);
            level = ((dutyMasks[frame.duty] >> step) & 1) * frame.volume;
            phase += cpuClock / (16 * (frame.timer + 1) * sampleRate);
            phase -= std::floor(phase);
        }
        const double dac = 95.88 * level / (8128 + 100 * level);
        // Remove the pulse DAC's DC component for listening.
        filtered = dac - previous + 0.988 * filtered;
        previous = dac;
        return static_cast<std::int16_t>(std::lround(filtered * 32767));
    }
};

void writeLittleEndian(std::ostream& out, std::uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i)
        out.put(static_cast<char>((value >> (8 * i)) & 0xff));
}

void render(const Song& song, std::size_t index, const std::filesystem::path& folder)
{
    const auto& channel = song.channels[index];
    const auto frames = (2 * song.slots - song.loop) * song.slotFrames;
    constexpr double frameRate = cpuClock / (341 * 262.0 / 3);
    const auto sampleAt = [](int frame) {
        return static_cast<std::uint32_t>(std::llround(frame * sampleRate / frameRate));
    };

    std::ofstream wav(folder / (std::string(channelNames[index]) + ".wav"), std::ios::binary);
    std::ofstream trace(folder / (std::string(channelNames[index]) + ".csv"));
    if (!wav || !trace)
        throw std::runtime_error("Cannot open WAV or CSV output");

    const auto dataBytes = 2 * sampleAt(frames);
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
    PulseSequencer sequencer;
    PulseOscillator oscillator;
    int frame = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int slot = pass == 0 ? 0 : song.loop; slot < song.slots; ++slot) {
            std::multimap<int, const Fields*> events;
            if (auto instance = channel.instances.find(slot); instance != channel.instances.end()) {
                for (const auto& event : channel.patterns.at(instance->second))
                    events.emplace(number(event, "Time"), &event);
            }
            for (int row = 0; row < song.slotFrames; ++row, ++frame) {
                const auto [begin, end] = events.equal_range(row);
                for (auto it = begin; it != end; ++it)
                    sequencer.apply(song, *it->second, frame);
                const auto state = sequencer.tick(frame);
                if (state.attack)
                    oscillator.phase = 0;
                trace << frame << ',' << sampleAt(frame) << ',' << slot << ',' << row << ','
                      << state.timer << ',' << state.volume << ',' << state.duty << ',' << state.attack << '\n';
                for (auto i = sampleAt(frame); i < sampleAt(frame + 1); ++i)
                    writeLittleEndian(wav, static_cast<std::uint16_t>(oscillator.sample(state)), 2);
            }
        }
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
