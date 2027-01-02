// The vehicle list, the purchase panel (VehicleInfo.xml), the info panel beside it (AddInfo.xml)
// and the buy and sell dialog (FreeplayBuySell.xml), as the base game shows them in free play
// (docs/legacy/ui.md "Vehicle list and purchase panel", docs/presentation.md "In-game interface"):
//
// - the list: one row per vehicle of the service, its price at the top right and, with a fleet,
//   how many the players own at the bottom right;
// - the purchase panel: the vehicle's picture, its deployment costs (its price and its crew's),
//   "Deployed n/m" (on the map / owned), buy (+) and sell (-), the seats with their persons, the
//   equipment, the person types it can seat (left click seats one, right click describes it),
//   how many to send, the free parking spaces, the budget and what remains of it, and the two
//   send buttons;
// - the info panel: the picked vehicle or person with its picture, costs, deployed count and the
//   description from infotexts.xml with its coloured words;
// - the dialog: "Vehicle / Free Spaces / Cost Price / Budget / Do you want to buy this vehicle?"
//   with Buy and Cancel (Sale Price and Sell for selling), over everything.
//
// Buying, selling and sending are not done here: the HUD answers with HudEvents, and the game
// turns them into commands for the server (docs/sim.md "Purchase").
#include "oe/ui/hud.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>

namespace oe::ui {
namespace {

using render::UiRect;
using Part = Hud::Part;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool eq(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower(x) == lower(y); });
}

UiRect on_screen(const UiPlacement& at, const UiRect& r) {
    return {at.sx(r.x0), at.sy(r.y0), at.sx(r.x1), at.sy(r.y1)};
}

// "1.500": the list's prices, with the original's dots.
std::string dotted(std::int64_t v) {
    const bool negative = v < 0;
    const std::string digits = std::to_string(negative ? -v : v);
    std::string out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) {
            out += '.';
        }
        out += digits[i];
    }
    return negative ? "-" + out : out;
}

// The colours of the info texts' markup: 2 is the green of the original's key words
// (**confirmed**, shots 090718 and 090747); others are not used by the base game (**unknown**).
std::uint32_t info_colour(int colour, std::uint32_t own) {
    constexpr auto rgba = [](std::uint32_t r, std::uint32_t g, std::uint32_t b) {
        return r | (g << 8) | (b << 16) | 0xff000000u;
    };
    switch (colour) {
    case 1:
        return rgba(255, 220, 40); // yellow (**unknown**)
    case 2:
        return rgba(118, 224, 64);
    case 3:
        return rgba(236, 72, 56); // red (**unknown**)
    default:
        return own;
    }
}

// Empty seats: the first person type's icon, dark (**likely**: shots 090718 and 090747 show dark
// silhouettes in the seats a vehicle has and no person sits in).
constexpr model::UiColor kEmptySeat{40, 48, 64, 200};

// Where the dialog's file puts a panel (the panel itself starts at its own origin).
float dialog_x(const Panel& p) {
    return p.empty() ? 0.0f : static_cast<float>(p.dialog().root.x.value_or(0));
}
float dialog_y(const Panel& p) {
    return p.empty() ? 0.0f : static_cast<float>(p.dialog().root.y.value_or(0));
}

} // namespace

// --- Free functions --------------------------------------------------------------

std::vector<InfoTextRun> parse_info_text(std::string_view text) {
    std::vector<InfoTextRun> out;
    int colour = -1;
    std::string link, current;
    const auto flush = [&] {
        if (!current.empty()) {
            out.push_back({std::move(current), colour, link, false});
            current.clear();
        }
    };
    const auto line_break = [&] {
        flush();
        out.push_back({"", -1, "", true});
    };
    constexpr std::string_view kMark = "\xC2\xA7"; // the section sign, UTF-8
    std::size_t i = 0;
    while (i < text.size()) {
        if (text.compare(i, 2, "\\n") == 0) {
            line_break();
            i += 2;
            continue;
        }
        if (text[i] == '\n') {
            line_break();
            ++i;
            continue;
        }
        if (text[i] == '\r') {
            ++i;
            continue;
        }
        if (text.compare(i, kMark.size(), kMark) == 0) {
            // "§(2)" and "§{POI_X}", some with a second mark behind them; any other mark is dropped.
            const std::size_t start = i + kMark.size();
            const char open = start < text.size() ? text[start] : ' ';
            const std::size_t close = open == '(' || open == '{' ? text.find(open == '(' ? ')' : '}', start)
                                                                 : std::string_view::npos;
            if (close == std::string_view::npos) {
                i = start;
                continue;
            }
            const std::string_view code = text.substr(start + 1, close - start - 1);
            flush();
            if (open == '(') {
                int n = 0;
                bool negative = false, digits = false;
                for (const char c : code) {
                    if (c == '-' && !digits) {
                        negative = true;
                    } else if (c >= '0' && c <= '9' && n < 1000) {
                        n = n * 10 + (c - '0');
                        digits = true;
                    }
                }
                colour = negative || !digits ? -1 : n;
            } else {
                link = std::string(code);
            }
            i = close + 1;
            continue;
        }
        current += text[i++];
    }
    flush();
    return out;
}

std::string money_text(std::int64_t amount) {
    return dotted(amount) + ",-";
}

const HudFleetUnit* HudFleet::find(std::string_view unit) const {
    for (const HudFleetUnit& u : units) {
        if (eq(u.unit, unit)) {
            return &u;
        }
    }
    return nullptr;
}

bool HudFleet::available(std::string_view unit) const {
    return std::none_of(unavailable.begin(), unavailable.end(),
                        [&](const std::string& name) { return eq(name, unit); });
}

// --- The vehicle list ------------------------------------------------------------

std::vector<const model::UnitEntry*> Hud::listed_units() const {
    std::vector<const model::UnitEntry*> out;
    if (!catalog_ || service_ == model::Service::Count) {
        return out;
    }
    // Vehicles only (personnel is chosen in the purchase panel), without the hidden ones (the base
    // game's FMB), in folder order.
    for (const auto& u : catalog_->units) {
        if (u.service == service_ && u.vehicle && !u.hidden && !u.prototype.empty() &&
            (!purchase_.fleet || !purchase_.fleet->active || fleet_unit(u))) {
            out.push_back(&u);
        }
    }
    return out;
}

const HudFleetUnit* Hud::fleet_unit(const model::UnitEntry& u) const {
    const HudFleet* f = purchase_.fleet.get();
    return f && f->active && u.vehicle ? f->find(u.id) : nullptr;
}

void Hud::fill_vehicle_list() {
    Panel& p = slot(Part::VehicleBrowser).panel;
    const int list = p.find("listVehicles");
    if (list < 0) {
        return;
    }
    auto& n = p.node(list);
    const int first = n.first_item;
    n.items.clear();
    n.first_item = 0;
    if (!catalog_ || service_ == model::Service::Count) {
        return;
    }
    const bool fleet = purchase_.fleet && purchase_.fleet->active;
    for (const model::UnitEntry* u : listed_units()) {
        UiListItem item;
        item.button_id = "btnSelect";
        item.button_images = u->button_images;
        item.texts.emplace_back("textPrice", dotted(u->price));
        item.texts.emplace_back("textRemainingTime", "");
        // With a fleet: how many the players own (**confirmed**, play observation). Without one: how
        // many can be sent at once, where the file says.
        if (fleet) {
            const HudFleetUnit* f = fleet_unit(*u);
            item.texts.emplace_back("textCount", std::to_string(f ? f->owned : 0));
        } else if (u->count > 0) {
            item.texts.emplace_back("textCount", std::to_string(u->count));
        } else {
            item.hidden = {"textCount", "imgCountBG"};
        }
        item.hidden.emplace_back("imgSlots");
        item.blink = std::any_of(blinking_units_.begin(), blinking_units_.end(),
                                 [&](const std::string& id) { return eq(id, u->id); });
        n.items.push_back(std::move(item));
    }
    // A refill (a purchase changed a count) keeps the list where it was scrolled to.
    n.first_item = first;
    p.scroll_list(list, 0);
}

// --- The purchase panel ----------------------------------------------------------

void Hud::init_info() {
    Panel& p = slot(Part::VehicleInfo).panel;
    if (p.empty()) {
        return;
    }
    InfoPanel& i = info_panel_;
    i.icon = p.find("btnIcon");
    i.name = p.find("v_name_p");
    i.price = p.find("textPrice");
    i.active = p.find("textVehicleCounter");
    i.count_text = p.find("textCount");
    i.count_up = p.find("btnCountUp");
    i.count_down = p.find("btnCountDown");
    i.budget = p.find("budget_p");
    i.remaining = p.find("textRemainingBudget");
    i.buy = p.find("btnFreeplayBuy");
    i.sell = p.find("btnFreeplaySell");
    i.send = p.find("btnOk");
    i.send_target = p.find("btnTargetOk");
    i.help = p.find("textHelp");
    i.info = p.find("btnInfo");
    i.box_mission = p.find("boxMission");
    i.box_freeplay = p.find("boxFreeplay");
    i.parking = p.find("textRemainingParkingSpace");
    i.budget_fp = p.find("budget_p_FP");
    i.remaining_fp = p.find("textRemainingBudget_FP");
    for (std::size_t c = 0; c < i.crew.size(); ++c) {
        i.crew[c] = p.find("bntActCrewp" + std::to_string(c));
        i.optional_crew[c] = p.find("bntPotCrewp" + std::to_string(c));
        i.equipment[c] = p.find("bntEquipp" + std::to_string(c));
    }
    // The live picture replaces the icon without obscuring its click target. The pause overlay
    // darkens the whole screen and "overlay" greys out the crew: both hidden. The buy and sell
    // buttons and the free play box show with a fleet (show_info).
    for (const char* id : {"v_bitmap_p", "overlay", "bmpPauseOverlay"}) {
        p.set_visible(p.find(id), false);
    }
    p.set_visible(i.buy, false);
    p.set_visible(i.sell, false);
    p.set_visible(i.box_freeplay, false);
    p.set_text(i.help, "");
}

const std::string& Hud::info_unit() const {
    static const std::string none;
    return info_panel_.unit ? info_panel_.unit->id : none;
}

const model::UnitEntry* Hud::preview_vehicle() const {
    const auto& s = slot(Part::VehicleInfo);
    const auto* u = info_panel_.unit;
    if (!s.shown || info_panel_.icon < 0 || !u || !u->vehicle || u->prototype.empty()) return nullptr;
    return u;
}

void Hud::set_vehicle_preview(std::uint32_t texture) {
    if (info_panel_.icon >= 0) {
        slot(Part::VehicleInfo).panel.node(info_panel_.icon).preview_texture = texture;
    }
}

const std::vector<std::string>& Hud::info_crew() const {
    return info_panel_.seats;
}

bool Hud::open_info(const std::string& unit) {
    InfoPanel& info = info_panel_;
    if (unit.empty()) {
        info.unit = nullptr;
        return true;
    }
    for (const model::UnitEntry* u : listed_units()) {
        if (eq(u->id, unit)) {
            if (info.unit != u) {
                info.count = 1;
                info.seats = catalog_ ? catalog_->default_crew(*u) : std::vector<std::string>{};
                info.options = catalog_ ? catalog_->personnel_of(*u) : std::vector<const model::UnitEntry*>{};
                purchase_.add_info_unit = u;
                purchase_.first_line = 0;
            }
            info.unit = u;
            return true;
        }
    }
    return false;
}

void Hud::show_info(const HudData& data) {
    Purchase& pur = purchase_;
    if (data.fleet != pur.fleet) {
        pur.fleet = data.fleet;
        fill_vehicle_list(); // the owned counts
    }
    pur.money = data.money;
    show_add_info(data);
    show_trade(data);

    Panel& p = slot(Part::VehicleInfo).panel;
    InfoPanel& i = info_panel_;
    if (p.empty() || !i.unit) {
        return;
    }
    const model::UnitEntry& u = *i.unit;
    const model::StringTable& strings = resources_->strings();
    auto set_image = [&p](int node, const std::string& image, std::optional<model::UiColor> colour = {}) {
        if (node < 0) {
            return;
        }
        p.set_visible(node, !image.empty());
        auto& shown = p.node(node).image;
        if (!image.empty() && (!shown || *shown != image)) {
            shown = image;
        }
        p.node(node).image_color = colour;
    };
    set_image(i.icon, u.portrait.empty() ? u.button_images[0] : u.portrait);
    if (i.icon >= 0 && !p.node(i.icon).visible) {
        // No picture: the button stays, empty, so that a click still describes the unit.
        p.set_visible(i.icon, true);
        p.node(i.icon).image.reset();
    }
    std::string name = "ID_NAME_" + u.id; // "HT Hydro tank"
    if (!strings.find(name)) {
        name = u.id;
        if (catalog_) {
            if (const auto it = catalog_->portraits.find(model::unit_prototype_key(u.prototype));
                it != catalog_->portraits.end()) {
                if (auto text = model::portrait_name(strings, it->second); !text.empty()) {
                    name = std::move(text);
                }
            }
        }
    }
    p.set_text(i.name, name);

    // Deployment costs: the vehicle and the persons in its seats.
    const std::int64_t cost = catalog_ ? catalog_->deployment_cost(u, i.seats) : u.price;
    p.set_text(i.price, money_text(cost));
    const HudFleetUnit* f = fleet_unit(u);
    const bool fleet = pur.fleet && pur.fleet->active;
    const int at_base = f ? std::max(0, f->owned - f->deployed) : 0;
    if (f) {
        p.set_text(i.active, std::to_string(f->deployed) + "/" + std::to_string(f->owned));
    } else {
        p.set_text(i.active, data.info_active >= 0 ? std::to_string(data.info_active) : "");
    }
    // How many to send: no more than are at the base (with a fleet), else the file's count.
    const int most = fleet ? std::max(1, at_base) : u.count > 0 ? u.count : 9;
    i.count = std::clamp(i.count, 1, most);
    p.set_text(i.count_text, std::to_string(i.count));
    if (i.count_up >= 0) {
        p.node(i.count_up).enabled = i.count < most;
    }
    if (i.count_down >= 0) {
        p.node(i.count_down).enabled = i.count > 1;
    }
    const std::int64_t left = static_cast<std::int64_t>(data.money) - cost * i.count;
    p.set_visible(i.box_freeplay, fleet);
    p.set_visible(i.box_mission, !fleet || i.box_freeplay < 0);
    for (const auto& [budget, remaining] : {std::pair{i.budget, i.remaining}, std::pair{i.budget_fp, i.remaining_fp}}) {
        p.set_text(budget, money_text(data.money));
        p.set_text(remaining, money_text(left));
        if (remaining >= 0) {
            p.node(remaining).blink = left < 0;
        }
    }
    if (fleet) {
        p.set_text(i.parking,
                   std::to_string(pur.fleet->free_spaces) + "/" + std::to_string(pur.fleet->parking));
    }
    // Buy and sell: with a fleet. Buying needs a free space and the money (**likely**), selling
    // a vehicle at the base.
    p.set_visible(i.buy, f != nullptr);
    p.set_visible(i.sell, f != nullptr);
    // A script can take a unit, or one of the crew, out of service.
    const bool available = !pur.fleet || pur.fleet->available(u.id);
    const bool crew_available = !pur.fleet || std::all_of(i.seats.begin(), i.seats.end(), [&](const auto& seat) {
        return pur.fleet->available(seat);
    });
    if (f && i.buy >= 0) {
        p.node(i.buy).enabled = available && pur.fleet->free_spaces > 0 && data.money >= f->buy_price;
    }
    if (f && i.sell >= 0) {
        p.node(i.sell).enabled = at_base > 0;
    }
    // Sending: one at the base (with a fleet) and the money for it.
    const bool can_send = available && crew_available && (!fleet || at_base > 0) && data.money >= cost;
    for (const int b : {i.send, i.send_target}) {
        if (b >= 0) {
            p.node(b).blink = b == i.send ? data.send_blink : data.target_blink;
            p.node(b).enabled = can_send;
        }
    }

    // The seats: who sits in them, then the empty ones it has; the person types it can seat.
    const std::size_t seats = u.space > 0 ? static_cast<std::size_t>(u.space) : i.seats.size();
    const std::string empty_seat = i.options.empty() ? std::string() : i.options.front()->icon_images[0];
    for (std::size_t c = 0; c < i.crew.size(); ++c) {
        if (c < i.seats.size()) {
            const model::UnitEntry* person = catalog_ ? catalog_->find(i.seats[c]) : nullptr;
            set_image(i.crew[c], person ? person->icon_images[0] : std::string());
        } else if (c < seats) {
            set_image(i.crew[c], empty_seat, kEmptySeat);
        } else {
            set_image(i.crew[c], std::string());
        }
        if (i.optional_crew[c] >= 0) {
            p.node(i.optional_crew[c]).blink = c < i.options.size() && eq(i.options[c]->id, data.crew_blink);
        }
        set_image(i.optional_crew[c], c < i.options.size() ? i.options[c]->icon_images[0] : std::string());
        const model::EquipmentEntry* e =
            catalog_ && c < u.equipment.size() ? catalog_->find_equipment(u.equipment[c]) : nullptr;
        set_image(i.equipment[c], e ? e->icon_images[0] : std::string());
    }
    // The status line under the pointer.
    std::string help;
    if (hover_part_ == Part::VehicleInfo) {
        const int under = p.hover().node;
        for (std::size_t c = 0; c < i.crew.size(); ++c) {
            if (under >= 0 && under == i.crew[c] && c < i.seats.size()) {
                help = "ID_STATIC_HELP_REMOVE_CREW"; // "Left-click: Get out. Right-click: Info"
            } else if (under >= 0 && under == i.optional_crew[c] && c < i.options.size()) {
                help = "ID_STATIC_HELP_ADD_CREW"; // "Left-click: Enter. Right-click: Info"
            }
        }
    }
    p.set_text(i.help, help);
}

void Hud::clicked_info(const Panel::Hit& hit, bool right, HudEvents& out) {
    InfoPanel& info = info_panel_;
    Panel& p = slot(Part::VehicleInfo).panel;
    if (!info.unit) {
        return;
    }
    const std::string& id = p.id(hit.node);
    if (eq(id, "btnCancel")) {
        info.unit = nullptr;
        return;
    }
    if (!p.node(hit.node).enabled) {
        return;
    }
    const auto describe = [this](const model::UnitEntry* u) {
        if (u) {
            purchase_.add_info_unit = u;
            purchase_.add_info_open = true;
            purchase_.first_line = 0;
        }
    };
    // A person in a seat gets out; a person type gets in, while there is a free seat. A right
    // click describes either in the info panel.
    for (std::size_t c = 0; c < info.crew.size(); ++c) {
        if (hit.node == info.crew[c] && c < info.seats.size()) {
            if (right) {
                describe(catalog_ ? catalog_->find(info.seats[c]) : nullptr);
            } else {
                info.seats.erase(info.seats.begin() + static_cast<std::ptrdiff_t>(c));
            }
            return;
        }
        if (hit.node == info.optional_crew[c] && c < info.options.size()) {
            const model::UnitEntry* person = info.options[c];
            if (right) {
                describe(person);
            } else if (info.unit->space <= 0 || info.seats.size() < static_cast<std::size_t>(info.unit->space)) {
                info.seats.push_back(person->id);
            }
            return;
        }
    }
    if (right) {
        return;
    }
    if (hit.node == info.icon) {
        describe(info.unit);
    } else if (hit.node == info.info) {
        purchase_.add_info_open = !purchase_.add_info_open;
    } else if (hit.node == info.buy || hit.node == info.sell) {
        purchase_.trade_kind = hit.node == info.buy ? Trade::Buy : Trade::Sell;
        purchase_.trade_unit = info.unit;
    } else if (hit.node == info.count_up) {
        ++info.count; // show_info keeps it within what can be sent
    } else if (hit.node == info.count_down) {
        info.count = std::max(1, info.count - 1);
    } else if (hit.node == info.send || hit.node == info.send_target) {
        out.call_unit = info.unit->id;
        out.call_count = info.count;
        out.call_to_target = info.unit->target_only || hit.node == info.send_target;
        out.call_crew = info.seats;
        out.call_crew_chosen = true;
        info.unit = nullptr;
    }
}

// --- The info panel and the dialog -----------------------------------------------

void Hud::init_purchase(HudDialogs& dialogs) {
    Purchase& p = purchase_;
    if (dialogs.add_info) {
        p.add_info = Panel(std::move(*dialogs.add_info), *resources_);
        Panel& a = p.add_info;
        p.name = a.find("textAddInfoName");
        p.icon = a.find("bmpAddInfoIcon");
        p.model = a.find("bmpAddInfoModel");
        p.price = a.find("textAddInfoPrice");
        p.counter = a.find("textAddInfoCounter");
        p.text_window = a.find("textwindow");
        p.text_template = a.find("texttemplate");
        p.slider = a.find("sliderInfo");
        p.scroll_up = a.find("btnScrollUp");
        p.scroll_down = a.find("btnScrollDown");
        p.close = a.find("btnCloseAddInfo");
        a.set_visible(p.model, false);         // the 3D picture: the big picture stands in
        a.set_visible(p.text_template, false); // drawn by draw_purchase, word by word
        if (p.slider >= 0) {
            const model::UiElement& e = *a.node(p.slider).element;
            const auto& normal = e.states[static_cast<std::size_t>(model::UiState::Normal)];
            if (normal && normal->image) {
                p.knob_image = *normal->image;
            } else if (e.look.image) {
                p.knob_image = *e.look.image;
            }
            if (const std::string* h = e.attribute("knobHeight")) {
                p.knob_height = std::clamp(static_cast<float>(std::atof(h->c_str())), 4.0f, 200.0f);
            }
            a.set_visible(p.slider, false); // the knob alone is drawn
        }
    }
    if (dialogs.buy_sell) {
        p.trade = Panel(std::move(*dialogs.buy_sell), *resources_);
        Panel& t = p.trade;
        p.t_title = t.find("textObjectTitle");
        p.t_name = t.find("textObjectName");
        p.t_parking_title = t.find("textParkingTitle");
        p.t_parking = t.find("textParking");
        p.t_price_title = t.find("textPriceTitle");
        p.t_price = t.find("textPriceValue");
        p.t_budget_title = t.find("textBudgetTitle");
        p.t_budget = t.find("textBudgetValue");
        p.t_message = t.find("textMessage");
        p.t_ok = t.find("btnOk");
        p.t_cancel = t.find("btnClose");
        t.set_visible(t.find("bmpModalDialogBG"), false); // darkened over the whole screen instead
    }
}

const std::string& Hud::add_info_unit() const {
    static const std::string none;
    return purchase_.add_info_shown && purchase_.add_info_unit ? purchase_.add_info_unit->id : none;
}

Hud::Trade Hud::trade() const {
    return purchase_.trade_kind;
}

UiRect Hud::add_info_rect(const std::string& id) const {
    const Purchase& p = purchase_;
    const int n = p.add_info_shown ? p.add_info.find(id) : -1;
    return n < 0 ? UiRect{} : on_screen(p.add_info_at, p.add_info.rect(n));
}

UiRect Hud::trade_rect(const std::string& id) const {
    const Purchase& p = purchase_;
    const int n = p.trade_kind != Trade::None && !p.trade.empty() ? p.trade.find(id) : -1;
    return n < 0 ? UiRect{} : on_screen(p.trade_at, p.trade.rect(n));
}

int Hud::add_info_lines() const {
    return static_cast<int>(purchase_.lines.size());
}

void Hud::place_purchase(float width, float height) {
    Purchase& p = purchase_;
    const Slot& info = slot(Part::VehicleInfo);
    // Right of the purchase panel, where its dialog says (x 475 of the 1024-wide layout).
    p.add_info_at.scale = info.at.scale;
    p.add_info_at.x = info.at.sx(dialog_x(p.add_info));
    p.add_info_at.y = info.at.sy(dialog_y(p.add_info));
    p.add_info_shown = !p.add_info.empty() && p.add_info_open && p.add_info_unit && info_panel_.unit &&
                       info.shown && !info.panel.empty();
    // The dialog in the middle of the screen.
    if (!p.trade.empty()) {
        const UiRect r = p.trade.rect(0);
        p.trade_at.scale = scale_;
        p.trade_at.x = width * 0.5f - r.width() * 0.5f * scale_;
        p.trade_at.y = height * 0.5f - r.height() * 0.5f * scale_;
    }
}

bool Hud::update_purchase(const HudInput& input, HudEvents& out) {
    Purchase& p = purchase_;
    if (p.trade.empty()) {
        p.trade_kind = Trade::None;
    }
    // What is under the pointer: the dialog takes everything while it is open.
    int over = 0;
    Panel::Hit hit;
    if (p.trade_kind != Trade::None) {
        over = 2;
        hit = p.trade.pick(input.mouse_x, input.mouse_y, p.trade_at);
    } else if (p.add_info_shown) {
        if (const Panel::Hit h = p.add_info.pick(input.mouse_x, input.mouse_y, p.add_info_at)) {
            over = 1;
            hit = h;
        }
    }
    if (over == 1 && input.wheel != 0) {
        p.first_line += input.wheel > 0 ? -1 : 1; // kept in range when drawn
    }
    if (over != 0 && input.left_pressed && p.held == 0) {
        p.held = over;
        p.held_hit = hit;
    }
    p.add_info.set_hover(over == 1 ? hit : Panel::Hit{});
    p.trade.set_hover(over == 2 ? hit : Panel::Hit{});
    p.add_info.set_held(p.held == 1 ? p.held_hit : Panel::Hit{});
    p.trade.set_held(p.held == 2 ? p.held_hit : Panel::Hit{});
    const int held = p.held;
    if (held != 0 && input.left_released) {
        if (held == over && hit && hit.node == p.held_hit.node) {
            Panel& panel = held == 1 ? p.add_info : p.trade;
            const std::string& id = panel.id(hit.node);
            if (held == 1) {
                if (hit.node == p.close) {
                    p.add_info_open = false;
                } else if (hit.node == p.scroll_up) {
                    --p.first_line;
                } else if (hit.node == p.scroll_down) {
                    ++p.first_line;
                }
            } else if (hit.node == p.t_ok && panel.node(hit.node).enabled && p.trade_unit) {
                (p.trade_kind == Trade::Buy ? out.buy_unit : out.sell_unit) = p.trade_unit->id;
                p.trade_kind = Trade::None;
            } else if (hit.node == p.t_cancel || eq(id, "btnClose")) {
                p.trade_kind = Trade::None;
            }
        }
        p.held = 0;
        p.held_hit = {};
    } else if (held != 0 && !input.left_down && !input.left_pressed) {
        p.held = 0; // the release was missed
        p.held_hit = {};
    }
    return over != 0 || held != 0;
}

void Hud::purchase_tooltip() {
    Purchase& p = purchase_;
    if (p.trade_kind != Trade::None) {
        tooltip_ = nullptr;
        return;
    }
    if (p.add_info_shown) {
        const Panel::Hit h = p.add_info.hover();
        if (h.node >= 0) {
            const std::string& tip = p.add_info.node(h.node).element->tooltip;
            tooltip_ = tip.empty() ? nullptr : &tip;
            return;
        }
    }
    const InfoPanel& i = info_panel_;
    const Slot& s = slot(Part::VehicleInfo);
    if (hover_part_ != Part::VehicleInfo || !i.unit || s.panel.empty()) {
        return;
    }
    const int under = s.panel.hover().node;
    if (under < 0) {
        return;
    }
    const model::StringTable& strings = resources_->strings();
    // Buy and sell name their price: "Buy Cost Price: 30.000,-" (shot 090612).
    if (const HudFleetUnit* f = fleet_unit(*i.unit); f && (under == i.buy || under == i.sell)) {
        const bool buy = under == i.buy;
        p.tooltip = strings.text(buy ? "ID_TOOLTIP_BUY" : "ID_TOOLTIP_SELL") + " " +
                    strings.text(buy ? "ID_FREEPLAY_BUY_PRICE" : "ID_FREEPLAY_SELL_PRICE") + " " +
                    money_text(buy ? f->buy_price : f->sell_price);
        tooltip_ = &p.tooltip;
        return;
    }
    // A person names itself ("Marksman", shot 090747).
    for (std::size_t c = 0; c < i.crew.size(); ++c) {
        const model::UnitEntry* person = nullptr;
        if (under == i.crew[c] && c < i.seats.size() && catalog_) {
            person = catalog_->find(i.seats[c]);
        } else if (under == i.optional_crew[c] && c < i.options.size()) {
            person = i.options[c];
        }
        if (person) {
            p.tooltip = "ID_TOOLTIP_" + person->id;
            if (!strings.find(p.tooltip)) {
                p.tooltip = "ID_NAME_" + person->id;
            }
            tooltip_ = &p.tooltip;
            return;
        }
    }
}

void Hud::show_add_info(const HudData& data) {
    Purchase& p = purchase_;
    if (!p.add_info_shown || p.add_info.empty()) {
        return;
    }
    Panel& a = p.add_info;
    const model::UnitEntry& u = *p.add_info_unit;
    const model::StringTable& strings = resources_->strings();
    std::string name = "ID_NAME_" + u.id;
    a.set_text(p.name, strings.find(name) ? name : u.id);
    if (p.icon >= 0) {
        const std::string& picture = u.portrait.empty() ? u.button_images[0] : u.portrait;
        a.set_visible(p.icon, !picture.empty());
        a.node(p.icon).image = picture;
    }
    // Its own costs: a vehicle's without its crew (2.500,- for the water tender, shot 090718),
    // a person's.
    a.set_text(p.price, money_text(u.price));
    if (const HudFleetUnit* f = fleet_unit(u)) {
        a.set_text(p.counter, std::to_string(f->deployed) + "/" + std::to_string(f->owned));
    } else {
        a.set_text(p.counter, data.add_info_active >= 0 ? std::to_string(data.add_info_active) : "");
    }
    const std::string text_id = "ID_PURPOSE_" + u.id;
    if (text_id != p.shown_text_id) {
        p.shown_text_id = text_id;
        p.first_line = 0;
        layout_add_info_text();
    }
    // Scrolled no further than the last lines.
    const float window = p.text_window >= 0 ? p.add_info.rect(p.text_window).height() : 0.0f;
    const int visible = std::max(1, static_cast<int>(window / p.line_height));
    p.first_line = std::clamp(p.first_line, 0, std::max(0, static_cast<int>(p.lines.size()) - visible));
}

void Hud::layout_add_info_text() {
    Purchase& p = purchase_;
    p.lines.clear();
    render::UiTextStyle style;
    if (p.text_window < 0 || p.text_template < 0 || !p.add_info.text_style(p.text_template, 1.0f, style) ||
        !style.font) {
        return;
    }
    const model::StringTable& strings = resources_->strings();
    const std::string* text = strings.find(p.shown_text_id);
    if (!text) {
        return;
    }
    const float width = p.add_info.rect(p.text_window).width() - 4;
    p.line_height = std::max(1.0f, style.font->line_height() * style.scale + style.line_spacing * style.scale);
    // Word by word: a word keeps its run's colour and link; a line ends where the next word does
    // not fit, or at a line break.
    Purchase::Line line;
    float x = 0;
    const auto end_line = [&] {
        p.lines.push_back(std::move(line));
        line = {};
        x = 0;
    };
    for (const InfoTextRun& run : parse_info_text(*text)) {
        if (run.line_break) {
            end_line();
            continue;
        }
        std::size_t i = 0;
        while (i < run.text.size()) {
            // A word and the spaces after it.
            std::size_t end = run.text.find(' ', i);
            end = end == std::string::npos ? run.text.size() : run.text.find_first_not_of(' ', end);
            end = end == std::string::npos ? run.text.size() : end;
            std::string word = run.text.substr(i, end - i);
            i = end;
            std::string trimmed = word;
            while (!trimmed.empty() && trimmed.back() == ' ') {
                trimmed.pop_back();
            }
            if (x > 0 && !trimmed.empty() && x + render::text_width(trimmed, style) > width) {
                end_line();
            }
            if (x == 0) { // no spaces at the start of a line
                word.erase(0, std::min(word.size(), word.find_first_not_of(' ')));
                if (word.empty()) {
                    continue;
                }
            }
            x += render::text_width(word, style);
            line.runs.push_back({std::move(word), run.colour, run.link, false});
        }
    }
    if (!line.runs.empty()) {
        end_line();
    }
}

void Hud::show_trade(const HudData& data) {
    Purchase& p = purchase_;
    if (p.trade_kind == Trade::None || p.trade.empty()) {
        return;
    }
    const model::UnitEntry* u = p.trade_unit;
    const HudFleetUnit* f = u ? fleet_unit(*u) : nullptr;
    if (!f) {
        p.trade_kind = Trade::None; // the fleet went away
        return;
    }
    const bool buy = p.trade_kind == Trade::Buy;
    Panel& t = p.trade;
    const model::StringTable& strings = resources_->strings();
    const std::string name = "ID_NAME_" + u->id;
    t.set_text(p.t_title, "ID_FREEPLAY_BUYSELL_VEHICLE");
    t.set_text(p.t_name, strings.find(name) ? name : u->id);
    t.set_text(p.t_parking, std::to_string(data.fleet ? data.fleet->free_spaces : 0));
    t.set_text(p.t_price_title, buy ? "ID_FREEPLAY_BUY_PRICE" : "ID_FREEPLAY_SELL_PRICE");
    t.set_text(p.t_price, money_text(buy ? f->buy_price : f->sell_price));
    t.set_text(p.t_budget_title, "ID_FREEPLAY_BUYSELL_BUDGET");
    t.set_text(p.t_budget, money_text(data.money));
    t.set_text(p.t_message, buy ? "ID_FREEPLAY_BUY_VEHICLE_MESSAGE" : "ID_FREEPLAY_SELL_VEHICLE_MESSAGE");
    t.set_text(p.t_ok, buy ? "ID_FREEPLAY_BUY" : "ID_FREEPLAY_SELL");
    if (p.t_ok >= 0) {
        const bool fits = data.fleet && data.fleet->available(u->id) && data.fleet->free_spaces > 0 &&
                          data.money >= f->buy_price;
        t.node(p.t_ok).enabled = buy ? fits : f->owned - f->deployed > 0;
    }
}

void Hud::draw_purchase(render::UiDrawList& list, double time) const {
    const Purchase& p = purchase_;
    const UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
    if (p.add_info_shown) {
        p.add_info.draw(list, p.add_info_at, screen, time);
        // The description, from its first shown line, cut at the text window.
        render::UiTextStyle style;
        if (p.text_window >= 0 && p.text_template >= 0 && !p.lines.empty() &&
            p.add_info.text_style(p.text_template, p.add_info_at.scale, style)) {
            const UiRect window = p.add_info.rect(p.text_window);
            const UiRect clip = on_screen(p.add_info_at, window);
            const int visible = std::max(1, static_cast<int>(window.height() / p.line_height));
            const int most = std::max(0, static_cast<int>(p.lines.size()) - visible);
            const int first = std::clamp(p.first_line, 0, most);
            const std::uint32_t own = style.color;
            style.halign = model::UiHAlign::Left;
            style.valign = model::UiVAlign::Top;
            style.single_line = true;
            for (int l = 0; l < visible && first + l < static_cast<int>(p.lines.size()); ++l) {
                const float y = window.y0 + 2 + static_cast<float>(l) * p.line_height;
                float x = window.x0 + 2;
                for (const InfoTextRun& run : p.lines[static_cast<std::size_t>(first + l)].runs) {
                    style.color = info_colour(run.colour, own);
                    const float w = render::text_width(run.text, style) / std::max(p.add_info_at.scale, 1e-3f);
                    const UiRect box{p.add_info_at.sx(x), p.add_info_at.sy(y), p.add_info_at.sx(x + w + 2),
                                     p.add_info_at.sy(y + p.line_height)};
                    render::draw_text(list, run.text, box, style, clip);
                    x += w;
                }
            }
            // The scroll bar's knob, where the first line is.
            if (p.slider >= 0 && most > 0 && !p.knob_image.empty()) {
                if (const UiImage* img = resources_->image(p.knob_image); img && img->width > 0) {
                    const UiRect lane = p.add_info.rect(p.slider);
                    const float t = static_cast<float>(first) / static_cast<float>(most);
                    const float y0 = lane.y0 + t * std::max(0.0f, lane.height() - p.knob_height);
                    list.quad(on_screen(p.add_info_at, {lane.x0, y0, lane.x1, y0 + p.knob_height}), {0, 0, 1, 1},
                              img->texture, 0xffffffffu, screen);
                }
            }
        }
    }
    if (p.trade_kind != Trade::None && !p.trade.empty()) {
        // The dialog's file darkens its 1024 x 768 layout (black, half see-through); the whole
        // screen here.
        list.quad(screen, {0, 0, 1, 1}, 0, 0x80000000u, screen);
        p.trade.draw(list, p.trade_at, screen, time);
    }
}

} // namespace oe::ui
