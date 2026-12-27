#pragma once
// Direct multiplayer. The listener and its worker belong to the session, not the tick thread.
#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/net/transport.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace oe::vfs {
class Vfs;
using ContentHash = std::array<std::uint8_t, 32>; // as in oe/vfs/pack.hpp
}

namespace oe::net {

inline constexpr std::uint16_t kLanPort = 42140;
struct LanGame {
    std::string map;
    std::string content;
};

// Fingerprint effective gameplay files (selected map, prototypes, units and gameplay specs)
// once at startup, normalized across platforms. No game bytes go over the wire.
// Return false from progress(checked, total) to cancel before the next file.
Result<LanGame> lan_game(const vfs::Vfs& vfs, std::string_view map,
                         const std::function<bool(std::size_t, std::size_t)>& progress = {});

// The digest of one file in that fingerprint. `key` is vfs::fold_case(vfs::normalize(path)),
// `data` the file as stored (the container is unwrapped and text normalized here). Mod packs
// keep it per entry (docs/formats/oemod.md).
Result<vfs::ContentHash> content_digest(std::string_view key, Bytes data);
// True for keys the fingerprint can cover: gameplay files, and map files under "maps/".
bool is_gameplay_content(std::string_view key);

// True when a Lan::join error is a gameplay content mismatch that the player may choose to override.
bool is_content_mismatch(std::string_view error);

// A guest whose gameplay files differ from the host's, and whether it was let in.
struct LanMismatch {
    std::string address;
    bool admitted = false;
};

struct LanListing {
    std::string endpoint;
    std::string map;
    std::uint32_t protocol = 0;
};

// One bounded scan. Addresses come from the sender, never from text in the advertisement.
Result<std::vector<LanListing>> discover_lan(std::chrono::milliseconds duration = std::chrono::seconds(2));

// Set only by the internet launcher. The key authenticates a local loopback pipe.
// The password travels inside the game TLS stream after the host pin is checked.
struct OnlineBridge {
    std::string key;
    std::string password;
};

class Lan {
  public:
    // The profile stores a private identity and pinned hosts. Empty means ephemeral (tests).
    static Result<std::unique_ptr<Lan>> create(std::filesystem::path profile, LanGame game,
                                               OnlineBridge bridge = {});
    ~Lan();
    const std::string& fingerprint() const;

    // Accept runs on the I/O thread. Destroy Lan before destroying the callback's target.
    using Accept = std::function<void(std::unique_ptr<Connection>)>;
    Result<std::uint16_t> listen(std::uint16_t port, Accept accept);
    Result<void> advertise();
    void stop_advertising();
    // Blocks the caller during setup only. Subsequent I/O is asynchronous.
    // Set allow_mismatch to accept the risk of differing gameplay content fingerprints. The host
    // must also admit such guests (set_allow_mismatch), otherwise the join fails.
    Result<std::unique_ptr<Connection>> join(std::string endpoint, std::string expected_fingerprint = {},
                                             std::stop_token stop = {}, bool allow_mismatch = false);
    // After losing a link, call each frame. Null means the dial is still in progress.
    // Always use the same endpoint, content and host certificate as the original join.
    Result<std::unique_ptr<Connection>> poll_reconnect();
    // Host side: admit guests whose gameplay files differ. Off by default. Safe from any thread;
    // applies to connections accepted afterwards.
    void set_allow_mismatch(bool allow);
    bool allow_mismatch() const;
    // Host side: the latest such guests, oldest first, so the host can be told.
    std::vector<LanMismatch> mismatches() const;
    // Ban the observed address for this session and close any open connections from it.
    Result<void> ban(std::string address);
    std::vector<std::string> guests() const;

  private:
    struct Impl;
    explicit Lan(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace oe::net
