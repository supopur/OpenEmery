#pragma once
// Sounds: decoded sample data and streams that decode on demand.
//
// Samples are signed 16-bit, interleaved by channel (left, right for stereo).
// Every source format is converted to this on decoding: 16 bits are what the
// original game's files have, and they halve the memory of float samples.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

// A sound decoded completely into memory (effects, ambience loops, voices).
struct SoundClip {
    std::uint32_t sample_rate = 0; // frames per second
    std::uint16_t channels = 0;    // 1 (mono) or 2 (stereo)
    std::vector<std::int16_t> samples; // frames() * channels values

    std::size_t frames() const noexcept { return channels ? samples.size() / channels : 0; }
    double seconds() const noexcept {
        return sample_rate ? static_cast<double>(frames()) / sample_rate : 0.0;
    }

    bool operator==(const SoundClip&) const = default;
};

// A sound decoded piece by piece (music). Used by one thread at a time.
class SoundStream {
public:
    virtual ~SoundStream() = default;

    virtual std::uint32_t sample_rate() const = 0;
    virtual std::uint16_t channels() const = 0;
    // Length in frames, or 0 if not known.
    virtual std::uint64_t frames() const = 0;

    // Decodes up to `frames` frames into `out` (frames * channels values) and
    // returns how many it wrote: fewer only at the end of the stream or on an error
    // (then error() says what went wrong).
    virtual std::size_t read(std::int16_t* out, std::size_t frames) = 0;
    // Starts again from the first frame; false if the stream cannot.
    virtual bool rewind() = 0;
    // Empty unless decoding failed.
    virtual const std::string& error() const = 0;
};

// The music of a mission or of free play (Audio/Soundtracks/soundtracks.xml). Each piece
// has an intensity level; scripts set the wanted one.
struct MusicTransition {
    float level = 0;        // the wanted level it answers
    bool fade_sync = false; // cross-fade in time, else start at once
    bool operator==(const MusicTransition&) const = default;
};

struct MusicPiece {
    std::string id;
    std::string file;
    float level = 0;
    std::string next; // an id, "prev", "2loop" or "stop"
    std::vector<MusicTransition> transitions;
    bool operator==(const MusicPiece&) const = default;
};

struct Soundtrack {
    std::string name;
    std::vector<MusicPiece> pieces;
    bool operator==(const Soundtrack&) const = default;
};

} // namespace oe::model
