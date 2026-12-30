// The buy menu of the new interface; it behaves as hud_purchase.cpp and the vehicle list of hud.cpp do.
#include "oe/ui/hud_buy_page.hpp"

#include <algorithm>
#include <utility>

namespace oe::ui {
namespace {

constexpr const char* kServiceKeys[] = {"fire", "police", "medic", "tec", "none"};
constexpr const char* kServiceNames[] = {"Fire", "Police", "Ambulance", "Technical", ""};
// Cells drawn at most, whatever a unit's file says.
constexpr std::size_t kMostSeats = 24, kMostGear = 12;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
bool eq(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}
std::string share(int part, int whole) {
    return std::to_string(part) + "/" + std::to_string(whole);
}

} // namespace

HudBuyPage::HudBuyPage(const model::StringTable& strings, const model::UnitCatalog& catalog, Picture picture)
    : strings_(strings), catalog_(catalog), picture_(std::move(picture)) {}

void HudBuyPage::open(model::Service s) {
    if (s == service_) {
        return;
    }
    service_ = s;
    close_unit();
    dirty_ = true;
}

bool HudBuyPage::open_info(const std::string& id) {
    for (const model::UnitEntry& u : catalog_.units) {
        if (u.service == service_ && u.id == id && !u.prototype.empty()) {
            select(u);
            dirty_ = true;
            return true;
        }
    }
    return false;
}

void HudBuyPage::close_unit() {
    unit_ = nullptr;
    trade_ = Trade::None;
    seats_.clear();
    options_.clear();
    count_ = 1;
    dirty_ = true;
}

const std::string& HudBuyPage::info_unit() const {
    static const std::string none;
    return unit_ ? unit_->id : none;
}

const std::string& HudBuyPage::add_info_unit() const {
    static const std::string none;
    return unit_ && about_ && about_open_ ? about_->id : none;
}

std::string HudBuyPage::text_or(const char* id, const char* fallback) const {
    const std::string* t = strings_.find(id);
    return t ? *t : std::string(fallback);
}

std::string HudBuyPage::unit_name(const model::UnitEntry& u) const {
    if (const std::string* t = strings_.find("ID_NAME_" + u.id)) {
        return *t;
    }
    if (const auto it = catalog_.portraits.find(model::unit_prototype_key(u.prototype));
        it != catalog_.portraits.end()) {
        if (std::string text = model::portrait_name(strings_, it->second); !text.empty()) {
            return text;
        }
    }
    return u.id;
}

// Vehicles only, without the hidden ones; with a fleet only those it lists.
bool HudBuyPage::listed(const model::UnitEntry& u, const HudData& data) const {
    return u.service == service_ && u.vehicle && !u.hidden && !u.prototype.empty() &&
           (!data.fleet || !data.fleet->active || data.fleet->find(u.id));
}

HudBuyPage::Figures HudBuyPage::figures(const HudData& data) const {
    Figures f;
    const HudFleet* fleet = data.fleet.get();
    f.fleet_active = fleet && fleet->active;
    if (!unit_) {
        return f;
    }
    f.fleet = f.fleet_active ? fleet->find(unit_->id) : nullptr;
    f.cost = catalog_.deployment_cost(*unit_, seats_);
    f.at_base = f.fleet ? std::max(0, f.fleet->owned - f.fleet->deployed) : 0;
    // No more than are at the base (with a fleet), else the file's count.
    f.most = f.fleet_active ? std::max(1, f.at_base) : unit_->count > 0 ? unit_->count : 9;
    // A script can take the unit, or one of its crew, out of service.
    const bool available = !fleet || fleet->available(unit_->id);
    const bool crew_available =
        !fleet || std::all_of(seats_.begin(), seats_.end(),
                              [&](const std::string& seat) { return fleet->available(seat); });
    if (f.fleet) {
        f.can_buy = available && fleet->free_spaces > 0 && data.money >= f.fleet->buy_price;
        f.can_sell = f.at_base > 0;
    }
    f.can_send = available && crew_available && (!f.fleet_active || f.at_base > 0) && data.money >= f.cost;
    return f;
}

void HudBuyPage::sync(const HudData& data) {
    if (service_ != model::Service::Count && !data.service_enabled[static_cast<std::size_t>(service_)]) {
        open(model::Service::Count);
    }
    if (unit_ && !listed(*unit_, data)) {
        close_unit();
    }
    const bool in_fleet = unit_ && data.fleet && data.fleet->active && data.fleet->find(unit_->id);
    if (trade_ != Trade::None && (data.browser_hidden || !in_fleet)) {
        trade_ = Trade::None;
        dirty_ = true;
    }
    if (unit_) {
        const int kept = std::clamp(count_, 1, figures(data).most);
        dirty_ = dirty_ || kept != count_;
        count_ = kept;
    }
}

void HudBuyPage::refresh(const HudData& data) {
    sync(data);
    const Seen& s = seen_;
    if (!dirty_ && s.fleet == data.fleet && s.money == data.money && s.info_active == data.info_active &&
        s.add_info_active == data.add_info_active && s.blinking == data.blinking_units &&
        s.crew_blink == data.crew_blink && s.enabled == data.service_enabled &&
        s.hidden == data.browser_hidden &&
        s.disabled == data.browser_disabled && s.send_blink == data.send_blink &&
        s.target_blink == data.target_blink) {
        return;
    }
    seen_ = {data.fleet,          data.money,           data.info_active,      data.add_info_active,
             data.blinking_units, data.crew_blink,      data.service_enabled,  data.browser_hidden,
             data.browser_disabled, data.send_blink,    data.target_blink};
    dirty_ = false;
    rebuild(data);
}

void HudBuyPage::rebuild(const HudData& data) {
    units_.clear();
    seat_rows_.clear();
    option_rows_.clear();
    gear_rows_.clear();
    figures_ = figures(data);
    if (service_ == model::Service::Count) {
        return;
    }
    const HudFleet* fleet = figures_.fleet_active ? data.fleet.get() : nullptr;
    for (const model::UnitEntry& u : catalog_.units) {
        if (!listed(u, data)) {
            continue;
        }
        UnitRow row;
        row.unit = &u;
        row.name = unit_name(u);
        row.price = page_thousands(u.price);
        if (fleet) {
            const HudFleetUnit* f = fleet->find(u.id);
            row.owned = std::to_string(f ? f->owned : 0);
            row.free = std::to_string(f ? std::max(0, f->owned - f->deployed) : 0);
        } else if (u.count > 0) {
            row.owned = std::to_string(u.count);
        }
        row.blink = std::any_of(data.blinking_units.begin(), data.blinking_units.end(),
                                [&](const std::string& id) { return eq(id, u.id); });
        units_.push_back(std::move(row));
    }

    const Figures& f = figures_;
    name_ = unit_ ? unit_name(*unit_) : std::string();
    cost_ = unit_ ? page_thousands(f.cost) : std::string();
    deployed_ = !unit_                    ? std::string()
                : f.fleet                 ? share(f.fleet->deployed, f.fleet->owned)
                : data.info_active >= 0   ? std::to_string(data.info_active)
                                          : std::string();
    parking_ = fleet ? share(fleet->free_spaces, fleet->parking) : std::string();
    budget_ = page_thousands(data.money);
    const std::int64_t left = static_cast<std::int64_t>(data.money) - f.cost * count_;
    remaining_ = page_thousands(left);
    short_of_money_ = unit_ && left < 0;
    count_text_ = std::to_string(count_);
    buy_tip_.clear();
    sell_tip_.clear();
    if (f.fleet) { // "Buy Cost Price: 30 000"
        buy_tip_ = text_or("ID_TOOLTIP_BUY", "Buy") + " " +
                   text_or("ID_FREEPLAY_BUY_PRICE", "Cost Price:") + " " + page_thousands(f.fleet->buy_price);
        sell_tip_ = text_or("ID_TOOLTIP_SELL", "Sell") + " " +
                    text_or("ID_FREEPLAY_SELL_PRICE", "Sale Price:") + " " +
                    page_thousands(f.fleet->sell_price);
    }
    if (unit_) {
        const std::size_t seats = std::min(
            kMostSeats, unit_->space > 0 ? std::max(static_cast<std::size_t>(unit_->space), seats_.size())
                                         : seats_.size());
        const auto person_tip = [&](const model::UnitEntry& p) {
            const std::string* t = strings_.find("ID_TOOLTIP_" + p.id);
            return t ? *t : unit_name(p);
        };
        const std::string leave = text_or("ID_STATIC_HELP_REMOVE_CREW", "Right-click: Info");
        const std::string enter = text_or("ID_STATIC_HELP_ADD_CREW", "Right-click: Info");
        for (std::size_t c = 0; c < seats; ++c) {
            PersonRow row;
            row.person = c < seats_.size() ? catalog_.find(seats_[c]) : nullptr;
            if (row.person) {
                row.name = person_tip(*row.person);
                row.tip = leave;
            }
            seat_rows_.push_back(std::move(row));
        }
        for (const model::UnitEntry* p : options_) {
            option_rows_.push_back({p, person_tip(*p), enter, eq(p->id, data.crew_blink)});
        }
        for (const std::string& id : unit_->equipment) {
            const model::EquipmentEntry* e = catalog_.find_equipment(id);
            if (e && gear_rows_.size() < kMostGear) {
                const std::string* t = strings_.find("ID_NAME_" + e->id);
                gear_rows_.push_back({e, t ? *t : e->id});
            }
        }
    }

    about_name_.clear();
    about_cost_.clear();
    about_count_.clear();
    const model::UnitEntry* about = unit_ && about_open_ ? about_ : nullptr;
    if (about != text_of_) {
        text_of_ = about;
        about_text_.clear();
        if (const std::string* t = about ? strings_.find("ID_PURPOSE_" + about->id) : nullptr) {
            about_text_ = parse_info_text(*t);
        }
    }
    if (about) {
        about_name_ = unit_name(*about);
        about_cost_ = page_thousands(about->price); // its own: a vehicle's without its crew
        const HudFleetUnit* a = fleet && about->vehicle ? fleet->find(about->id) : nullptr;
        if (a) {
            about_count_ = share(a->deployed, a->owned);
        } else if (data.add_info_active >= 0) {
            about_count_ = std::to_string(data.add_info_active);
        }
    }

    dialog_can_ = false;
    if (trade_ != Trade::None && f.fleet && fleet) {
        const bool buy = trade_ == Trade::Buy;
        dialog_title_ = text_or("ID_FREEPLAY_BUYSELL_VEHICLE", "Vehicle");
        dialog_spaces_ = std::to_string(fleet->free_spaces);
        dialog_price_label_ = buy ? text_or("ID_FREEPLAY_BUY_PRICE", "Cost Price")
                                  : text_or("ID_FREEPLAY_SELL_PRICE", "Sale Price");
        dialog_price_ = page_thousands(buy ? f.fleet->buy_price : f.fleet->sell_price);
        dialog_budget_label_ = text_or("ID_FREEPLAY_BUYSELL_BUDGET", "Budget");
        dialog_message_ = buy ? text_or("ID_FREEPLAY_BUY_VEHICLE_MESSAGE", "Buy this vehicle?")
                              : text_or("ID_FREEPLAY_SELL_VEHICLE_MESSAGE", "Sell this vehicle?");
        dialog_ok_ = buy ? text_or("ID_FREEPLAY_BUY", "Buy") : text_or("ID_FREEPLAY_SELL", "Sell");
        dialog_cancel_ = "Cancel";
        dialog_can_ = buy ? f.can_buy : f.can_sell;
    }
}

void HudBuyPage::rows(PageRows& out, const HudData& data) {
    refresh(data);
    const bool shown = service_ != model::Service::Count && !data.browser_hidden;
    const bool detail = shown && unit_;
    const bool about = detail && about_open_ && about_;
    const bool dialog = shown && trade_ != Trade::None;
    const auto at_service = static_cast<std::size_t>(service_);
    const auto picture = [&](const model::UnitEntry* u) {
        return u && !u->prototype.empty() && picture_ ? picture_(u->prototype, u->vehicle)
                                                     : std::string_view();
    };
    out.add("", kValuesRow)
        .flag("buy_open", shown)
        .flag("buy_off", data.browser_disabled)
        .text("buy_band", kServiceKeys[at_service])
        .text("buy_heading", kServiceNames[at_service])
        .flag("buy_fleet", figures_.fleet_active)
        .flag("buy_detail", detail)
        .flag("buy_trade", detail && figures_.fleet)
        .text("buy_name", name_)
        .text("buy_picture", detail ? picture(unit_) : std::string_view())
        .text("buy_cost", cost_)
        .text("buy_deployed", deployed_)
        .text("buy_parking", parking_)
        .text("buy_budget", budget_)
        .text("buy_remaining", remaining_)
        .flag("buy_short", short_of_money_)
        .flag("buy_can_buy", figures_.can_buy)
        .flag("buy_can_sell", figures_.can_sell)
        .flag("buy_can_send", figures_.can_send)
        .flag("buy_send_blink", data.send_blink)
        .flag("buy_target_blink", data.target_blink)
        .text("buy_count", count_text_)
        .flag("buy_can_more", count_ < figures_.most)
        .flag("buy_can_less", count_ > 1)
        .text("buy_buy_tip", buy_tip_)
        .text("buy_sell_tip", sell_tip_)
        .flag("buy_about", about)
        .text("buy_about_name", about_name_)
        .text("buy_about_picture", about ? picture(about_) : std::string_view())
        .flag("buy_about_person", about && !about_->vehicle)
        .text("buy_about_cost", about_cost_)
        .text("buy_about_count", about_count_)
        .flag("buy_dialog", dialog)
        .text("buy_dialog_title", dialog_title_)
        .text("buy_dialog_spaces", dialog_spaces_)
        .text("buy_dialog_price_label", dialog_price_label_)
        .text("buy_dialog_price", dialog_price_)
        .text("buy_dialog_budget_label", dialog_budget_label_)
        .text("buy_dialog_message", dialog_message_)
        .text("buy_dialog_ok", dialog_ok_)
        .text("buy_dialog_cancel", dialog_cancel_)
        .flag("buy_dialog_can", dialog_can_);
    if (!shown) {
        return;
    }
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const UnitRow& u = units_[i];
        out.add("buyunits", static_cast<std::int32_t>(i))
            .text("picture", picture(u.unit))
            .text("name", u.name)
            .text("price", u.price)
            .text("owned", u.owned)
            .text("free", u.free)
            .flag("on", u.unit == unit_)
            .flag("blink", u.blink);
    }
    const auto persons = [&](const char* table, const std::vector<PersonRow>& from) {
        for (std::size_t i = 0; i < from.size(); ++i) {
            const PersonRow& p = from[i];
            out.add(table, static_cast<std::int32_t>(i))
                .flag("used", p.person != nullptr)
                .text("picture", picture(p.person))
                .text("name", p.name)
                .text("tip", p.tip)
                .flag("blink", p.blink);
        }
    };
    persons("buyseats", seat_rows_);
    persons("buypeople", option_rows_);
    for (std::size_t i = 0; i < gear_rows_.size(); ++i) {
        out.add("buygear", static_cast<std::int32_t>(i))
            .text("picture", gear_rows_[i].gear->icon_images[0])
            .text("name", gear_rows_[i].name);
    }
    if (about) {
        for (std::size_t i = 0; i < about_text_.size(); ++i) {
            const InfoTextRun& r = about_text_[i];
            out.add("buytext", static_cast<std::int32_t>(i))
                .text("text", r.line_break ? std::string_view("\n") : std::string_view(r.text))
                .number("colour", r.colour);
        }
    }
}

void HudBuyPage::select(const model::UnitEntry& u) {
    if (unit_ == &u) {
        return;
    }
    unit_ = &u;
    count_ = 1;
    seats_ = catalog_.default_crew(u);
    options_ = catalog_.personnel_of(u);
    about_ = &u;
}

void HudBuyPage::describe(const model::UnitEntry* u) {
    if (u) {
        about_ = u;
        about_open_ = true;
    }
}

bool HudBuyPage::act(const std::string& name, std::span<const model::UiField> arguments,
                     const HudData& data, HudEvents& out) {
    if (!name.starts_with("buy")) {
        return false;
    }
    refresh(data);
    if (data.browser_hidden || data.browser_disabled || service_ == model::Service::Count) {
        return true;
    }
    // A page's whole number may arrive as either kind.
    int i = -1;
    if (!arguments.empty()) {
        const model::UiField& a = arguments.front();
        i = a.type == model::UiValueType::Float ? static_cast<int>(a.number) : a.integer;
    }
    const auto at = static_cast<std::size_t>(i); // -1 is past every list
    if (trade_ != Trade::None) { // the dialog takes everything
        if (name == "buycancel") {
            trade_ = Trade::None;
        } else if (name == "buyok" && unit_ && dialog_can_) {
            (trade_ == Trade::Buy ? out.buy_unit : out.sell_unit) = unit_->id;
            trade_ = Trade::None;
        }
        dirty_ = true;
        return true;
    }
    if (name == "buyclose") {
        open(model::Service::Count);
    } else if (name == "buyselect") {
        if (at < units_.size()) {
            select(*units_[at].unit);
        }
    } else if (!unit_) {
        return true;
    } else if (name == "buyback") {
        close_unit();
    } else if (name == "buyseat") {
        if (at < seats_.size()) {
            seats_.erase(seats_.begin() + static_cast<std::ptrdiff_t>(at));
        }
    } else if (name == "buyseatinfo") {
        if (at < seats_.size()) {
            describe(catalog_.find(seats_[at]));
        }
    } else if (name == "buyperson") {
        if (at < options_.size() &&
            (unit_->space <= 0 || seats_.size() < static_cast<std::size_t>(unit_->space))) {
            seats_.push_back(options_[at]->id);
        }
    } else if (name == "buypersoninfo") {
        if (at < options_.size()) {
            describe(options_[at]);
        }
    } else if (name == "buypicture") {
        describe(unit_);
    } else if (name == "buyabout") {
        about_open_ = !about_open_;
    } else if (name == "buymore") {
        count_ = std::min(count_ + 1, figures_.most);
    } else if (name == "buyless") {
        count_ = std::max(1, count_ - 1);
    } else if (name == "buytrade") {
        const bool buy = i == 1;
        if (figures_.fleet && (buy ? figures_.can_buy : figures_.can_sell)) {
            trade_ = buy ? Trade::Buy : Trade::Sell;
        }
    } else if (name == "buysend") {
        if (figures_.can_send) {
            out.call_unit = unit_->id;
            out.call_count = count_;
            out.call_to_target = unit_->target_only || i == 1;
            out.call_crew = seats_;
            out.call_crew_chosen = true;
            close_unit();
        }
    }
    dirty_ = true;
    return true;
}

} // namespace oe::ui
