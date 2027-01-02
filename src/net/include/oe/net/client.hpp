#pragma once
// A client of a game: sends the player's commands and requests, and keeps a copy of the
// state the server replicates (docs/multiplayer.md "Client"). Used from one thread; call
// update() once a frame.

#include "oe/net/protocol.hpp"
#include "oe/net/replication.hpp"
#include "oe/net/transport.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::net {

class GameClient {
  public:
    // Sends Hello; the state follows once the server has answered.
    GameClient(std::unique_ptr<Connection> connection, std::string name);
    ~GameClient() = default; // closing the connection is leaving the game
    GameClient(const GameClient&) = delete;
    GameClient& operator=(const GameClient&) = delete;

    // Attach a replacement link after a failure. Keep the last picture until a new full state arrives.
    void reconnect(std::unique_ptr<Connection> connection, std::string name);

    // --- To the server ---
    void send(const ClientMessage& message);
    void report_buttons(sim::MouseButtons buttons);
    void command(sim::Command command) { send(SendCommand{false, {sim::kNoPlayer, std::move(command)}}); }
    // As the game itself (the host's cheats and debug tools).
    void game_command(sim::Command command) {
        send(SendCommand{true, {sim::kSystemPlayer, std::move(command)}});
    }
    void control(ControlKind kind, double value = 1) { send(Control{kind, value}); }

    // --- From the server ---
    // Takes in what has arrived and moves the playout clock on to `now` (call it once a frame;
    // `now` is a parameter so tests can run a clock of their own). Fails once the server
    // refused, left or sent nonsense.
    Result<void> update(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
    // Welcome and the first state have arrived.
    bool joined() const { return joined_; }
    const Welcome& welcome() const { return welcome_; }
    sim::PlayerId player() const { return welcome_.player; }
    bool host() const { return welcome_.host; }

    // What to draw: the two snapshots the playout clock lies between, and where. The clock runs
    // on the server's tick numbers, a few ticks behind the newest state (the playout delay), so
    // states that arrive bunched or late still play at an even pace (docs/multiplayer.md
    // "Smooth movement", D-125). It changes only in update(), so a frame sees one view.
    // Never null once joined().
    struct View {
        std::shared_ptr<const sim::Snapshot> previous, latest;
        // The newest state that has arrived, for what must not wait (the player's own selection).
        std::shared_ptr<const sim::Snapshot> newest;
        // 0: show `previous`, 1: show `latest`; a little over 1 while the next state is late (it
        // extrapolates for up to half a tick, then holds).
        float alpha = 1;
    };
    // Shares the object playout clock. References last until the next update.
    const std::vector<CameraMarker>& cameras(const sim::Snapshot& snapshot) const;
    View view() const { return view_; }

    // For a ReplayConnection: the view after update(now) is exactly that of the replay's time `now`,
    // with no playout delay or easing: the states recorded around it and alpha between them, the last
    // one with alpha 1 at the end. View::newest is the state at or before `now`; the objects may be
    // one state ahead. A connection given to reconnect() keeps the mode.
    void set_exact_clock(bool on);

    // --- Holding the picture still (photo mode) ---
    // While held, update() goes on receiving, but view() and the objects (objects(), object(),
    // take_changed_objects()) stay those of the moment of the hold. View::newest is View::latest.
    // Ignored before there is a picture. hold(false) goes to the live picture at the next update(),
    // and reports every object that is then different from what was held.
    void hold(bool on);
    bool held() const { return holding_; }
    // Moves the held picture on to the next received tick; false if none has arrived. At most
    // about 200 states are kept: the oldest ones not yet shown are dropped.
    bool step_held();

    // What the playout clock measured, for the debug HUD and the viewer's log.
    struct TimelineStats {
        std::uint64_t states = 0;  // states taken in
        std::uint64_t frames = 0;  // update() calls
        // Over the last window of about a second:
        double interval_avg_ms = 0, interval_max_ms = 0; // between the sends of consecutive states
        double per_update_avg = 0, per_update_max = 0;   // states taken in by one update()
        // Now:
        double delay_ticks = 0, delay_ms = 0; // the playout delay asked for (grows with jitter)
        double jitter_ticks = 0;              // the lateness it follows (peak, decays slowly)
        double lag_ticks = 0;                 // how far behind the newest state the picture is
        std::uint32_t buffered = 0;           // states held
        // Totals:
        std::uint64_t starved_frames = 0; // frames with no newer state to show (extrapolating or holding)
        std::uint64_t starved_runs = 0;   // how many separate times that began
        std::uint64_t resets = 0;         // times the clock was too far off and jumped
    };
    const TimelineStats& timeline() const { return timeline_; }
    const ObjectList& objects() const { return *shown_objects(); }
    // The same list to keep: a new one replaces it, it never changes.
    std::shared_ptr<const ObjectList> object_list() const { return shown_objects(); }
    const WorldObject* object(sim::ObjectId id) const;
    // Objects that are new, different or gone since the last call.
    std::vector<sim::ObjectId> take_changed_objects() { return std::exchange(changed_, {}); }
    const sim::NavigatorState& navigator() const { return navigator_; }
    bool paused() const { return paused_; }
    double time_scale() const { return time_scale_; }
    const sim::TickStats& stats() const { return stats_; } // of the server's last tick

    // Answers. The serials grow with every new one.
    const CommandBar& command_bar() const { return bar_; }
    std::uint64_t command_bar_serial() const { return bar_serial_; }
    const Pointer& pointer() const { return pointer_; }
    std::uint64_t pointer_serial() const { return pointer_serial_; }
    std::vector<OrderDone> take_order_results() { return std::exchange(orders_, {}); }
    const SquadSpawned& squad() const { return squad_; }
    const std::vector<ObjectDetails>& details() const { return details_.objects; }
    // The latest answer to RequestPathDebug; the serial grows with every one.
    const PathDebug& path_debug() const { return path_debug_; }
    std::uint64_t path_debug_serial() const { return path_debug_serial_; }
    // The latest answer to RequestTargets (the target highlight); its serial says which request.
    const Targets& targets() const { return targets_; }
    std::uint64_t targets_serial() const { return targets_serial_; }
    // The newest line the server's scripts logged (ScriptLog), for the debug overlay.
    const std::string& script_log() const { return script_log_; }
    std::uint64_t script_log_serial() const { return script_log_serial_; }

    // Bytes of the messages received so far (for measurements).
    std::uint64_t bytes_received() const { return bytes_received_; }

  private:
    using Time = std::chrono::steady_clock::time_point;
    struct Entry {
        std::shared_ptr<sim::Snapshot> snapshot;
        std::vector<CameraMarker> cameras;
        Time arrived; // when the server sent it (a socket transport: when it came in)
        bool paused = false;
        double time_scale = 1;
    };
    struct Held {
        Entry entry;
        std::shared_ptr<const ObjectList> objects;
        bool restarted; // the first of a new timeline: its tick may be lower than the one shown
    };
    const std::shared_ptr<const ObjectList>& shown_objects() const {
        return holding_ ? held_objects_ : state_.objects;
    }
    void keep(const Entry& entry, bool restarted);
    Result<void> handle(Delivery& delivery);
    std::shared_ptr<sim::Snapshot> free_snapshot();
    void note_arrival(std::uint64_t tick, Time arrived);
    void advance_clock(Time now);
    void exact_clock(Time now);
    void set_look_ahead();
    double ticks_per_second() const;
    double delay_ticks() const;

    std::unique_ptr<Connection> connection_;
    Welcome welcome_;
    bool welcomed_ = false, joined_ = false, reconnecting_ = false;
    sim::MouseButtons reported_buttons_;
    std::string failed_;

    SharedState state_; // its snapshot is unused: see history_
    sim::NavigatorState navigator_;
    std::vector<std::shared_ptr<sim::Snapshot>> pool_;
    // The states held, oldest first, one for each tick. The newest is what the next delta applies to.
    std::deque<Entry> history_;
    double render_tick_ = 0; // the playout clock, in server ticks
    bool clock_valid_ = false;
    bool starved_ = false;
    double jitter_ = 0;
    Time last_update_{};
    bool updated_ = false;
    View view_;
    bool holding_ = false;
    bool exact_ = false;
    // While held: the two states shown, then those not yet shown, oldest first.
    std::deque<Held> kept_;
    std::shared_ptr<const ObjectList> held_objects_;
    bool held_restarted_ = false; // a new timeline began while held
    // Set by hold(false) until the next update(): the tick the clock must not go back behind.
    std::optional<double> resume_floor_;
    TimelineStats timeline_;
    // The window the averages are taken over.
    struct Window {
        Time start{};
        bool started = false;
        double interval_sum = 0, interval_max = 0;
        std::uint32_t intervals = 0;
        std::uint32_t updates = 0, per_update_sum = 0, per_update_max = 0;
    } window_;
    std::vector<sim::ObjectId> changed_;
    bool paused_ = false;
    double time_scale_ = 1;
    sim::TickStats stats_;

    CommandBar bar_;
    std::uint64_t bar_serial_ = 0;
    Pointer pointer_;
    std::uint64_t pointer_serial_ = 0;
    std::vector<OrderDone> orders_;
    SquadSpawned squad_;
    Details details_;
    PathDebug path_debug_;
    std::uint64_t path_debug_serial_ = 0;
    Targets targets_;
    std::uint64_t targets_serial_ = 0;
    std::string script_log_;
    std::uint64_t script_log_serial_ = 0;
    std::uint64_t bytes_received_ = 0;
};

} // namespace oe::net
