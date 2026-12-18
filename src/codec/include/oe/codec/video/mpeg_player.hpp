#pragma once
// Plays one MPEG-1 clip off the caller's thread (D-137): a worker reads the file, opens the video and
// the sound, then decodes pictures a few ahead into a ring of buffers that it made when the clip
// opened. The caller (the frame loop) asks each frame for the picture due at its clock and copies it
// on (to a texture); it never waits for the decoder and nothing is allocated per picture.
//
// The sound is decoded by the audio engine's own streaming thread: take_audio() hands the stream over
// once the clip is ready, and the caller starts the voice and its picture clock in the same frame.

#include "oe/codec/video/mpeg.hpp"
#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/sound.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace oe::codec::video {

class MpegPlayer {
  public:
    // Reads the clip's bytes; called once, on the player's thread.
    using Reader = std::function<Result<Bytes>()>;

    // Pictures decoded ahead of the one shown (at least 2).
    static constexpr int kDefaultAhead = 4;

    // Starts the worker. `with_audio`: also open the clip's sound (a clip without sound plays silent).
    MpegPlayer(Reader read, bool with_audio, int ahead = kDefaultAhead);
    // Stops and joins the worker (it finishes the picture it decodes: milliseconds at most).
    ~MpegPlayer();
    MpegPlayer(const MpegPlayer&) = delete;
    MpegPlayer& operator=(const MpegPlayer&) = delete;

    enum class State : std::uint8_t { Opening, Ready, Failed };
    State state() const { return state_.load(std::memory_order_acquire); }
    // Why it failed (state() is Failed).
    std::string error() const;

    // Ready only.
    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    double frame_rate() const { return frame_rate_; }
    double duration() const { return duration_; } // seconds; 0 if not known
    // The clip's sound, once (null after the first call, without sound or before Ready).
    std::unique_ptr<model::SoundStream> take_audio();

    // The newest picture due at `seconds` on the clip's clock (0: its first picture). `rgba` is
    // width() * height() * 4 bytes and stays valid until the next call; `number` counts the
    // pictures from 0, so the caller uploads a picture only when it changed. Null before the first
    // picture is decoded.
    struct Picture {
        const std::uint8_t* rgba = nullptr;
        std::uint64_t number = 0;
    };
    Picture picture(double seconds);
    // The video has ended at `seconds`: the last picture was decoded and its time is over, or the
    // clip failed.
    bool finished(double seconds) const;

  private:
    void run(Reader read, bool with_audio);
    bool open(Reader& read, bool with_audio);

    struct Slot {
        std::vector<std::uint8_t> rgba;
        double time = 0;
    };

    std::atomic<State> state_{State::Opening};
    std::uint32_t width_ = 0, height_ = 0; // written before state_ becomes Ready
    double frame_rate_ = 25, duration_ = 0;
    std::unique_ptr<MpegVideo> video_;           // the worker's
    std::unique_ptr<model::SoundStream> audio_;  // until taken

    mutable std::mutex mutex_;
    std::condition_variable wake_; // the worker waits for a free slot or the end
    std::vector<Slot> slots_;      // made when the clip opens
    std::uint64_t produced_ = 0;   // pictures decoded (slot = number % size)
    std::uint64_t base_ = 0;       // the oldest picture still needed (the one shown)
    bool shown_any_ = false;
    bool ended_ = false;           // the worker decoded the last picture
    bool stop_ = false;
    double last_time_ = 0;         // time of the last picture decoded
    std::string error_;
    int ahead_ = kDefaultAhead;

    std::thread worker_; // last: started when everything else exists
};

} // namespace oe::codec::video
