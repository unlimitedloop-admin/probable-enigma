#pragma once

#include "PulseOscillator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <numbers>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mm2hack::apps::systems::audio::nes
{
    using Fields = std::map<std::string, std::string>;
    inline constexpr std::array<const char*, 2> channelNames{"Square1", "Square2"};

    inline int number(const Fields& fields, const std::string& key, int fallback = 0)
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

    inline Song load(const std::filesystem::path& path, std::string_view songName = {})
    {
        std::ifstream input(path);
        if (!input)
            throw std::runtime_error("Cannot open input TXT");

        const std::regex attribute(R"attr((\w+)="([^"]*)")attr");
        Song song;
        std::string instrument;
        std::string pattern;
        Channel* channel = nullptr;
        bool inSong = false;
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
            } else if (tag == "Envelope" && !inSong) {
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
                inSong = true;
                if (!songName.empty() && fields.at("Name") != songName)
                    continue;
                song.slots = number(fields, "Length");
                song.loop = number(fields, "LoopPoint", -1);
                const int noteLength = number(fields, "NoteLength");
                const int patternLength = number(fields, "PatternLength");
                if (song.slots <= 0 || song.slots > 256 || song.loop < 0 || song.loop >= song.slots ||
                    noteLength <= 0 || noteLength > 60 || patternLength <= 0 || patternLength > 256 ||
                    number(fields, "Groove") != noteLength)
                    throw std::runtime_error("Expected a looped song with a constant groove");
                song.slotFrames = noteLength * patternLength;
            } else if (song.slots == 0) {
                continue;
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

    inline int semitone(const std::string& note)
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
        std::int64_t until = 0;
        int volume = 15;
        int duty = 0;
        int finePitch = 0;
        int vibratoSpeed = 0;
        int vibratoDepth = 0;
        int vibratoPhase = 0;
        bool attack = false;

        void apply(const Song& song, const Fields& event, std::int64_t frame)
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

        PulseFrame tick(std::int64_t frame)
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

    inline std::int64_t sampleAt(std::int64_t frame)
    {
        constexpr double frameRate = cpuClock / (341 * 262.0 / 3);
        return std::llround(static_cast<double>(frame) * sampleRate / frameRate);
    }

    class PulseTrack
    {
    public:
        PulseTrack(const Song& song, std::size_t channelIndex)
            : _song(song), _events(song.slots)
        {
            const auto& channel = song.channels.at(channelIndex);
            for (const auto& [slot, name] : channel.instances)
            {
                auto& events = _events.at(slot);
                for (const auto& event : channel.patterns.at(name))
                {
                    const int row = number(event, "Time", -1);
                    if (row < 0 || row >= song.slotFrames)
                        throw std::runtime_error("Invalid pulse event time");
                    PulseSequencer validator;
                    validator.apply(song, event, 0);
                    events.emplace(row, &event);
                }
            }
        }

        PulseFrame nextFrame()
        {
            const auto [begin, end] = _events[_slot].equal_range(_row);
            for (auto it = begin; it != end; ++it)
                _sequencer.apply(_song, *it->second, _frame);

            _state = _sequencer.tick(_frame);
            if (_state.attack)
                _oscillator.resetPhase();
            _samplesLeft = static_cast<int>(sampleAt(_frame + 1) - sampleAt(_frame));
            ++_frame;
            if (++_row == _song.slotFrames)
            {
                _row = 0;
                if (++_slot == _song.slots)
                    _slot = _song.loop;
            }
            return _state;
        }

        std::int16_t nextSample()
        {
            if (_samplesLeft == 0)
                nextFrame();
            --_samplesLeft;
            return _oscillator.sample(_state.timer, _state.volume, _state.duty);
        }

        int slot() const { return _slot; }
        int row() const { return _row; }

    private:
        const Song& _song;
        std::vector<std::multimap<int, const Fields*>> _events;
        PulseSequencer _sequencer;
        PulseOscillator _oscillator;
        PulseFrame _state;
        std::int64_t _frame = 0;
        int _slot = 0;
        int _row = 0;
        int _samplesLeft = 0;
    };
}
