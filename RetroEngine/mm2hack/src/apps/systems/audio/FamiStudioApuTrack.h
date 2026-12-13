#pragma once

#include "ApuVoice.h"
#include "NesApuOscillators.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <ranges>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mm2hack::apps::systems::audio::nes
{
    using Fields = std::map<std::string, std::string>;
    inline constexpr std::array<const char*, kApuVoiceCount> channelNames{"Square1", "Square2", "Triangle", "Noise", "DPCM"};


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
        int release = -1;
        bool relative = false;
    };

    struct Channel {
        std::map<std::string, std::vector<Fields>> patterns;
        std::map<int, std::string> instances;
    };

    struct DpcmMapping {
        std::string sample;
        int pitch;
        bool loop;
    };

    struct Song {
        int slots = 0;
        std::vector<int> slotFrames;
        int loop = 0;
        std::map<std::string, std::map<std::string, Envelope>> instruments;
        std::array<Channel, channelNames.size()> channels;
        std::map<std::string, std::vector<std::uint8_t>> dpcmSamples;
        std::map<std::string, std::map<std::string, DpcmMapping>> dpcmMappings;

        int frames(int firstSlot = 0) const
        {
            return std::accumulate(slotFrames.begin() + firstSlot, slotFrames.end(), 0);
        }
    };

    inline std::vector<std::uint8_t> decodeDpcm(std::string_view hex)
    {
        if (hex.empty() || hex.size() % 2 != 0 || hex.size() > 4081 * 2)
            throw std::runtime_error("Invalid DPCM sample length");
        std::vector<std::uint8_t> bytes;
        bytes.reserve(hex.size() / 2);
        for (std::size_t pos = 0; pos < hex.size(); pos += 2)
        {
            unsigned value = 0;
            const auto* begin = hex.data() + pos;
            const auto [end, error] = std::from_chars(begin, begin + 2, value, 16);
            if (error != std::errc{} || end != begin + 2)
                throw std::runtime_error("Invalid DPCM sample hex data");
            bytes.push_back(static_cast<std::uint8_t>(value));
        }
        return bytes;
    }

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
            } else if (tag == "DPCMSample" && !inSong) {
                song.dpcmSamples.emplace(fields.at("Name"), decodeDpcm(fields.at("Data")));
            } else if (tag == "DPCMMapping" && !inSong) {
                const int pitch = number(fields, "Pitch", 15);
                const auto loop = fields.find("Loop");
                if (pitch < 0 || pitch > 15 ||
                    (loop != fields.end() && loop->second != "True" && loop->second != "False"))
                    throw std::runtime_error("Invalid DPCM sample mapping");
                auto& mappings = song.dpcmMappings[instrument];
                mappings.emplace(fields.at("Note"), DpcmMapping{
                    fields.at("Sample"), pitch, loop != fields.end() && loop->second == "True"});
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
                envelope.release = number(fields, "Release", -1);
                envelope.relative = fields.contains("Relative") && fields.at("Relative") == "True";
                if (envelope.loop < -1 || envelope.loop >= static_cast<int>(envelope.values.size()))
                    throw std::runtime_error("Invalid envelope loop");
                if (envelope.release != -1 && (envelope.loop < 0 || envelope.release <= envelope.loop ||
                    envelope.release >= static_cast<int>(envelope.values.size())))
                    throw std::runtime_error("Invalid envelope release");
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
                if (song.slots <= 0 || song.slots > 256 || song.loop < -1 || song.loop >= song.slots ||
                    noteLength <= 0 || noteLength > 60 || patternLength <= 0 || patternLength > 256 ||
                    number(fields, "Groove") != noteLength)
                    throw std::runtime_error("Expected an APU song with a constant groove");
                song.slotFrames.assign(song.slots, noteLength * patternLength);
            } else if (song.slots == 0) {
                continue;
            } else if (tag == "PatternCustomSettings") {
                const int slot = number(fields, "Time", -1);
                const int length = number(fields, "Length");
                const int noteLength = number(fields, "NoteLength");
                if (slot < 0 || slot >= song.slots || length <= 0 || length > 256 ||
                    noteLength <= 0 || noteLength > 60 || number(fields, "Groove") != noteLength)
                    throw std::runtime_error("Expected a valid custom pattern with constant groove");
                song.slotFrames[slot] = length * noteLength;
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
            throw std::runtime_error("Unsupported APU note " + note);
        return 12 * (note.back() - '0' + 2) + offsets[note[0] - 'A'] + (note.size() == 3);
    }

    struct EnvelopeCursor {
        const Envelope* envelope = nullptr;
        int index = 0;
        int sum = 0;
        bool finished = false;

        void release()
        {
            if (envelope && envelope->release >= 0)
                index = envelope->release;
        }

        int next(int fallback)
        {
            if (!envelope)
                return fallback;
            if (finished)
                return sum;
            const int value = envelope->values[index];
            if (envelope->relative)
                sum += value;
            if (index + 1 == envelope->release)
                index = envelope->loop;
            else if (index + 1 < static_cast<int>(envelope->values.size()))
                ++index;
            else if (envelope->loop >= 0 && envelope->release < 0)
                index = envelope->loop;
            else if (envelope->relative)
                finished = true;
            return envelope->relative ? sum : value;
        }
    };

    struct VoiceFrame {
        int timer = 0;
        int volume = 0;
        int duty = 0;
        bool attack = false;
        bool noteOn = false;
    };

    inline int noteTimer(int pitch)
    {
        const double frequency = 440 * std::exp2((pitch - 69) / 12.0);
        return static_cast<int>(std::lround(cpuClock / (16 * frequency) - 1));
    }

    struct ToneSequencer {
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
        bool pitchSuppressed = false;
        std::int64_t releaseAt = -1;
        int slideOffset = 0;
        int slideStep = 0;
        bool attack = false;
        bool noteOn = false;

        void apply(const Song& song, const Fields& event, std::int64_t frame, ApuVoice voice)
        {
            volume = number(event, "Volume", volume);
            duty = number(event, "DutyCycle", duty);
            finePitch = number(event, "FinePitch", finePitch);
            if (event.contains("VibratoSpeed") || event.contains("VibratoDepth"))
            {
                vibratoSpeed = number(event, "VibratoSpeed", vibratoSpeed);
                vibratoDepth = number(event, "VibratoDepth", vibratoDepth);
                if (vibratoSpeed < 0 || vibratoSpeed > 12 || vibratoDepth < 0 || vibratoDepth > 15)
                    throw std::runtime_error("Invalid vibrato");
                vibratoPhase = 0;
                pitchSuppressed = true;
            }
            if (!event.contains("Value"))
                return;
            if (event.at("Value") == "Stop") {
                until = frame;
                releaseAt = -1;
                return;
            }
            if (event.at("Value") == "Release")
            {
                releaseAt = frame;
                return;
            }
            attack = frame > until || !event.contains("Attack") || event.at("Attack") != "False";
            noteOn = true;
            note = semitone(event.at("Value"));
            const int duration = number(event, "Duration", 1);
            const int release = number(event, "Release");
            until = frame + duration;
            releaseAt = release > 0 && release < duration ? frame + release : -1;
            slideOffset = slideStep = 0;
            if (const auto target = event.find("SlideTarget"); target != event.end())
            {
                const int targetNote = semitone(target->second);
                slideOffset = voice == ApuVoice::Noise ? (note - targetNote) * 16 :
                    (noteTimer(note) - noteTimer(targetNote)) * 2;
                const auto magnitude = std::abs(slideOffset);
                const int step = magnitude == 0 ? 0 :
                    std::min(127, 1 + (magnitude - 1) / std::max(1, duration));
                slideStep = slideOffset < 0 ? step : -step;
                note = targetNote;
            }
            const auto& nextInstrument = event.at("Instrument");
            if (attack || instrument != nextInstrument) {
                vibratoPhase = 0;
                pitchSuppressed = vibratoDepth != 0;
                envelopes.clear();
                instrument = nextInstrument;
                for (const auto& [type, envelope] : song.instruments.at(instrument))
                    envelopes.emplace(type, EnvelopeCursor{&envelope});
            }
        }

        VoiceFrame tick(std::int64_t frame, ApuVoice voice)
        {
            VoiceFrame result;
            result.attack = std::exchange(attack, false);
            result.noteOn = std::exchange(noteOn, false);
            if (frame >= until)
                return result;
            if (frame == releaseAt)
                envelopes["Volume"].release();
            if (slideStep != 0)
                slideOffset = slideStep < 0 ? std::max(0, slideOffset + slideStep) :
                    std::min(0, slideOffset + slideStep);
            const int pitch = note + envelopes["Arpeggio"].next(0);
            int pitchEnvelope = 0;
            if (vibratoSpeed != 0 && vibratoDepth != 0)
            {
                constexpr std::array periods{0, 64, 32, 21, 16, 13, 11, 9, 8, 7, 6, 5, 4};
                constexpr std::array amplitudes{0, 1, 2, 3, 4, 6, 9, 11, 13, 16, 21, 29, 43, 63, 95, 127};
                const int period = periods[vibratoSpeed];
                pitchEnvelope = static_cast<int>(std::round(-std::sin(2 * std::numbers::pi * vibratoPhase / period) *
                    amplitudes[vibratoDepth]));
                vibratoPhase = (vibratoPhase + 1) % period;
            }
            else if (!pitchSuppressed)
                pitchEnvelope = envelopes["Pitch"].next(0);
            if (voice == ApuVoice::Noise)
            {
                // TXT C0 is FamiStudio note 1, 23 below our semitone numbering.
                result.timer = 15 - ((pitch - 23 + (slideOffset >> 4)) & 15);
            }
            else
            {
                // FamiStudio uses the pulse period table for triangle, which plays an octave lower.
                result.timer = noteTimer(pitch) + pitchEnvelope + finePitch + (slideOffset >> 1);
            }
            const int envelopeVolume = std::clamp(envelopes["Volume"].next(15), 0, 15);
            const int channelVolume = std::clamp(volume, 0, 15);
            if (envelopeVolume > 0 && channelVolume > 0)
                result.volume = std::max(1, envelopeVolume * channelVolume / 15);
            result.duty = std::clamp(envelopes["DutyCycle"].next(duty), 0, 3);
            return result;
        }
    };

    inline std::int64_t sampleAt(std::int64_t frame, int outputRate = sampleRate)
    {
        constexpr double frameRate = cpuClock / (341 * 262.0 / 3);
        return std::llround(static_cast<double>(frame) * outputRate / frameRate);
    }

    class ApuTrack
    {
    public:
        ApuTrack(const Song& song, ApuVoice voice, bool preservePulsePhase = false,
            int pulseSampleRate = sampleRate)
            : _song(song), _voice(voice), _preservePulsePhase(preservePulsePhase),
              _outputRate(voice == ApuVoice::Pulse1 || voice == ApuVoice::Pulse2 ? pulseSampleRate : sampleRate)
        {
            auto eventTable = std::make_shared<EventTable>(song.slots);
            const auto& channel = song.channels.at(ToIndex(voice));
            for (const auto& [slot, name] : channel.instances)
            {
                auto& events = eventTable->at(slot);
                for (const auto& event : channel.patterns.at(name))
                {
                    const int row = number(event, "Time", -1);
                    if (row < 0 || row >= song.slotFrames[slot])
                        throw std::runtime_error("Invalid APU event time");
                    if (_voice == ApuVoice::Dpcm)
                        applyDpcm(event, 0);
                    else
                    {
                        ToneSequencer validator;
                        validator.apply(song, event, 0, _voice);
                    }
                    events.emplace(row, &event);
                }
            }
            _events = std::move(eventTable);
            _dpcm = {};
            _dpcmUntil = 0;
        }

        VoiceFrame nextFrame()
        {
            if (_slot == _song.slots) return {};
            const auto [begin, end] = (*_events)[_slot].equal_range(_row);
            const auto events = std::ranges::subrange(begin, end);
            if (_voice == ApuVoice::Dpcm)
            {
                _state = {};
                if (_frame >= _dpcmUntil)
                    _dpcm.stop();
                for (const auto& event : events)
                    applyDpcm(*event.second, _frame);
            }
            else
            {
                for (const auto& event : events)
                    _sequencer.apply(_song, *event.second, _frame, _voice);
                _state = _sequencer.tick(_frame, _voice);
            }
            if (_state.attack && !_preservePulsePhase)
                _oscillator.resetPhase();
            _samplesLeft = static_cast<int>(sampleAt(_frame + 1, _outputRate) - sampleAt(_frame, _outputRate));
            ++_frame;
            if (++_row == _song.slotFrames[_slot])
            {
                _row = 0;
                if (++_slot == _song.slots && _song.loop >= 0)
                    _slot = _song.loop;
            }
            return _state;
        }

        void interrupt() { _waitForNote = true; }

        int nextLevel(bool seOwnsVoice = false)
        {
            if (seOwnsVoice) interrupt();
            if (_samplesLeft == 0)
            {
                if (_slot == _song.slots) return 0;
                nextFrame();
                if (!seOwnsVoice && _state.noteOn)
                    _waitForNote = false;
            }
            --_samplesLeft;
            const int level = oscillatorLevel();
            return _waitForNote ? 0 : level;
        }

        int slot() const { return _slot; }
        int row() const { return _row; }

    private:
        int oscillatorLevel()
        {
            if (_voice == ApuVoice::Triangle)
                return _triangle.nextLevel(_state.timer);
            if (_voice == ApuVoice::Noise)
                return _noise.nextLevel(_state.timer, _state.volume, (_state.duty & 1) != 0);
            if (_voice == ApuVoice::Dpcm)
                return _dpcm.nextLevel();
            return _oscillator.nextLevel(_state.timer, _state.volume, _state.duty, _outputRate);
        }

        void applyDpcm(const Fields& event, std::int64_t frame)
        {
            const int counter = number(event, "DeltaCounter", -1);
            if (counter < -1 || counter > 127)
                throw std::runtime_error("Invalid DPCM counter");
            if (counter >= 0)
                _dpcm.setLevel(counter);
            const auto note = event.find("Value");
            if (note == event.end()) return;
            if (note->second == "Stop")
            {
                _dpcm.stop();
                _dpcmUntil = frame;
                return;
            }
            const auto& mapping = _song.dpcmMappings.at(event.at("Instrument")).at(note->second);
            const bool attack = !event.contains("Attack") || event.at("Attack") != "False";
            if (counter < 0 && attack)
                _dpcm.setLevel(64);
            _dpcm.start(_song.dpcmSamples.at(mapping.sample), mapping.pitch, mapping.loop);
            _dpcmUntil = frame + number(event, "Duration", 1);
            _state.timer = mapping.pitch;
            _state.attack = true;
            _state.noteOn = true;
        }

        const Song& _song;
        ApuVoice _voice;
        const bool _preservePulsePhase;
        const int _outputRate;
        using EventTable = std::vector<std::multimap<int, const Fields*>>;
        std::shared_ptr<const EventTable> _events;
        ToneSequencer _sequencer;
        PulseOscillator _oscillator;
        TriangleOscillator _triangle;
        NoiseOscillator _noise;
        DpcmOscillator _dpcm;
        std::int64_t _dpcmUntil = 0;
        VoiceFrame _state;
        std::int64_t _frame = 0;
        int _slot = 0;
        int _row = 0;
        int _samplesLeft = 0;
        bool _waitForNote = false;
    };

    class ApuMix
    {
    public:
        explicit ApuMix(const Song& song)
            : _square1(song, ApuVoice::Pulse1), _square2(song, ApuVoice::Pulse2),
              _triangle(song, ApuVoice::Triangle), _noise(song, ApuVoice::Noise), _dpcm(song, ApuVoice::Dpcm) {}

        void interrupt(const std::array<bool, kApuVoiceCount>& owned)
        {
            if (owned[0]) _square1.interrupt();
            if (owned[1]) _square2.interrupt();
            if (owned[2]) _triangle.interrupt();
            if (owned[3]) _noise.interrupt();
            if (owned[4]) _dpcm.interrupt();
        }

        std::int16_t nextSample(const std::array<bool, kApuVoiceCount>& muted,
            const std::array<bool, kApuVoiceCount>& owned = {},
            const std::array<int, kApuVoiceCount>& seLevels = {})
        {
            const auto level = [&](ApuTrack& track, std::size_t voice) {
                const int bgm = track.nextLevel(owned[voice]);
                return muted[voice] ? 0 : owned[voice] ? seLevels[voice] : bgm;
            };
            const int pulse = level(_square1, 0) + level(_square2, 1);
            return _dac.sample(pulse, level(_triangle, 2), level(_noise, 3), level(_dpcm, 4));
        }

    private:
        ApuTrack _square1;
        ApuTrack _square2;
        ApuTrack _triangle;
        ApuTrack _noise;
        ApuTrack _dpcm;
        ApuDac _dac;
    };
}
