#include "oe/net/client.hpp"

#include <algorithm>

namespace oe::net {

GameClient::GameClient(std::unique_ptr<Connection> connection, std::string name)
    : connection_(std::move(connection)) {
    send(Hello{kProtocolVersion, std::move(name)});
}

void GameClient::send(const ClientMessage& message) {
    connection_->send(encode(message));
}

Result<void> GameClient::update() {
    while (failed_.empty()) {
        auto delivery = connection_->receive();
        if (!delivery) {
            if (!connection_->open()) {
                failed_ = "the server closed the connection";
            }
            break;
        }
        if (auto handled = handle(*delivery); !handled) {
            failed_ = handled.error().message;
            connection_->close();
        }
    }
    if (!failed_.empty()) {
        return make_error(failed_);
    }
    return {};
}

std::shared_ptr<sim::Snapshot> GameClient::free_snapshot() {
    // A pooled snapshot nobody else holds (not the latest two, not a reader's copy).
    for (auto& s : pool_) {
        if (s.use_count() == 1) {
            return s;
        }
    }
    pool_.push_back(std::make_shared<sim::Snapshot>());
    return pool_.back();
}

Result<void> GameClient::handle(Delivery& delivery) {
    bytes_received_ += delivery.data.size();
    auto message = decode_server(delivery.data);
    if (!message) {
        return message.error();
    }
    if (auto* welcome = std::get_if<Welcome>(&*message)) {
        if (welcome->protocol != kProtocolVersion) {
            return make_error("the server speaks protocol " + std::to_string(welcome->protocol));
        }
        welcome_ = std::move(*welcome);
        welcomed_ = true;
    } else if (auto* refused = std::get_if<Refused>(&*message)) {
        return make_error("refused: " + refused->reason);
    } else if (auto* state = std::get_if<State>(&*message)) {
        if (!welcomed_ || (!state->full && !joined_)) {
            return make_error("state before the join");
        }
        auto snapshot = free_snapshot();
        if (latest_ && !state->full) {
            *snapshot = *latest_;
        }
        // The shared state's snapshot is the one being made.
        std::swap(state_.snapshot, *snapshot);
        auto applied = read_state(state->payload, state->full, state_, navigator_, &changed_);
        std::swap(state_.snapshot, *snapshot);
        if (!applied) {
            return applied.error();
        }
        previous_ = latest_ && !state->full ? std::move(latest_) : snapshot;
        latest_ = std::move(snapshot);
        latest_time_ = delivery.arrived;
        paused_ = state->paused;
        time_scale_ = state->time_scale;
        stats_ = state->stats;
        joined_ = true;
    } else if (auto* bar = std::get_if<CommandBar>(&*message)) {
        bar_ = std::move(*bar);
        ++bar_serial_;
    } else if (auto* pointer = std::get_if<Pointer>(&*message)) {
        pointer_ = std::move(*pointer);
        ++pointer_serial_;
    } else if (auto* done = std::get_if<OrderDone>(&*message)) {
        orders_.push_back(std::move(*done));
    } else if (auto* squad = std::get_if<SquadSpawned>(&*message)) {
        squad_ = std::move(*squad);
    } else if (auto* details = std::get_if<Details>(&*message)) {
        details_ = std::move(*details);
    }
    return {};
}

GameClient::View GameClient::view() const {
    View v;
    v.previous = previous_;
    v.latest = latest_;
    if (!latest_) {
        return v;
    }
    const float speed = latest_->game_speed;
    if (!paused_ && speed > 0) {
        const double period = 1.0 / (welcome_.tick_rate * time_scale_ * std::max(speed, 0.01f));
        const double since =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - latest_time_).count();
        v.alpha = static_cast<float>(std::clamp(since / period, 0.0, 1.0));
    }
    return v;
}

const WorldObject* GameClient::object(sim::ObjectId id) const {
    const ObjectList& list = *state_.objects;
    const auto it = std::lower_bound(list.begin(), list.end(), id,
                                     [](const WorldObject& o, sim::ObjectId v) { return o.id < v; });
    return it != list.end() && it->id == id ? &*it : nullptr;
}

} // namespace oe::net
