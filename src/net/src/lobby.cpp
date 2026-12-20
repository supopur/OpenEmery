#include "oe/net/lobby.hpp"
#include "oe/core/text.hpp"
#include "oe/net/protocol.hpp"

#include <algorithm>

namespace oe::net {
namespace {
bool valid_name(const std::string& name) {
    return !name.empty() && name.size() <= 64 && text::is_valid_utf8(name) &&
           std::none_of(name.begin(), name.end(), [](unsigned char ch) { return ch < 32 || ch == 127; });
}
void refuse(Connection& link, const std::string& reason) {
    link.send(encode(ServerMessage{Refused{reason}}));
    link.close();
}
} // namespace

Lobby::Lobby(std::string host) : names_{std::move(host)} {}
Lobby::Lobby(Link host, const std::string& name) : host_(std::move(host)) {
    host_->send(encode(ClientMessage{Hello{kProtocolVersion, name, true}}));
}

void Lobby::accept(Link guest) {
    std::lock_guard lock(mutex_);
    if (connect_) {
        connect_(std::move(guest));
    } else if (started_ || waiting_.size() >= 12) {
        refuse(*guest, "the host has closed the lobby");
    } else {
        waiting_.push_back({std::move(guest), std::chrono::steady_clock::now() + std::chrono::seconds(10)});
    }
}
void Lobby::broadcast() {
    const auto bytes = encode(LobbyRoster{names_, started_});
    for (auto& guest : guests_)
        guest->send(bytes);
}
Result<void> Lobby::poll() {
    if (started_)
        return {};
    if (host_) {
        while (auto d = host_->receive()) {
            if (d->data.size() > 512)
                return make_error("invalid lobby message");
            auto message = decode_server(d->data);
            if (!message)
                return message.error();
            if (const auto* refused = std::get_if<Refused>(&*message))
                return make_error(refused->reason);
            auto* roster = std::get_if<LobbyRoster>(&*message);
            if (!roster || roster->names.size() > 4 ||
                (roster->names.size() < 2 && !(roster->start && roster->names.empty())) ||
                !std::all_of(roster->names.begin(), roster->names.end(), valid_name))
                return make_error("invalid lobby roster");
            names_ = std::move(roster->names);
            if (roster->start) {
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
        if (!guests_[i]->open() || guests_[i]->receive()) {
            guests_.erase(guests_.begin() + static_cast<std::ptrdiff_t>(i));
            names_.erase(names_.begin() + static_cast<std::ptrdiff_t>(i + 1));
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
        if (!hello || !hello->lobby || hello->protocol != kProtocolVersion || !valid_name(hello->name) ||
            link->peer_id().empty()) {
            refuse(*link, "invalid lobby hello");
        } else if (guests_.size() >= 3) {
            refuse(*link, "the game is full");
        } else if (std::any_of(guests_.begin(), guests_.end(),
                               [&](const auto& guest) { return guest->peer_id() == link->peer_id(); })) {
            refuse(*link, "this player is already connected");
        } else {
            names_.push_back(hello->name);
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
    started_ = true;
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
