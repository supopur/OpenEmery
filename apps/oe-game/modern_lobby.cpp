// The modern lobby and the question about differing files (multiplayer.cpp has the --legacy-ui ones).
#include "frontend.hpp"

#include <algorithm>
#include <cstdio>

namespace oe::game {
namespace {
using ui::Face;
using ui::HAlign;
using ui::Icon;
using ui::Look;
using ui::UiRect;
using ui::VAlign;
namespace color = ui::color;
} // namespace

bool modern_lobby(Frontend& front, net::Lobby& client, net::Lan& lan) {
    Game& game = front.game;
    auto& kit = front.kit;
    auto& internet = game.internet;
    std::string message, last_line;
    bool leave = false, details = false;
    double copied_until = 0;
    using Action = net::LobbyAction;
    const auto send = [&](Action action, sim::PlayerId target = sim::kNoPlayer, std::string text = {}) {
        client.request(net::LobbyRequest{action, target, std::move(text)});
    };
    const auto fail = [&](std::string why) {
        game.message = std::move(why);
        leave = true;
    };
    while (!game.quit && !leave) {
        if (auto result = client.poll(); !result) {
            fail(result.error().message);
            break;
        }
        if (client.started()) {
            break;
        }
        if (auto status = internet.update(); !status) {
            fail(status.error().message);
            break;
        }
        if (!front.begin()) {
            break;
        }
        const auto& room = client.room();
        const bool hosting = client.hosting();
        const float x0 = front.left(), x1 = front.right(), split = x1 - 520, top = 126;
        kit.fill(kit.screen(), color::kFront, 0);
        if (details) {
            kit.block(true);
        }
        leave = front.header(room.challenge ? "Challenge" : "Free play");
        std::string map = game.loading_map.substr(game.loading_map.find_last_of("/\\:") + 1);
        std::string about = map.substr(0, map.rfind('.'));
        if (!internet.route.empty()) {
            about += ", " + internet.route;
        }
        kit.text({x0 + 400, 44, x1 - 340, 88}, about, {.size = 20, .color = color::kInk2});
        if (internet.helper && hosting) {
            if (internet.published) {
                const bool copied = front.now() < copied_until;
                if (kit.button(copied ? "Copied" : "Copy code", {x1 - 160, 42, x1, 84})) {
                    front.gpu().set_clipboard(internet.code);
                    copied_until = front.now() + 2;
                }
            } else {
                kit.text({x1 - 340, 42, x1, 84},
                         internet.offline ? "Offline, trying again" : "Getting a code",
                         {.size = 19, .color = color::kInk2, .h = HAlign::Right});
            }
        }

        bool ready = false, all = true;
        sim::PlayerId kick = sim::kNoPlayer;
        float y = top;
        const std::size_t seats = std::max<std::size_t>(client.capacity(), room.names.size());
        for (std::size_t i = 0; i < seats; ++i) {
            const UiRect r{x0, y, split - 40, y + 72};
            y += 76;
            if (i >= room.names.size()) {
                kit.fill(r, ui::rgb(0x252c30, 120));
                kit.text({r.x0 + 24, r.y0, r.x1, r.y1}, "Free seat", {.size = 20, .color = color::kDim});
                continue;
            }
            const sim::PlayerId id{static_cast<std::uint32_t>(i + 1)};
            const bool me = id.value == room.seat;
            const bool set = room.ready[i] != 0;
            ready = me ? set : ready;
            all = all && set;
            kit.push_id(i);
            kit.fill(r, color::kPanel);
            const float name_end = r.x1 - (hosting ? 440.0f : 330.0f);
            kit.text({r.x0 + 24, r.y0 + 10, name_end, r.y0 + 40}, room.names[i],
                     {.size = 23, .face = Face::Strong});
            kit.text({r.x0 + 24, r.y0 + 38, name_end, r.y0 + 62},
                     id == sim::kHostPlayer ? "Host"
                     : me                   ? "You"
                                            : "Player",
                     {.size = 17, .color = color::kInk2});
            const auto team = room.teams[i];
            const std::string side = team ? "Team " + std::to_string(team) : "On their own";
            const UiRect at{name_end + 10, r.y0 + 16, name_end + 170, r.y1 - 16};
            if (hosting) {
                if (const int by = kit.stepper("team", at, team ? side : "Solo")) {
                    const int n = client.capacity() + 1;
                    if (auto result = client.set_team(id, static_cast<std::uint8_t>((team + by + n) % n));
                        !result) {
                        message = result.error().message;
                    }
                    all = false;
                }
                if (at.contains(kit.mouse_x(), kit.mouse_y())) {
                    kit.tip(at, "Shared units");
                }
            } else {
                kit.text(at, side, {.size = 20, .color = color::kInk2});
            }
            kit.text({at.x1 + 20, r.y0, at.x1 + 140, r.y1}, set ? "Ready" : "Not ready",
                     {.size = 20, .color = set ? color::kGood : color::kInk2});
            if (hosting && !me && kit.button("Kick", {r.x1 - 96, r.y0 + 16, r.x1 - 16, r.y1 - 16})) {
                kick = id;
            }
            kit.pop_id();
        }
        if (kick != sim::kNoPlayer) {
            send(Action::Kick, kick);
        }

        // Chat, the refused guests first.
        const UiRect chat{split, top, x1, front.bottom()};
        kit.fill(chat, color::kPanel);
        const UiRect said{chat.x0 + 20, chat.y0 + 16, chat.x1 - 12, chat.y1 - 72};
        const float dy = kit.begin_scroll("chat", said);
        float cy = said.y0;
        const auto line = [&](const std::string& text, std::uint32_t ink) {
            cy += kit.text({said.x0, cy + dy, said.x1 - 16, cy + dy + 1000}, text,
                           {.size = 19, .color = ink, .v = VAlign::Top, .wrap = true}) +
                  6;
        };
        if (hosting) {
            for (const auto& notice : lan.mismatches()) {
                line(notice.address + (notice.admitted ? ": joined with different game files"
                                                       : ": refused, game files differ"),
                     color::kSignal);
            }
        }
        for (const auto& text : room.chat) {
            line(text, color::kInk);
        }
        kit.end_scroll(cy);
        if (!room.chat.empty() && last_line != room.chat.back()) {
            last_line = room.chat.back();
            kit.scroll_to_end("chat");
        }
        const float fy = chat.y1 - 58;
        const bool entered =
            kit.field("message", {chat.x0 + 16, fy, chat.x1 - 112, fy + 42}, message, "Message", 256);
        if ((kit.button("Send", {chat.x1 - 104, fy, chat.x1 - 16, fy + 42}, Look::Plain, !message.empty()) ||
             entered) &&
            !message.empty()) {
            send(Action::Chat, sim::kNoPlayer, message);
            message.clear();
            kit.focus_field("message");
        }

        float x = x0;
        if (hosting) {
            if (kit.button("Start", front.footer_button(x, 170), Look::Main,
                           all && (!internet.helper || internet.published))) {
                if (auto start = client.start(); !start) {
                    fail(start.error().message);
                } else if (internet.helper) {
                    if (auto sent = internet.helper->send({"started"}); !sent) {
                        std::fprintf(stderr, "Directory: %s\n", sent.error().message.c_str());
                    }
                }
            }
            if (kit.button("Host details", front.footer_button(x, 170))) {
                details = true;
            }
            if (!all) {
                kit.text({x + 12, kit.height() - 86, x + 500, kit.height() - 36},
                         "Waiting until everyone is ready", {.size = 19, .color = color::kInk2});
            }
        } else if (kit.button(ready ? "Not ready" : "Ready", front.footer_button(x, 170),
                              ready ? Look::Plain : Look::Main, !room.names.empty())) {
            send(ready ? Action::Wait : Action::Ready);
        }

        if (details) {
            kit.block(false);
            kit.fill(kit.screen(), ui::rgb(0x0b0e10, 190), 0);
            const auto guests = lan.guests();
            const float w = 760, h = 340 + 50 * static_cast<float>(guests.size());
            const float px = (kit.width() - w) * 0.5f, py = std::max(20.0f, (kit.height() - h) * 0.5f);
            kit.fill({px, py, px + w, py + h}, color::kPanel);
            const float in = px + 36, out = px + w - 36;
            kit.text({in, py + 26, out, py + 76}, "Host details", {.size = 40, .face = Face::Title});
            bool admit = lan.allow_mismatch();
            kit.text({in, py + 96, out - 70, py + 128}, "Let in players with different game files",
                     {.size = 20});
            if (kit.toggle("admit", {out - 54, py + 98, out, py + 126}, admit)) {
                lan.set_allow_mismatch(admit);
            }
            kit.text({in, py + 146, out, py + 172}, "Your pin, for players who want to be sure it is you",
                     {.size = 18, .color = color::kInk2});
            kit.text({in, py + 174, out - 130, py + 210}, lan.fingerprint(), {.size = 18});
            if (kit.button("Copy", {out - 110, py + 172, out, py + 212})) {
                front.gpu().set_clipboard(lan.fingerprint());
            }
            float gy = py + 232;
            for (const auto& ip : guests) {
                kit.push_id(ip);
                kit.text({in, gy, out - 130, gy + 40}, ip, {.size = 20});
                if (kit.button("Ban", {out - 110, gy, out, gy + 40})) {
                    (void)lan.ban(ip);
                }
                kit.pop_id();
                gy += 50;
            }
            if (kit.button("Close", {in, py + h - 76, in + 140, py + h - 28}, Look::Main) || kit.escape()) {
                details = false;
            }
        }
        front.end();
    }
    if (!game.quit && !leave) {
        internet.start_drain();
    }
    return !game.quit && !leave;
}

bool modern_confirm(Frontend& front, const std::string& reason) {
    while (front.begin()) {
        front.kit.fill(front.kit.screen(), color::kFront, 0);
        const int answer = front.question("Game files differ", reason + "\n\nUnits and maps may not match.",
                                          "Join anyway", "Cancel");
        front.end();
        if (answer >= 0) {
            return answer == 1;
        }
    }
    return false;
}

} // namespace oe::game
