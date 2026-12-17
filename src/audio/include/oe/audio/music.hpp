#pragma once
// Plays the soundtrack a script asked for, at the intensity it asked for
// (docs/formats/audio.md "Music", docs/sim.md "Script camera and sound"). Game thread
// only, like Engine; it knows nothing of the simulation and works without a device.

#include "oe/audio/engine.hpp"
#include "oe/model/script_view.hpp"
#include "oe/model/sound.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace oe::audio {

class MusicPlayer {
public:
    // Opens a piece's file; null if it cannot be played.
    using Open = std::function<std::unique_ptr<model::SoundStream>(std::string_view file)>;

    MusicPlayer(Engine& engine, Open open, std::vector<model::Soundtrack> soundtracks);
    ~MusicPlayer();
    MusicPlayer(const MusicPlayer&) = delete;
    MusicPlayer& operator=(const MusicPlayer&) = delete;

    // Once per frame, after Engine::update(): what is wanted now; `dt` seconds since the
    // last call.
    void update(const model::ScriptAudio& wanted, float dt);

    // The piece that plays, or null.
    const model::MusicPiece* piece() const { return piece_; }
    VoiceId voice() const { return voice_; }

private:
    const model::MusicPiece* for_level(float level) const;
    const model::MusicPiece* by_id(std::string_view id) const;
    void start(const model::MusicPiece* piece, float at_seconds, float fade_in);
    void stop(float fade);

    Engine& engine_;
    Open open_;
    std::vector<model::Soundtrack> soundtracks_;
    const model::Soundtrack* track_ = nullptr;
    const model::MusicPiece* piece_ = nullptr;
    const model::MusicPiece* previous_ = nullptr;
    VoiceId voice_;
    std::uint32_t started_ = 0; // ScriptAudio::soundtrack_started last seen
    float level_ = 0;
    float played_ = 0;          // seconds of the current piece
    bool pending_ = false;      // the level changed and waits for the piece to end
};

} // namespace oe::audio
