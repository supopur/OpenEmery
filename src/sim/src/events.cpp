#include "oe/sim/events.hpp"

#include "oe/sim/simulation.hpp"
#include "oe/sim/tags.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string>
#include <variant>
#include <type_traits>
#include <utility>

namespace oe::sim {

const char* event_sub_status_text(EventSubStatus status) {
    switch (status) {
    case EventSubStatus::Ok: return "ok";
    case EventSubStatus::BadEvent: return "the event name must be 1 to 128 characters";
    case EventSubStatus::BadCallback: return "the callback name must be 1 to 128 characters";
    case EventSubStatus::BadTag: return "the filter tag is invalid";
    case EventSubStatus::NoObject: return "the filter object is not an object";
    case EventSubStatus::TooMany: return "too many event subscriptions in the world";
    case EventSubStatus::TooManyOfScript: return "too many event subscriptions for this script";
    }
    return "unknown";
}

EventSubStatus EventBus::check(std::uint32_t script, std::string_view event, std::string_view callback,
                               std::string_view filter_tag) const {
    if (event.empty() || event.size() > kMaxEventNameLength) {
        return EventSubStatus::BadEvent;
    }
    if (callback.empty() || callback.size() > kMaxEventCallbackLength) {
        return EventSubStatus::BadCallback;
    }
    if (!filter_tag.empty() &&
        (filter_tag.size() > kMaxEventNameLength || filter_tag.find(',') != std::string_view::npos)) {
        return EventSubStatus::BadTag;
    }
    if (subs_.size() >= kMaxEventSubscriptions) {
        return EventSubStatus::TooMany;
    }
    if (const auto it = per_script_.find(script);
        it != per_script_.end() && it->second >= kMaxEventSubscriptionsPerScript) {
        return EventSubStatus::TooManyOfScript;
    }
    return EventSubStatus::Ok;
}

std::uint32_t EventBus::subscribe(EventSubscription sub) {
    const std::uint32_t id = next_id_++;
    sub.id = id;
    if (sub.filter_object) {
        by_object_[sub.filter_object.value].push_back(id);
    }
    by_event_[sub.event].push_back(id);
    ++per_script_[sub.script];
    subs_.emplace(id, std::move(sub));
    changed_sub(id);
    return id;
}

bool EventBus::unsubscribe(std::uint32_t id) {
    const auto it = subs_.find(id);
    if (it == subs_.end()) {
        return false;
    }
    erase(it);
    return true;
}

std::size_t EventBus::unsubscribe_object(ObjectId object) {
    if (!object) {
        return 0;
    }
    const auto oit = by_object_.find(object.value);
    if (oit == by_object_.end()) {
        return 0;
    }
    const std::vector<std::uint32_t> ids = std::move(oit->second);
    by_object_.erase(oit);
    std::size_t count = 0;
    for (std::uint32_t id : ids) {
        if (const auto it = subs_.find(id); it != subs_.end()) {
            erase(it);
            ++count;
        }
    }
    return count;
}

const EventSubscription* EventBus::find(std::uint32_t id) const {
    const auto it = subs_.find(id);
    return it != subs_.end() ? &it->second : nullptr;
}

std::size_t EventBus::subscription_count(ObjectId object) const {
    if (!object) {
        return 0;
    }
    const auto it = by_object_.find(object.value);
    return it != by_object_.end() ? it->second.size() : 0;
}

bool EventBus::has_subscribers(std::string_view event) const {
    const auto it = by_event_.find(std::string(event));
    return it != by_event_.end() && !it->second.empty();
}

bool EventBus::raise(ScriptEvent event) {
    if (event.name.empty() || event.name.size() > kMaxEventNameLength) {
        return false;
    }
    if (event.text.size() > kMaxEventTextLength) {
        event.text.resize(kMaxEventTextLength);
    }
    if (dispatching_) {
        if (current_depth_ + 1 >= kMaxEventDepth) {
            depth_limit_hit_ = true;
            return false;
        }
        event.depth = current_depth_ + 1;
        next_tick_.push_back(std::move(event));
        return true;
    }
    queue_.push_back(std::move(event));
    return true;
}

void EventBus::raise_later(std::uint64_t due_tick, ScriptEvent event) {
    if (event.name.empty() || event.name.size() > kMaxEventNameLength) {
        return;
    }
    if (event.text.size() > kMaxEventTextLength) {
        event.text.resize(kMaxEventTextLength);
    }
    if (dispatching_) {
        if (current_depth_ + 1 >= kMaxEventDepth) {
            depth_limit_hit_ = true;
            return;
        }
        event.depth = current_depth_ + 1;
    }
    delayed_.emplace(std::make_pair(due_tick, next_seq_++), std::move(event));
}

std::size_t EventBus::dispatch(std::uint64_t now, const EventTagTest& has_tag,
                               const std::function<void(const EventSubscription&, const ScriptEvent&)>& fn) {
    // Move due delayed events into the queue in (due_tick, seq) order.
    while (!delayed_.empty() && delayed_.begin()->first.first <= now) {
        queue_.push_back(std::move(delayed_.begin()->second));
        delayed_.erase(delayed_.begin());
    }

    const std::size_t count = std::min(queue_.size(), kMaxEventsPerTick);
    const std::size_t deferred = queue_.size() - count;
    if (count == 0) {
        return 0;
    }

    std::vector<ScriptEvent> batch;
    batch.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        batch.push_back(std::move(queue_.front()));
        queue_.pop_front();
    }

    dispatching_ = true;
    std::vector<std::uint32_t> matched;
    for (const ScriptEvent& ev : batch) {
        current_depth_ = ev.depth;
        record_recent(now, ev);
        const auto eit = by_event_.find(ev.name);
        if (eit == by_event_.end() || eit->second.empty()) {
            continue;
        }
        matched.clear();
        for (std::uint32_t sub_id : eit->second) {
            const EventSubscription* sub = find(sub_id);
            if (!sub) {
                continue;
            }
            if (sub->filter_object && ev.object != sub->filter_object) {
                continue;
            }
            if (!sub->filter_tag.empty() && (!ev.object || !has_tag(ev.object, sub->filter_tag))) {
                continue;
            }
            matched.push_back(sub_id);
        }
        for (std::uint32_t sub_id : matched) {
            const EventSubscription* sub = find(sub_id);
            if (!sub) { // unsubscribed by an earlier handler
                continue;
            }
            fn(*sub, ev);
        }
    }
    dispatching_ = false;
    current_depth_ = 0;

    while (!next_tick_.empty()) {
        queue_.push_back(std::move(next_tick_.front()));
        next_tick_.pop_front();
    }
    return deferred;
}

const std::shared_ptr<const EventView>& EventBus::view() const {
    if (!view_) {
        auto v = std::make_shared<EventView>();
        v->total_subscriptions = static_cast<std::uint32_t>(subs_.size());
        v->subscriptions.reserve(std::min(subs_.size(), kMaxEventViewSubscriptions));
        for (const auto& [id, sub] : subs_) {
            if (v->subscriptions.size() >= kMaxEventViewSubscriptions) {
                break;
            }
            v->subscriptions.push_back({id, sub.filter_object, sub.event, sub.callback, sub.filter_tag});
        }
        v->recent.assign(recent_.begin(), recent_.end());
        view_ = std::move(v);
    }
    return view_;
}

void EventBus::erase(Subs::iterator it) {
    const std::uint32_t id = it->first;
    const std::uint32_t script = it->second.script;
    const ObjectId obj = it->second.filter_object;
    const std::string event = it->second.event;

    if (const auto eit = by_event_.find(event); eit != by_event_.end()) {
        auto& vec = eit->second;
        vec.erase(std::remove(vec.begin(), vec.end(), id), vec.end());
        if (vec.empty()) {
            by_event_.erase(eit);
        }
    }
    if (obj) {
        if (const auto oit = by_object_.find(obj.value); oit != by_object_.end()) {
            auto& vec = oit->second;
            vec.erase(std::remove(vec.begin(), vec.end(), id), vec.end());
            if (vec.empty()) {
                by_object_.erase(oit);
            }
        }
    }
    if (const auto sit = per_script_.find(script); sit != per_script_.end()) {
        if (--sit->second == 0) {
            per_script_.erase(sit);
        }
    }
    subs_.erase(it);
    changed_sub(id);
}

void EventBus::changed_sub(std::uint32_t id) {
    if (!view_) {
        return;
    }
    if (view_->subscriptions.size() < kMaxEventViewSubscriptions ||
        (!view_->subscriptions.empty() && id <= view_->subscriptions.back().id)) {
        view_.reset();
    } else if (view_->total_subscriptions != subs_.size()) {
        view_.reset();
    }
}

void EventBus::record_recent(std::uint64_t tick, const ScriptEvent& ev) {
    if (recent_.size() >= kMaxEventViewRecent) {
        recent_.pop_front();
    }
    recent_.push_back({++recent_seq_, tick, ev.object, ev.user, ev.name, ev.text});
    view_.reset();
}

namespace {

std::uint32_t event_ticks_of(float seconds, float dt) {
    if (seconds <= 0.0f) {
        return 1;
    }
    const double n = std::ceil(static_cast<double>(seconds) / static_cast<double>(dt));
    return static_cast<std::uint32_t>(std::clamp(n, 1.0, 1.0e8));
}

} // namespace

namespace {

// `ActionFinished`'s text. Empty: a wait or a move, which the event leaves out.
const char* action_event_name(Action::Type type, std::uint8_t order) {
    switch (type) {
    case Action::Type::Move:
    case Action::Type::FollowPath:
    case Action::Type::Fly:
    case Action::Type::MoveWithHose:
    case Action::Type::MoveToPoint:
    case Action::Type::Wait: return "";
    case Action::Type::TurnTo: return "turn";
    case Action::Type::EnterVehicle: return "enter_vehicle";
    case Action::Type::LeaveVehicle: return "leave_vehicle";
    case Action::Type::Flee: return "flee";
    case Action::Type::Extinguish: return "extinguish";
    case Action::Type::EnterHouse: return "enter_house";
    case Action::Type::LeaveHouse: return "leave_house";
    case Action::Type::PutInVehicle: return "put_in_vehicle";
    case Action::Type::ReturnToBase: return "return_to_base";
    case Action::Type::DeleteOwner: return "delete";
    case Action::Type::SwitchAnim: return "animation";
    case Action::Type::GetEquipment: return "get_equipment";
    case Action::Type::RemoveEquipment: return "remove_equipment";
    case Action::Type::UseEquipment: return "use_equipment";
    case Action::Type::CheckFreeConnector: return "check_connector";
    case Action::Type::Cool: return "cool";
    case Action::Type::TurnBase: return "turn_base";
    case Action::Type::Heal: return "heal";
    case Action::Type::Lift: return "lift";
    case Action::Type::UnloadPerson: return "unload_person";
    case Action::Type::ExecuteCommand: return "command";
    case Action::Type::Arrest: return "arrest";
    case Action::Type::Release: return "release";
    case Action::Type::CallDog: return "call_dog";
    case Action::Type::DogSearch: return "dog_search";
    case Action::Type::EquipWeapon: return "equip_weapon";
    case Action::Type::Shoot: return "shoot";
    case Action::Type::FistFight: return "fist_fight";
    case Action::Type::Throw: return "throw";
    case Action::Type::PrepareAim: return "prepare_aim";
    case Action::Type::AimEnd: return "aim_end";
    case Action::Type::LightOn: return "light";
    case Action::Type::Ladder: return "ladder";
    case Action::Type::WaterAir: return "water_air";
    case Action::Type::ShowHide: return "show_hide";
    case Action::Type::Pursue: return "pursue";
    case Action::Type::Evade: return "evade";
    case Action::Type::OperatePump: return "operate_pump";
    case Action::Type::CoupleHose: return "couple_hose";
    case Action::Type::UncoupleHose: return "uncouple_hose";
    case Action::Type::RotateTarget: return "rotate";
    case Action::Type::ContaminationByObject: return "contamination";
    case Action::Type::Scene: return "scene";
    case Action::Type::Custom: return "custom"; // OEAction, which has a callback of its own
    case Action::Type::Order: break;
    }
    static constexpr std::array<const char*, kOrderKindCount> kOrders{
        "halt",       "redirect",   "redirect_car", "negotiate",   "ask_person",  "send_people",
        "evacuate",   "evacuate_person", "tag",     "pick_up",     "drop",        "pull",
        "stop_pull",  "load_up",    "unload",       "lift_crane",  "drop_crane",  "put_in_base",
        "follow",     "use",        "jump",         "scout_house", "turn_to_actor", "repair"};
    return order >= 1 && order <= kOrders.size() ? kOrders[order - 1u] : "order";
}

constexpr std::size_t kMaxPlayerName = 64;

} // namespace

void Simulation::refresh_damage_report() {
    const bool on = world_.events().has_subscribers("Damaged");
    persons_.set_damage_report(on);
    fire_.set_damage_report(on);
    if (!on) {
        damage_pending_.clear();
    }
}

void Simulation::raise_damaged(ObjectId object, ObjectId attacker, float amount, std::uint8_t cause,
                               std::uint8_t zone, Vec3 point) {
    world_.events().raise(
        {"Damaged", object, attacker, cause, zone, amount, {}, 0, {}, point, {}});
}

bool Simulation::flush_damage(ObjectId object) {
    const auto it = damage_pending_.find(object.value);
    if (it == damage_pending_.end()) {
        return false;
    }
    raise_damaged(object, it->second.attacker, it->second.amount, it->second.cause, 0, {});
    damage_pending_.erase(it);
    return true;
}

bool Simulation::apply_events(const CommandMessage& msg) {
    const auto reject = [&](std::string why) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 std::move(why)});
    };
    const auto* sub = msg.command.get_if<cmd::SubscribeEvent>();
    const auto* unsub = msg.command.get_if<cmd::UnsubscribeEvent>();
    const auto* raise = msg.command.get_if<cmd::RaiseEvent>();
    const auto* join = msg.command.get_if<cmd::JoinPlayer>();
    const auto* leave = msg.command.get_if<cmd::LeavePlayer>();
    if (!sub && !unsub && !raise && !join && !leave) {
        return false;
    }
    EventBus& bus = world_.events();
    if (msg.issuer != kSystemPlayer) {
        reject("only the game may do this");
    } else if (sub) {
        EventSubStatus status = bus.check(sub->script, sub->event, sub->callback, sub->filter_tag);
        if (sub->filter_object && !world_.exists(sub->filter_object)) {
            status = EventSubStatus::NoObject;
        }
        if (status != EventSubStatus::Ok) {
            reject("event '" + sub->event.substr(0, kMaxEventNameLength) + "': " +
                   event_sub_status_text(status));
        } else {
            bus.subscribe({0, sub->script, sub->event, sub->callback, sub->filter_object, sub->filter_tag});
            refresh_damage_report();
        }
    } else if (unsub) {
        bus.unsubscribe(unsub->subscription);
        refresh_damage_report();
    } else if (join) {
        const std::uint32_t id = join->player.value;
        if (id == 0 || id > kMaxPlayerId) {
            reject("no such player number");
        } else {
            PlayerEntry& entry = players_[id];
            const bool arrived = !entry.connected;
            entry.name = join->name.substr(0, kMaxPlayerName);
            entry.connected = true;
            if (arrived && bus.has_subscribers("PlayerJoined")) {
                bus.raise({"PlayerJoined", {}, {}, static_cast<std::int32_t>(id), 0, 0.0f, entry.name, 0});
            }
        }
    } else if (leave) {
        const auto it = players_.find(leave->player.value);
        if (it != players_.end() && it->second.connected) {
            it->second.connected = false;
            if (bus.has_subscribers("PlayerLeft")) {
                bus.raise({"PlayerLeft", {}, {}, static_cast<std::int32_t>(it->first), 0, 0.0f, it->second.name,
                           0});
            }
        }
    } else {
        if (raise->event.empty() || raise->event.size() > kMaxEventNameLength) {
            reject("event name must be 1 to 128 characters");
        } else if (!std::isfinite(raise->delay_seconds) || raise->delay_seconds < 0.0f ||
                   raise->delay_seconds > kMaxTimerSeconds) {
            reject("bad event delay");
        } else {
            ScriptEvent ev{raise->event, raise->object, raise->other, raise->user,
                           raise->extra, raise->value,  raise->text,  0};
            if (raise->delay_seconds > 0.0f) {
                bus.raise_later(tick_ + event_ticks_of(raise->delay_seconds, dt_), std::move(ev));
            } else {
                bus.raise(std::move(ev));
            }
        }
    }
    return true;
}

void Simulation::update_area_events() {
    EventBus& bus = world_.events();
    if (!bus.has_subscribers("EnteredArea") && !bus.has_subscribers("LeftArea")) {
        area_occupants_.clear();
        return;
    }
    constexpr std::array<SpatialGroup, 4> kGroups{SpatialGroup::Person, SpatialGroup::Vehicle,
                                                  SpatialGroup::House, SpatialGroup::Object};
    constexpr float kAreaMargin = 64.0f;
    std::vector<std::pair<std::string, ObjectId>> current;
    for (std::size_t i = 0; i < virtual_areas_.size(); ++i) {
        const VirtualArea& area = virtual_areas_[i];
        if (area.polygon.empty()) {
            continue;
        }
        float x0 = area.polygon.front().x, x1 = x0, y0 = area.polygon.front().y, y1 = y0;
        for (const Vec3& p : area.polygon) {
            x0 = std::min(x0, p.x);
            x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y);
            y1 = std::max(y1, p.y);
        }
        for (SpatialGroup g : kGroups) {
            const float reach = world_.spatial().max_reach(g) + kAreaMargin;
            world_.spatial().for_box(
                g, x0 - reach, y0 - reach, x1 + reach, y1 + reach, [&](const SpatialIndex::Entry& e) {
                    if ((world_.flags(e.slot) & kHidden) == 0 && touches_area(e.slot, i)) {
                        current.emplace_back(area.name, world_.id(e.slot));
                    }
                });
        }
    }
    const auto less_occ = [](const auto& a, const auto& b) {
        return a.first < b.first || (a.first == b.first && a.second.value < b.second.value);
    };
    std::sort(current.begin(), current.end(), less_occ);
    current.erase(std::unique(current.begin(), current.end()), current.end());

    std::vector<std::pair<std::string, ObjectId>> entered, left;
    std::set_difference(current.begin(), current.end(), area_occupants_.begin(), area_occupants_.end(),
                        std::back_inserter(entered), less_occ);
    std::set_difference(area_occupants_.begin(), area_occupants_.end(), current.begin(), current.end(),
                        std::back_inserter(left), less_occ);
    for (const auto& [name, id] : entered) {
        bus.raise({"EnteredArea", id, {}, 0, 0, 0.0f, name, 0});
    }
    for (const auto& [name, id] : left) {
        bus.raise({"LeftArea", id, {}, 0, 0, 0.0f, name, 0});
    }
    area_occupants_ = std::move(current);
}

void Simulation::queue_sim_events() {
    EventBus& bus = world_.events();
    const bool damaged = bus.has_subscribers("Damaged");
    const auto second = static_cast<std::uint64_t>(std::max(1.0f, std::round(1.0f / base_dt_)));
    std::vector<ObjectId> reported; // told of their damage by this batch
    const auto settle = [&](ObjectId id) {
        if (flush_damage(id)) reported.push_back(id);
    };
    for (const Event& e : events_) {
        std::visit(
            [&](const auto& ev) {
                using T = std::decay_t<decltype(ev)>;
                if constexpr (std::is_same_v<T, event::Spawned>) {
                    bus.raise({"ObjectCreated", ev.object, {}, 0, 0, 0.0f, {}, 0});
                } else if constexpr (std::is_same_v<T, event::Removed>) {
                    settle(ev.object);
                    bus.raise({"ObjectRemoved", ev.object, {}, 0, 0, 0.0f, {}, 0});
                } else if constexpr (std::is_same_v<T, event::Ignited>) {
                    bus.raise({"FireStarted", ev.object, {}, static_cast<std::int32_t>(ev.fire.value), 0,
                               0.0f, {}, 0});
                } else if constexpr (std::is_same_v<T, event::Extinguished>) {
                    bus.raise({"FireExtinguished", ev.object, {}, static_cast<std::int32_t>(ev.fire.value), 0,
                               0.0f, {}, 0});
                } else if constexpr (std::is_same_v<T, event::ActionFinished>) {
                    if (ev.action == Action::Type::Move || ev.action == Action::Type::FollowPath ||
                        ev.action == Action::Type::Fly) {
                        bus.raise({"Arrived", ev.object, {}, ev.success ? 1 : 0,
                                   static_cast<std::int32_t>(ev.action), 0.0f, {}, 0});
                    }
                    if (bus.has_subscribers("ActionFinished")) {
                        if (const char* name = action_event_name(ev.action, ev.order); *name != '\0') {
                            bus.raise({"ActionFinished", ev.object, ev.other, ev.success ? 1 : 0, 0, 0.0f, name, 0});
                        }
                    }
                } else if constexpr (std::is_same_v<T, event::DamageDone>) {
                    if (!damaged) {
                        return;
                    }
                    const auto it = damage_pending_.find(ev.object.value);
                    if (ev.continuous) {
                        PendingDamage& p = it != damage_pending_.end()
                                               ? it->second
                                               : damage_pending_.emplace(ev.object.value, PendingDamage{{}, 0, 0, tick_})
                                                     .first->second;
                        p.amount += ev.amount;
                        p.cause = ev.cause;
                        p.attacker = ev.attacker;
                        return;
                    }
                    float amount = ev.amount;
                    if (it != damage_pending_.end() && it->second.cause == ev.cause) {
                        amount += it->second.amount; // the last of it: one report
                        damage_pending_.erase(it);
                    }
                    raise_damaged(ev.object, ev.attacker, amount, ev.cause, ev.zone, ev.point);
                    reported.push_back(ev.object);
                } else if constexpr (std::is_same_v<T, event::Destroyed>) {
                    settle(ev.object);
                    if (damaged && std::ranges::find(reported, ev.object) == reported.end()) {
                        raise_damaged(ev.object, {}, 0, 0, 0, {}); // it had no energy left to lose
                    }
                    if (bus.has_subscribers("Destroyed")) {
                        bus.raise({"Destroyed", ev.object, {}, 0, 0, 0.0f, {}, 0});
                    }
                } else if constexpr (std::is_same_v<T, event::Exploded>) {
                    if (bus.has_subscribers("Exploded")) {
                        bus.raise({"Exploded", ev.object, {}, static_cast<std::int32_t>(ev.radius), 0, ev.force,
                                   {}, 0, {}, ev.position, {}});
                    }
                } else if constexpr (std::is_same_v<T, event::Flashover>) {
                    if (bus.has_subscribers("Flashover")) {
                        bus.raise({"Flashover", ev.object, {}, static_cast<std::int32_t>(ev.fire.value), 0, 0.0f,
                                   {}, 0});
                    }
                } else if constexpr (std::is_same_v<T, event::FlaredUp>) {
                    if (bus.has_subscribers("FlaredUp")) {
                        // Water on burning liquid flares it every tick: once a second is enough.
                        const auto last = flare_reported_.find(ev.fire.value);
                        if (last == flare_reported_.end() || tick_ >= last->second + second) {
                            flare_reported_[ev.fire.value] = tick_;
                            bus.raise({"FlaredUp", ev.object, {}, static_cast<std::int32_t>(ev.fire.value), 0, 0.0f,
                                       {}, 0});
                        }
                    }
                } else if constexpr (std::is_same_v<T, event::Collapsed>) {
                    if (bus.has_subscribers("Collapsed")) {
                        bus.raise({"Collapsed", ev.object, {}, 0, 0, 0.0f, {}, 0});
                    }
                } else if constexpr (std::is_same_v<T, event::BurntOut>) {
                    if (bus.has_subscribers("BurntOut")) {
                        bus.raise({"BurntOut", ev.object, {}, static_cast<std::int32_t>(ev.fire.value), 0, 0.0f, {},
                                   0});
                    }
                } else if constexpr (std::is_same_v<T, event::BurnStatusChanged>) {
                    if (bus.has_subscribers("BurnStatusChanged")) {
                        bus.raise({"BurnStatusChanged", ev.object, {}, static_cast<std::int32_t>(ev.status), 0, 0.0f,
                                   {}, 0});
                    }
                } else if constexpr (std::is_same_v<T, event::ShotFired>) {
                    if (bus.has_subscribers("ShotFired")) {
                        bus.raise({"ShotFired", ev.shooter, ev.target, ev.weapon,
                                   ev.hit_zone & ~kHitZoneStopped, 0.0f, {}, 0, {}, ev.impact, {}});
                    }
                } else if constexpr (std::is_same_v<T, event::ThingThrown>) {
                    if (bus.has_subscribers("Thrown")) {
                        bus.raise({"Thrown", ev.thrower, {}, static_cast<std::int32_t>(ev.kind), 0, 0.0f, {}, 0, {},
                                   ev.point, {}});
                    }
                } else if constexpr (std::is_same_v<T, event::PersonTreated>) {
                    if (bus.has_subscribers("PersonTreated")) {
                        bus.raise({"PersonTreated", ev.object, ev.by, 0, 0, 0.0f, {}, 0});
                    }
                } else if constexpr (std::is_same_v<T, event::PersonInjured>) {
                    settle(ev.object);
                    bus.raise({"Injured", ev.object, {}, static_cast<std::int32_t>(ev.reason), 0, 0.0f, {},
                               0});
                } else if constexpr (std::is_same_v<T, event::PersonDied>) {
                    settle(ev.object);
                    bus.raise({"Died", ev.object, {}, static_cast<std::int32_t>(ev.reason), 0, 0.0f, {}, 0});
                } else if constexpr (std::is_same_v<T, event::EnteredVehicle>) {
                    bus.raise({"EnteredVehicle", ev.person, ev.vehicle, 0, 0, 0.0f, {}, 0});
                } else if constexpr (std::is_same_v<T, event::LeftVehicle>) {
                    bus.raise({"LeftVehicle", ev.person, ev.vehicle, 0, 0, 0.0f, {}, 0});
                } else if constexpr (std::is_same_v<T, event::VehicleImpact>) {
                    bus.raise({"VehicleImpact", ev.vehicle, ev.other, 0, 0, ev.delta_v,
                               ev.driving ? "driving" : "", 0, {}, ev.point, ev.direction});
                } else if constexpr (std::is_same_v<T, event::VehicleAtRest>) {
                    bus.raise({"VehicleAtRest", ev.vehicle, {}, ev.settled ? 1 : 0, 0, 0.0f,
                               ev.driving ? "driving" : "", 0});
                }
            },
            e);
    }
    // Damage that adds up: told a second after its first part.
    for (auto it = damage_pending_.begin(); it != damage_pending_.end();) {
        if (tick_ < it->second.since + second) {
            ++it;
            continue;
        }
        raise_damaged(ObjectId{it->first}, it->second.attacker, it->second.amount, it->second.cause, 0, {});
        it = damage_pending_.erase(it);
    }
    std::erase_if(flare_reported_, [&](const auto& f) { return tick_ >= f.second + second; });
    refresh_damage_report(); // subscriptions die with their objects
}

void Simulation::dispatch_events() {
    EventBus& bus = world_.events();
    bus.clear_depth_limit_hit();
    if (bus.queue_size() == 0 && bus.delayed_size() == 0) {
        return;
    }
    const std::size_t deferred =
        bus.dispatch(tick_, [&](ObjectId o, const std::string& t) { return world_.has_tag(o, t); }, [&](const EventSubscription& sub, const ScriptEvent& ev) {
            if (event_handler_) {
                event_handler_(EventCall{sub.id, sub.script, sub.callback, ev, 0, false});
            }
        });
    if ((deferred > 0 || bus.depth_limit_hit()) && event_handler_) {
        event_handler_(EventCall{0, 0, {}, {}, deferred, bus.depth_limit_hit()});
    }
}

} // namespace oe::sim
