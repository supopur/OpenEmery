// Text scripts write for the players: the message ticker and the hint window. State of the
// simulation (oe/sim/sounds.hpp); views show it. The scripts pass the name of a text table
// entry as often as plain text; the text is looked up here (api/texts.hpp), so views never
// see a name.
#include "api/bridge.hpp"
#include "api/texts.hpp"

#include "legacy_api.hpp"

#include <cmath>
#include <string>
#include <string_view>

namespace oe::legacy_api {
namespace {

// Commands carry at most 4096 bytes of text; cut on a UTF-8 character boundary.
std::string clipped(const std::string& text) {
    std::string_view s = text;
    constexpr std::size_t kMax = 4000;
    if (s.size() > kMax) {
        std::size_t n = kMax;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xc0) == 0x80) {
            --n;
        }
        s = s.substr(0, n);
    }
    return std::string(s);
}

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

void show(sim::MessageKind kind, sim::ObjectId object, const char* text, float duration, float r, float g,
          float b) {
    if (!bridge::simulation() || !text || !*text) {
        return;
    }
    // A file name with no text (a caller's video) shows nothing.
    const std::string shown = texts::resolve(text);
    if (!shown.empty()) {
        bridge::execute(sim::cmd::ShowMessage{kind, object, clipped(shown), finite_or(duration, -1),
                                              {finite_or(r, 1), finite_or(g, 1), finite_or(b, 1)}});
    }
}

} // namespace

void Audio::PlayVideo(const char* path) {
    if (bridge::simulation() && path && *path && std::string_view(path).size() <= 4000) {
        bridge::execute(sim::cmd::ShowMessage{sim::MessageKind::Video, sim::kNoObject, path, -1, {1, 1, 1}});
    }
}

void Game::CloseHelpTextWindow() {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::ShowMessage{sim::MessageKind::HintWindow, sim::kNoObject, {}, 0, {1, 1, 1}});
    }
}

void Game::ShowHelpTextWindow(const char* text, float duration) {
    show(sim::MessageKind::HintWindow, sim::kNoObject, text, duration, 1, 1, 1);
}

// The same window; no script of the corpora uses it (**unknown** how it differs).
void Game::ShowHelpText(const char* text, float duration) { Game::ShowHelpTextWindow(text, duration); }

void ScriptInterface::ShowMessageTickerTextForAll(const char* text, float r, float g, float b) {
    show(sim::MessageKind::Ticker, sim::kNoObject, text, -1, r, g, b);
}

void ScriptInterface::ShowMessageTickerTextForSinglePlayer(const GameObject* of, const char* text, float r, float g,
                                                           float b) {
    const sim::ObjectId object = bridge::valid_ptr(of) ? bridge::as_object(*of) : sim::kNoObject;
    if (object) { // for no one without an object
        show(sim::MessageKind::Ticker, object, text, -1, r, g, b);
    }
}

} // namespace oe::legacy_api
