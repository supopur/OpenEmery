#pragma once
// Sound file codecs: WAV (RIFF/WAVE) and Ogg Vorbis <-> model::SoundClip /
// model::SoundStream. These are common formats, not specific to the original game:
// its .wav effects and .ogg soundtracks use them unchanged (docs/formats/audio.md).
//
// Every decoder is bounds-checked and returns an error for damaged or unsupported
// files; none of them reads past its input.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/sound.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace oe::codec::audio {

enum class SoundFormat : std::uint8_t { Unknown, Wav, OggVorbis };

// By magic bytes: "RIFF....WAVE" or "OggS".
SoundFormat detect_sound_format(ByteView data) noexcept;

struct SoundInfo {
    SoundFormat format = SoundFormat::Unknown;
    std::string encoding; // e.g. "PCM 16-bit", "IEEE float 32-bit", "Vorbis"
    std::uint32_t sample_rate = 0;
    std::uint16_t channels = 0;
    std::uint64_t frames = 0;
};

// Reads only the headers (for Vorbis, the first and last page).
Result<SoundInfo> probe_sound(ByteView data);

// Decodes a whole file. Mono and stereo are supported; other channel counts,
// compressed WAV encodings (ADPCM and others) and Ogg Opus are errors.
Result<model::SoundClip> read_sound(ByteView data);

// Opens a stream that decodes on demand. The stream keeps `data` alive. Vorbis
// decodes incrementally; a WAV is decoded when opened and played from memory.
Result<std::unique_ptr<model::SoundStream>> open_sound_stream(std::shared_ptr<const Bytes> data);

// A model::SoundStream over a decoded clip (tests, and WAV music).
std::unique_ptr<model::SoundStream> make_clip_stream(model::SoundClip clip);

// WAV, format by format.
Result<SoundInfo> probe_wav(ByteView data);
Result<model::SoundClip> read_wav(ByteView data);
// Writes a canonical 16-bit PCM WAV file (fmt and data chunks only).
Bytes write_wav(const model::SoundClip& clip);

// Ogg Vorbis.
Result<SoundInfo> probe_vorbis(ByteView data);
Result<model::SoundClip> read_vorbis(ByteView data);
Result<std::unique_ptr<model::SoundStream>> open_vorbis_stream(std::shared_ptr<const Bytes> data);

} // namespace oe::codec::audio
