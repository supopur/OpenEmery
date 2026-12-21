#include "oe/net/lobby.hpp"
#include "oe/core/text.hpp"
#include "oe/net/protocol.hpp"

#include <algorithm>

namespace oe::net {
namespace {
bool valid_text(const std::string& name, std::size_t max = 64) {
    return !name.empty() && name.size() <= max && text::is_valid_utf8(name) &&
           std::none_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; });
}
void refuse(Connection& link, const std::string& reason) {
    link.send(encode(ServerMessage{Refused{reason}}));
    link.close();
}
} // namespace

Lobby::Lobby(std::string host, bool challenge, bool require_ready, std::uint8_t capacity)
    : capacity_(std::clamp<std::uint8_t>(capacity, 1, kMaxLobbySeats)), require_ready_(require_ready) {
    room_.names.push_back(std::move(host));
    room_.ready.push_back(1);
    room_.teams.push_back(0);
    room_.challenge = challenge;
    next_chat_.emplace_back();
}
Lobby::Lobby(Link host, const std::string& name, std::uint8_t capacity)
    : host_(std::move(host)), capacity_(std::clamp<std::uint8_t>(capacity, 1, kMaxLobbySeats)) {
    host_->send(encode(ClientMessage{Hello{kProtocolVersion, name, true}}));
}

void Lobby::accept(Link guest) {
    std::lock_guard lock(mutex_);
    if (connect_) {
        connect_(std::move(guest));
    } else if (started_ || waiting_.size() >= std::max<std::size_t>(12, capacity_)) {
        refuse(*guest, "the host has closed the lobby");
    } else {
        waiting_.push_back({std::move(guest), std::chrono::steady_clock::now() + std::chrono::seconds(10)});
    }
}
void Lobby::broadcast() {
    for (std::size_t i = 0; i < guests_.size(); ++i) {
        room_.seat = static_cast<std::uint8_t>(i + 2);
        guests_[i]->send(encode(room_));
    }
    room_.seat = 1;
}
void Lobby::remove(std::size_t index) {
    guests_.erase(guests_.begin() + static_cast<std::ptrdiff_t>(index - 1));
    const auto n = static_cast<std::ptrdiff_t>(index);
    room_.names.erase(room_.names.begin() + n);
    room_.ready.erase(room_.ready.begin() + n);
    room_.teams.erase(room_.teams.begin() + n);
    next_chat_.erase(next_chat_.begin() + n);
}
bool Lobby::apply(std::size_t index, const LobbyRequest& request) {
    switch (request.action) {
    case LobbyAction::Wait:
    case LobbyAction::Ready: {
        if (request.action == LobbyAction::Ready && request.team_revision != room_.team_revision)
            return false;
        const std::uint8_t ready = (index == 0 || request.action == LobbyAction::Ready) ? 1 : 0;
        if (room_.ready[index] == ready)
            return false;
        room_.ready[index] = ready;
        return true;
    }
    case LobbyAction::Chat: {
        const auto now = std::chrono::steady_clock::now();
        if (now < next_chat_[index] || !valid_text(request.text, 256))
            return false;
        next_chat_[index] = now + std::chrono::milliseconds(400);
        if (room_.chat.size() == 24)
            room_.chat.erase(room_.chat.begin());
        room_.chat.push_back(room_.names[index] + ": " + request.text);
        return true;
    }
    case LobbyAction::Kick:
        if (!index && request.target.value >= 2 && request.target.value <= room_.names.size()) {
            refuse(*guests_[request.target.value - 2], "removed from the lobby by the host");
            remove(request.target.value - 1);
            return true;
        }
        break;
    case LobbyAction::Start:
        break; // Start is a local host operation only.
    }
    return false;
}
Result<void> Lobby::set_team(sim::PlayerId seat, std::uint8_t team) {
    if (!hosting() || started_)
        return make_error("only a waiting host can assign control teams");
    if (seat.value == 0 || seat.value > room_.teams.size() || team > capacity_)
        return make_error("invalid seat or control team");
    auto& current = room_.teams[seat.value - 1];
    if (current != team) {
        current = team;
        ++room_.team_revision;
        std::fill(room_.ready.begin() + 1, room_.ready.end(), 0);
        broadcast();
    }
    return {};
}
void Lobby::request(LobbyRequest request) {
    request.team_revision = room_.team_revision;
    if (started_)
        return;
    if (host_)
        host_->send(encode(std::move(request)));
    else if (apply(0, request))
        broadcast();
}
Result<void> Lobby::poll() {
    if (started_)
        return {};
    if (host_) {
        while (auto d = host_->receive()) {
            // 24 chat lines of up to 322 bytes plus 16 player names and roster fields.
            if (d->data.size() > 10240)
                return make_error("invalid lobby message");
            auto message = decode_server(d->data);
            if (!message)
                return message.error();
            if (const auto* refused = std::get_if<Refused>(&*message))
                return make_error(refused->reason);
            auto* roster = std::get_if<LobbyRoster>(&*message);
            if (!roster || roster->names.size() > capacity_ ||
                (roster->names.size() < 2 && !(roster->start && roster->names.empty())) ||
                roster->teams.size() != roster->names.size() ||
                std::any_of(roster->teams.begin(), roster->teams.end(),
                            [this](auto team) { return team > capacity_; }) ||
                roster->ready.size() != roster->names.size() || roster->chat.size() > 24 ||
                (!roster->names.empty() && (roster->seat < 2 || roster->seat > roster->names.size())) ||
                !std::all_of(roster->names.begin(), roster->names.end(),
                             [](const auto& n) { return valid_text(n); }) ||
                !std::all_of(roster->chat.begin(), roster->chat.end(),
                             [](const auto& line) { return valid_text(line, 322); }))
                return make_error("invalid lobby roster");
            room_ = std::move(*roster);
            if (room_.start) {
                started_ = true;
                break;
            }
        }
        if (!host_->open())
            return make_error("host closed the lobby");
        return {};
    }
    std::lock_guard lock(mutex_);
    bool changed = false;
    for (std::size_t i = guests_.size(); i-- > 0;) {
        auto& guest = guests_[i];
        for (unsigned n = 0; n < 8 && guest->open(); ++n) {
            auto d = guest->receive();
            if (!d)
                break;
            auto msg = decode_client(d->data);
            auto* action = msg ? std::get_if<LobbyRequest>(&*msg) : nullptr;
            if (!action) {
                guest->close();
                break;
            }
            changed |= apply(i + 1, *action);
        }
        if (!guest->open()) {
            remove(i + 1);
            changed = true;
        }
    }
    std::erase_if(waiting_, [&](Pending& pending) {
        auto& link = pending.link;
        if (!link->open() || std::chrono::steady_clock::now() > pending.deadline)
            return true;
        auto d = link->receive();
        if (!d)
            return false;
        if (d->data.size() > 128)
            return true;
        const auto m = decode_client(d->data);
        const auto* hello = m ? std::get_if<Hello>(&*m) : nullptr;
        if (!hello || !hello->lobby || hello->protocol != kProtocolVersion || !valid_text(hello->name) ||
            link->peer_id().empty()) {
            refuse(*link, "invalid lobby hello");
        } else if (room_.names.size() >= capacity_) {
            refuse(*link, "the game is full");
        } else if (std::any_of(guests_.begin(), guests_.end(),
                               [&](const auto& guest) { return guest->peer_id() == link->peer_id(); })) {
            refuse(*link, "this player is already connected");
        } else {
            room_.names.push_back(hello->name);
            room_.ready.push_back(0);
            room_.teams.push_back(0);
            next_chat_.emplace_back();
            guests_.push_back(std::move(link));
            changed = true;
        }
        return true;
    });
    if (changed)
        broadcast();
    return {};
}
Result<void> Lobby::start() {
    std::lock_guard lock(mutex_);
    if (!hosting() || started_)
        return make_error("only a waiting host can start the game");
    if (std::any_of(guests_.begin(), guests_.end(), [](const auto& guest) { return !guest->open(); })) {
        return make_error("a player left before launch");
    }
    if (require_ready_ && std::find(room_.ready.begin(), room_.ready.end(), 0) != room_.ready.end())
        return make_error("waiting for all players to be ready");
    room_.start = started_ = true;
    waiting_.clear();
    broadcast();
    return {};
}
std::vector<std::string> Lobby::identities() const {
    std::vector<std::string> ids;
    for (const auto& guest : guests_)
        ids.push_back(guest->peer_id());
    return ids;
}
void Lobby::handoff(std::function<void(Link)> connect) {
    std::lock_guard lock(mutex_);
    connect_ = std::move(connect);
    for (auto& guest : guests_)
        connect_(std::move(guest));
    guests_.clear();
}
Lobby::Link Lobby::take_host() {
    host_->loading();
    return std::move(host_);
}
} // namespace oe::net
