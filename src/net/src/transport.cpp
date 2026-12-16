#include "oe/net/transport.hpp"

#include <array>
#include <deque>
#include <mutex>

namespace oe::net {
namespace {

struct Pipe {
    std::mutex mutex;
    std::array<std::deque<Delivery>, 2> queues; // [i]: sent by end i
    bool open = true;
};

class LocalConnection final : public Connection {
  public:
    LocalConnection(std::shared_ptr<Pipe> pipe, std::size_t end) : pipe_(std::move(pipe)), end_(end) {}
    ~LocalConnection() override { LocalConnection::close(); }

    bool send(Bytes message) override {
        std::lock_guard lock(pipe_->mutex);
        if (!pipe_->open) {
            return false;
        }
        pipe_->queues[end_].push_back({std::move(message), std::chrono::steady_clock::now()});
        return true;
    }
    std::optional<Delivery> receive() override {
        std::lock_guard lock(pipe_->mutex);
        auto& queue = pipe_->queues[1 - end_];
        if (queue.empty()) {
            return std::nullopt;
        }
        Delivery out = std::move(queue.front());
        queue.pop_front();
        return out;
    }
    std::size_t unread() const override {
        std::lock_guard lock(pipe_->mutex);
        return pipe_->queues[end_].size();
    }
    bool open() const override {
        std::lock_guard lock(pipe_->mutex);
        return pipe_->open;
    }
    void close() override {
        std::lock_guard lock(pipe_->mutex);
        pipe_->open = false;
    }

  private:
    std::shared_ptr<Pipe> pipe_;
    std::size_t end_;
};

} // namespace

std::pair<std::unique_ptr<Connection>, std::unique_ptr<Connection>> make_local_connection() {
    auto pipe = std::make_shared<Pipe>();
    return {std::make_unique<LocalConnection>(pipe, 0), std::make_unique<LocalConnection>(pipe, 1)};
}

} // namespace oe::net
