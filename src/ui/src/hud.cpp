#include "oe/ui/hud.hpp"

#include "oe/ui/hud_minimap.hpp"

#include "oe/model/vehicle_type.hpp"
#include "panel_style.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <cstdio>
#include <span>
#include <utility>

namespace oe::ui {

namespace {
// The blocks of the original's VehicleType numbers by service, and the squad types of persons.
namespace vt = model::vehicle_type;
constexpr int kTechnicalFirst = vt::kBkf, kTechnicalLast = vt::kEkw;
constexpr int kThwFirst = vt::kBulldozer, kThwLast = vt::kThwRescueHeli;
constexpr int kFireFirst = 4, kFireLast = vt::kBoatTrailer; // 4: no name in the script API
constexpr int kPoliceFirst = vt::kPoliceCar, kPoliceLast = 18; // past 16: unnamed
constexpr int kAmbulanceFirst = vt::kAmbulanceItw, kAmbulanceLast = vt::kAmbulanceRtw;
constexpr int kFirefighterSquad = 1, kPoliceSquadType = 2, kParamedicSquad = 3;
constexpr bool between(int value, int first, int last) { return value >= first && value <= last; }
} // namespace

std::optional<RadarSymbol> unit_radar_symbol(model::Service service, bool player, bool vehicle, int type) {
    using S = model::Service;
    using R = RadarSymbol;
    if (service == S::Count) {
        if (!player) return std::nullopt;
        if (vehicle) {
            if (between(type, kFireFirst, kFireLast) || type == vt::kFireSquad) service = S::Fire;
            else if (between(type, kPoliceFirst, kPoliceLast) || type == vt::kPoliceSquad) service = S::Police;
            else if (between(type, kAmbulanceFirst, kAmbulanceLast) || type == vt::kEvacuationAircraft)
                service = S::Ambulance;
            else if (between(type, kTechnicalFirst, kTechnicalLast) || between(type, kThwFirst, kThwLast) ||
                     type == vt::kAllSquadVehicles)
                service = S::Technical;
            else return std::nullopt;
        } else {
            switch (type) {
            case kFirefighterSquad: service = S::Fire; break;
            case kPoliceSquadType: service = S::Police; break;
            case kParamedicSquad: service = S::Ambulance; break;
            default: service = S::Technical; break;
            }
        }
    }
    switch (service) {
    case S::Fire: return vehicle ? R::FireVehicle : R::FirePerson;
    case S::Police: return vehicle ? R::PoliceVehicle : R::PolicePerson;
    case S::Ambulance: return vehicle ? R::AmbulanceVehicle : R::AmbulancePerson;
    default: return vehicle ? R::TechnicalVehicle : R::TechnicalPerson;
    }
}

namespace {

using model::UiKind;
using render::UiRect;
using Part = Hud::Part;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool eq(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

// "btnGroup3" with prefix "btnGroup" -> 3; -1 if the id is not prefix + number.
int numbered(std::string_view id, std::string_view prefix) {
    if (id.size() <= prefix.size() || !eq(id.substr(0, prefix.size()), prefix)) {
        return -1;
    }
    int n = 0;
    for (const char c : id.substr(prefix.size())) {
        if (c < '0' || c > '9') {
            return -1;
        }
        n = n * 10 + (c - '0');
    }
    return n;
}

// "base:UI/Game/Radar/cam1_on.dds" -> "base:UI/Game/Radar/cam1" + suffix.
std::string with_suffix(const std::string& on_image, std::string_view suffix) {
    const std::string_view tail = "_on.dds";
    if (on_image.size() < tail.size() || !eq(std::string_view(on_image).substr(on_image.size() - tail.size()), tail)) {
        return on_image;
    }
    return on_image.substr(0, on_image.size() - tail.size()) + std::string(suffix);
}

const std::string* normal_image(const model::UiElement& e) {
    const auto& n = e.states[static_cast<std::size_t>(model::UiState::Normal)];
    if (n && n->image) {
        return &*n->image;
    }
    return e.look.image ? &*e.look.image : nullptr;
}

std::string thousands(std::int64_t v) {
    const bool negative = v < 0;
    std::string digits = std::to_string(negative ? -v : v);
    std::string out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) {
            out += ',';
        }
        out += digits[i];
    }
    return negative ? "-" + out : out;
}

// "07:33", as the original writes the time of day (two digits for the hour, `090708`).
std::string time_of_day(double seconds) {
    const auto m = static_cast<long long>(std::max(0.0, seconds)) / 60;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld", (m / 60) % 24, m % 60);
    return buf;
}

std::string clock(double seconds) {
    const auto s = static_cast<long long>(std::max(0.0, seconds));
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld", s / 3600, (s / 60) % 60, s % 60);
    return buf;
}

constexpr const char* kServiceButtons[] = {"btnFireDept", "btnPolice", "btnAmbulance", "btnTHW"};
constexpr const char* kLayerButtons[] = {"radar_fires", "radar_injuries", "radar_men", "radar_vehicles"};
constexpr const char* kSymbolStyles[] = {
    "firedeptvehicle", "firedeptperson",         "policevehicle",         "policeperson",
    "ambulancevehicle", "ambulanceperson",       "civilprotectionvehicle", "civilprotectionperson",
    "fire",            "injured",                "gangster",              "missionspot"};
static_assert(std::size(kSymbolStyles) == static_cast<std::size_t>(RadarSymbol::Count));

RadarLayer layer_of(RadarSymbol s) {
    switch (s) {
    case RadarSymbol::Fire:
        return RadarLayer::Fires;
    case RadarSymbol::Injured:
        return RadarLayer::Injured;
    case RadarSymbol::FirePerson:
    case RadarSymbol::PolicePerson:
    case RadarSymbol::AmbulancePerson:
    case RadarSymbol::TechnicalPerson:
    case RadarSymbol::Gangster:
        return RadarLayer::People;
    default:
        return RadarLayer::Vehicles;
    }
}

// A text of the game's tables, or `fallback` where a mod's tables lack it.
const std::string& game_text(UiResources* resources, const char* id, const std::string& fallback) {
    const std::string* t = resources ? resources->strings().find(id) : nullptr;
    return t ? *t : fallback;
}

// Front to back, for the pointer.
constexpr Part kPickOrder[] = {Part::VehicleInfo, Part::VehicleBrowser, Part::Navigator, Part::Infobar, Part::Radar,
                               Part::Basewindow};

} // namespace

Hud::Hud(HudDialogs dialogs, UiResources& resources, const model::UnitCatalog* catalog)
    : resources_(&resources), catalog_(catalog) {
    init_slot(Part::Navigator, dialogs.navigator, "bg");
    init_slot(Part::Infobar, dialogs.infobar, "bg");
    init_slot(Part::Radar, dialogs.radar, "radarbackground");
    init_slot(Part::Basewindow, dialogs.basewindow, "background");
    init_slot(Part::VehicleBrowser, dialogs.vehicle_browser, "bmpWndBackground");
    init_slot(Part::VehicleInfo, dialogs.vehicle_info, "bmpWndBackground");
    if (dialogs.help_text) {
        help_ = Panel(std::move(*dialogs.help_text), resources);
        ids_.help_text = help_.find("helptext");
    }
    // The game-speed sign: only where the dialog puts it (x 160, y 150 in the base game); its
    // one picture (`speedicon`) has none of its own, the game sets speed0..2.dds.
    if (dialogs.game_speed) {
        speed_x_ = static_cast<float>(dialogs.game_speed->root.x.value_or(160));
        speed_y_ = static_cast<float>(dialogs.game_speed->root.y.value_or(150));
    }

    Panel& radar = slot(Part::Radar).panel;
    if (!radar.empty()) {
        radar_map_ = radar.find("radar_map");
        radar_square_ = radar.find("radar_square");
        radar_display_ = radar.find("radardisplay");
        for (const auto& c : radar.dialog().root.children) {
            if (c.kind != UiKind::Style) {
                continue;
            }
            for (std::size_t s = 0; s < std::size(kSymbolStyles); ++s) {
                if (eq(c.type, kSymbolStyles[s])) {
                    symbol_styles_[s] = &c;
                }
            }
        }
    }

    // Parts of the panels the game fills at run time that OpenEmery does not yet:
    // hidden until they have something to show.
    // The command and equipment buttons have no pictures of their own: the selection's
    // commands give them theirs.
    command_ids_.fill(-1);
    equipment_ids_.fill(-1);
    Panel& nav = slot(Part::Navigator).panel;
    if (!nav.empty()) {
        for (int i = 0; i < 10; ++i) {
            equipment_ids_[static_cast<std::size_t>(i)] = nav.find("buttonEqu" + std::to_string(i));
            nav.set_visible(equipment_ids_[static_cast<std::size_t>(i)], false);
        }
        for (int i = 0; i < 20; ++i) {
            command_ids_[static_cast<std::size_t>(i)] = nav.find("button" + std::to_string(i));
            nav.set_visible(command_ids_[static_cast<std::size_t>(i)], false);
        }
    }
    Panel& info = slot(Part::Infobar).panel;
    if (!info.empty()) {
        auto init_grid = [&](SeatGrid& grid, const std::string& path) {
            grid.box = info.find(path);
            info.set_visible(grid.box, false);
            for (std::size_t i = 0; i < grid.cells.size(); ++i) {
                auto& cell = grid.cells[i];
                const auto seat = path + "/seat" + std::to_string(i);
                cell.button = info.find(seat);
                cell.health = info.find(seat + "state");
                if (cell.health >= 0) cell.bar = info.rect(cell.health);
            }
        };
        init_grid(passengers_, "dlg/passengers");
        init_grid(transports_, "dlg/transports");
        for (const char* id : {"dlg/selection/transrep",
                               "dlg/selection/transrepon", "dlg/selection/transprtw", "dlg/selection/transprtwon",
                               "dlg/selection/transprtwoff", "dlg/selection/transprhc", "dlg/selection/transprhcon",
                               "dlg/selection/transprhcoff", "dlg/selection/contam"}) {
            info.set_visible(info.find(id), false);
        }
    }
    Panel& base = slot(Part::Basewindow).panel;
    if (!base.empty()) {
        for (const char* id : {"boxQuests", "boxTipps", "boxScores", "boxObjectives", "map_Box"}) {
            base.set_visible(base.find(id), false);
        }
        for (int i = 0; i < 5; ++i) {
            ids_.tabs[static_cast<std::size_t>(i)] = base.find("btn" + std::to_string(i + 1));
        }
        ids_.ticker = base.find("boxMessageTicker/messagetext");
        ids_.ticker_box = base.find("boxMessageTicker");
        base.set_text(ids_.ticker, ""); // drawn by draw_ticker
    }

    if (!nav.empty()) {
        ids_.budget = nav.find("budget");
        ids_.timeofday = nav.find("timeofday");
        ids_.survivors = nav.find("survivors");
        ids_.countdown = nav.find("countdown");
        ids_.countdown_button = nav.find("btnCountdown");
        ids_.countdown_bg = nav.find("bmpCountdownBG");
        for (int i = 0; i < 4; ++i) {
            ids_.speed[static_cast<std::size_t>(i)] = nav.find("btnSpeed" + std::to_string(i));
            ids_.service[static_cast<std::size_t>(i)] = nav.find(kServiceButtons[i]);
        }
        ids_.group = nav.find("btnGroup");
    }
    if (!info.empty()) {
        info_.box = info.find("dlg/info");
        info_.flat = info.find("dlg/info/ekg/0");
        info_.pulse = info.find("dlg/info/ekg/1");
        info_.repair = info.find("dlg/info/repair");
        info_.health = info.find("dlg/info/selstate");
        info_.rtw_on = info.find("dlg/info/transprtwon");
        info_.rtw_off = info.find("dlg/info/transprtwoff");
        info_.rhc_on = info.find("dlg/info/transprhcon");
        info_.rhc_off = info.find("dlg/info/transprhcoff");
        if (info_.health >= 0) {
            info_.health_top = info.rect(info_.health).y0;
            info_.health_bottom = info.rect(info_.health).y1;
        }
        if (info_.pulse >= 0) {
            info_.pulse_x = info.rect(info_.pulse).x0;
        }
        ids_.selection = info.find("dlg/selection");
        ids_.portrait = info.find("dlg/selection/selected");
        ids_.health = info.find("dlg/selection/selstate");
        ids_.contam = info.find("dlg/selection/contam");
        ids_.status = info.find("infotext");
        if (ids_.health >= 0) {
            health_top_ = info.rect(ids_.health).y0;
            health_bottom_ = info.rect(ids_.health).y1;
        }
    }
    if (!radar.empty()) {
        for (std::size_t l = 0; l < std::size(kLayerButtons); ++l) {
            const int b = radar.find(kLayerButtons[l]);
            ids_.layer[l] = b;
            if (const std::string* on = b >= 0 ? normal_image(*radar.node(b).element) : nullptr) {
                layer_images_[l] = {with_suffix(*on, "_cl.dds"), with_suffix(*on, "_cl_ov.dds")};
            }
        }
        for (std::size_t c = 0; c < 3; ++c) {
            const int b = radar.find("radar_position" + std::to_string(c + 1));
            ids_.camera[c] = b;
            if (const std::string* on = b >= 0 ? normal_image(*radar.node(b).element) : nullptr) {
                camera_images_[c] = {with_suffix(*on, "_set_on.dds"), with_suffix(*on, "_set_ov.dds"),
                                     with_suffix(*on, "_set_cl.dds")};
            }
        }
    }
    Panel& browser = slot(Part::VehicleBrowser).panel;
    if (!browser.empty()) {
        ids_.list = browser.find("listVehicles");
    }
    init_info();
    init_purchase(dialogs);
    init_callouts();
}

const std::string& Hud::tooltip() const {
    static const std::string none;
    return tooltip_ ? *tooltip_ : none;
}

void Hud::init_slot(Part p, std::optional<model::UiDialog>& dialog, const char* background) {
    Slot& s = slot(p);
    if (!dialog) {
        s.shown = false;
        return;
    }
    s.panel = Panel(std::move(*dialog), *resources_);
    const int bg = s.panel.find(background);
    s.frame = bg >= 0 ? s.panel.opaque_rect(bg) : s.panel.rect(0);
    s.open = s.panel.find("btnOpen");
    s.close = s.panel.find("btnClose");
}

UiRect Hud::command_rect(int i) const {
    const Slot& s = slot(Part::Navigator);
    if (s.panel.empty() || i < 0 || i >= static_cast<int>(command_ids_.size()) ||
        command_ids_[static_cast<std::size_t>(i)] < 0) {
        return {};
    }
    const UiRect r = s.panel.rect(command_ids_[static_cast<std::size_t>(i)]);
    return {s.at.sx(r.x0), s.at.sy(r.y0), s.at.sx(r.x1), s.at.sy(r.y1)};
}

UiRect Hud::equipment_rect(int i) const {
    const Slot& s = slot(Part::Navigator);
    if (s.panel.empty() || i < 0 || i >= static_cast<int>(equipment_ids_.size()) ||
        equipment_ids_[static_cast<std::size_t>(i)] < 0) {
        return {};
    }
    const UiRect r = s.panel.rect(equipment_ids_[static_cast<std::size_t>(i)]);
    return {s.at.sx(r.x0), s.at.sy(r.y0), s.at.sx(r.x1), s.at.sy(r.y1)};
}

UiRect Hud::screen_rect(Part p) const {
    if (bar_ && (p == Part::Navigator || p == Part::Infobar)) {
        return p == Part::Navigator ? bar_->navigator : bar_->infobar;
    }
    if (bar_ && p == Part::Radar) {
        return bar_->radar;
    }
    const Slot& s = slot(p);
    if (s.panel.empty() || !s.shown) {
        return {};
    }
    return {s.at.sx(s.frame.x0), s.at.sy(s.frame.y0), s.at.sx(s.frame.x1), s.at.sy(s.frame.y1)};
}

void Hud::set_ui_scale(float s) {
    ui_scale_ = std::isfinite(s) ? std::clamp(s, kMinUiScale, kMaxUiScale) : 1.0f;
}

void Hud::place(float width, float height) {
    // The original was made for 1024 x 768 and stretches that over any screen. OpenEmery scales it
    // evenly instead (decided 2026-12-18): the panels keep their proportions and each sits at
    // the screen edge or corner the original puts it at, so a wider screen shows more of the
    // world (docs/formats/ui-xml.md "Scale"). The even scale fits the 1024 x 768 layout into the
    // screen: on 4:3 it fills it as the original's; on 16:10, 16:9 and 21:9 the panels are as high
    // as there, and the room left and right goes to the world. The player's UI scale multiplies it.
    width_ = width;
    height_ = height;
    scale_ = std::max(0.25f, std::min(width / 1024.0f, height / 768.0f) * ui_scale_);
    const float k = scale_;
    auto tab = [](const Slot& s) { return s.open >= 0 ? s.panel.rect(s.open) : s.frame; };

    // Bottom left: the navigator, its dialog at the left edge and its picture on the
    // bottom edge (mods leave part of the picture transparent: BFERF has no service
    // tabs). Collapsed, only its tab stays at the bottom edge.
    Slot& nav = slot(Part::Navigator);
    nav.shown = !navigator_hidden_ && !bar_;
    float bar_right = 0, bar_top = bar_ ? bar_->navigator.y0 : height;
    if (!nav.panel.empty() && nav.shown) {
        nav.at.scale = k;
        nav.at.x = 0;
        nav.at.y = collapsed(Part::Navigator) ? height - tab(nav).y1 * k : height - nav.frame.y1 * k;
        bar_right = nav.at.sx(nav.frame.x1);
        bar_top = nav.at.sy(nav.frame.y0);
    }
    // Bottom right: the selected unit, its picture's right edge on the screen's (629-1024 at
    // 1024 x 768, where it also touches the navigator); never over the navigator.
    Slot& info = slot(Part::Infobar);
    info.shown = !infobar_hidden_ && !bar_;
    if (!info.panel.empty()) {
        info.at.scale = k;
        info.at.x = std::max(bar_right - info.frame.x0 * k, width - info.frame.x1 * k);
        info.at.y = collapsed(Part::Infobar) ? height - tab(info).y1 * k : height - info.frame.y1 * k;
    }
    // Top right: the minimap. Collapsed, it slides up to its tab.
    Slot& radar = slot(Part::Radar);
    float radar_left = bar_ && !bar_->radar.empty() ? bar_->radar.x0 : width;
    radar.shown = !radar_hidden_ && !bar_;
    if (!radar.panel.empty()) {
        radar.at.scale = k;
        radar.at.x = width - radar.panel.rect(0).x1 * k;
        radar.at.y = collapsed(Part::Radar) ? -tab(radar).y0 * k : -radar.frame.y0 * k;
        radar_left = radar.at.sx(radar.panel.rect(0).x0);
    }
    // The messages panel at the top: centred on the screen, but never under the minimap, so at
    // 4:3 it ends where the minimap begins (164-774, as the original's). Collapsed, the message
    // line stays while a message runs on it (`092213`), else only the tab (`092518`).
    Slot& base = slot(Part::Basewindow);
    base.shown = !bar_;
    if (!base.panel.empty()) {
        base.at.scale = k;
        const UiRect r = base.panel.rect(0);
        base.at.x = std::min(width * 0.5f - (r.x0 + r.x1) * 0.5f * k, radar_left - r.x1 * k);
        float up = 0;
        if (collapsed(Part::Basewindow)) {
            const int ticker = base.panel.find("boxMessageTicker");
            up = ticker >= 0 && !ticker_.items().empty() ? base.panel.rect(ticker).y0 - 6 : tab(base).y0;
        }
        base.at.y = -up * k;
    }
    if (!help_.empty()) {
        const UiRect r = help_.rect(0);
        help_at_.scale = k;
        help_at_.x = width * 0.5f - (r.x0 + r.x1) * 0.5f * k;
        help_at_.y = bar_top - (r.y1 + 6) * k;
    }
    // Fit the list and purchase panel together above the navigator. Either picture can be
    // taller in a mod; reserve both heights even before a pick so the rows don't move.
    Slot& browser = slot(Part::VehicleBrowser);
    Slot& buy = slot(Part::VehicleInfo);
    const float room = std::min(height, bar_top);
    const float tallest = std::max(browser.frame.height(), buy.frame.height());
    const float fit = tallest > 0 ? std::clamp(room / tallest, 0.0f, k) : k;
    const float top = browser.panel.empty() ? 0 : std::max(0.0f, room - tallest * fit);
    if (!browser.panel.empty()) {
        browser.at = {-browser.frame.x0 * fit, top - browser.frame.y0 * fit, fit};
        browser.shown = room > 0 && service_ != model::Service::Count && !bar_;
    }
    // The dialog places its box at x 160 of the screen, where the list (165 wide) ends.
    if (!buy.panel.empty()) {
        buy.at = {browser.panel.empty() ? 0 : browser.at.x, top - buy.frame.y0 * fit, fit};
        buy.shown = room > 0 && info_panel_.unit != nullptr && (browser.panel.empty() || browser.shown);
    }
}

UiRect Hud::element_rect(Part p, const std::string& id) const {
    const Slot& s = slot(p);
    if (s.panel.empty() || !s.shown) {
        return {};
    }
    const int n = s.panel.find(id);
    if (n < 0) {
        return {};
    }
    const UiRect r = s.panel.rect(n);
    return {s.at.sx(r.x0), s.at.sy(r.y0), s.at.sx(r.x1), s.at.sy(r.y1)};
}

UiPlacement Hud::above_infobar(const UiRect& frame) const {
    const UiRect info = screen_rect(Part::Infobar);
    float bottom = info.empty() ? height_ : std::min(height_, info.y0);
    if (bar_) {
        bottom -= bar_->infobar_tab_height;
    } else if (!info.empty()) {
        const Slot& s = slot(Part::Infobar);
        const int tab = collapsed(Part::Infobar) ? s.open : s.close;
        if (tab >= 0) {
            bottom = std::min(bottom, s.at.sy(s.panel.rect(tab).y0));
        }
    }
    // At large UI scales the two right-hand panels can leave less than a full window between them.
    const UiRect upper = screen_rect(Part::Radar);
    const float gap = bottom - (upper.empty() ? 0 : std::max(0.0f, upper.y1));
    const float k = frame.height() > 0 ? std::clamp(gap / frame.height(), 0.0f, scale_) : scale_;
    return {width_ - frame.x1 * k, bottom - frame.y1 * k, k};
}

UiRect Hud::speed_sign_rect() const {
    const UiImage* img = speed_sign_ && resources_ ? resources_->image(speed_image_) : nullptr;
    if (!img || img->width <= 0) {
        return {};
    }
    // The top left corner of the screen, as the other panels at an even scale.
    const float x = speed_x_ * scale_, y = speed_y_ * scale_;
    return {x, y, x + static_cast<float>(img->width) * scale_, y + static_cast<float>(img->height) * scale_};
}

void Hud::open_service(model::Service s) {
    if (s != service_) {
        info_panel_.unit = nullptr;
    }
    service_ = s;
    fill_vehicle_list();
}

void Hud::run_ticker(const HudData& data) {
    const Panel& base = slot(Part::Basewindow).panel;
    render::UiTextStyle style;
    ticker_.advance(data.real_time - ticker_time_, data.ticker_speed);
    ticker_time_ = data.real_time;
    if (data.ticker.empty() || ids_.ticker_box < 0 || !base.text_style(ids_.ticker, 1.0f, style)) {
        return;
    }
    const float width = base.rect(ids_.ticker_box).width();
    for (const std::string& text : data.ticker) {
        ticker_.add(text, width,
                    [&](const std::string& shown) { return render::text_width(shown, style); });
    }
}

void Hud::draw_ticker(render::UiDrawList& list) const {
    const Slot& base = slot(Part::Basewindow);
    render::UiTextStyle style;
    if (ids_.ticker_box < 0 || !base.panel.text_style(ids_.ticker, base.at.scale, style)) {
        return;
    }
    style.halign = model::UiHAlign::Left;
    style.snap_x = false;
    const UiRect r = base.panel.rect(ids_.ticker_box);
    const UiRect strip{base.at.sx(r.x0), base.at.sy(r.y0), base.at.sx(r.x1), base.at.sy(r.y1)};
    for (const Ticker::Item& item : ticker_.items()) {
        if (item.x >= r.width()) {
            break; // not on the line yet, nor any behind it
        }
        const float x = base.at.sx(r.x0 + item.x);
        const float end = base.at.sx(r.x0 + item.x + item.width) + 2;
        render::draw_text(list, item.text, {x, strip.y0, end, strip.y1}, style, strip);
    }
}

void Hud::show_tasks(const HudData& data) {
    if (data.tasks == tasks_) {
        return;
    }
    // The first task opens the messages panel on it: Endless Game starts so, with the first
    // event in it (`090708`); BFERF, which has none at the start, keeps it closed (`092100`).
    // Whether later tasks open it again is **unknown**; they do not.
    if (!tasks_seen_ && !data.tasks.empty() && data.tasks.front().started >= 0) {
        tasks_seen_ = true;
        open_message_tab(0);
    }
    tasks_ = data.tasks;
    static const std::string kOpen = "STILL OPEN", kComplete = "COMPLETE", kFailed = "FAILED";
    task_texts_.clear();
    for (const TaskRow& t : tasks_) {
        TaskText x;
        if (t.started >= 0) x.label = time_of_day(t.started) + " ";
        x.label += resources_ ? resources_->strings().text(t.title) : t.title;
        switch (t.status) {
        case TaskStatus::Open:
            x.status = game_text(resources_, "ID_RUNNING", kOpen);
            break;
        case TaskStatus::Complete:
            x.status = game_text(resources_, "ID_SOLVED", kComplete);
            if (t.started >= 0) x.points = std::to_string(t.points);
            break;
        case TaskStatus::Failed:
            x.status = game_text(resources_, "ID_FAILED", kFailed);
            if (t.started >= 0) x.points = std::to_string(t.points);
            break;
        }
        x.colour = task_colour(t.status);
        task_texts_.push_back(std::move(x));
    }
}

void Hud::show_counters(const HudData& data) {
    Panel& nav = slot(Part::Navigator).panel;
    const double now = data.real_time;
    // The money blinks for a while when it changes (`090734`), and while a purchase is refused.
    if (data.money != shown_money_) {
        if (shown_money_ != INT64_MIN && data.state_known) {
            money_flash_until_ = now + kCounterFlashSeconds;
        }
        shown_money_ = data.money;
        nav.set_text(ids_.budget, thousands(data.money));
    }
    money_flash_ = data.money_blink || now < money_flash_until_;
    if (ids_.budget >= 0) {
        nav.node(ids_.budget).blink = money_flash_;
    }
    if (const auto minute = static_cast<long long>(std::max(0.0, data.time_of_day_seconds)) / 60;
        minute != shown_minute_) {
        shown_minute_ = minute;
        nav.set_text(ids_.timeofday, time_of_day(data.time_of_day_seconds));
    }
    if (data.injured != shown_injured_) {
        shown_injured_ = data.injured;
        nav.set_text(ids_.survivors, std::to_string(data.injured));
    }
    // The fourth field: a mission's countdown (red, as the file writes it), else free play's
    // score in white, which blinks red for a while when it changes (`090708`, `090734`).
    const bool countdown = data.countdown_seconds.has_value();
    const bool score = !countdown && data.score.has_value();
    nav.set_visible(ids_.countdown, countdown || score);
    nav.set_visible(ids_.countdown_button, countdown || score);
    nav.set_visible(ids_.countdown_bg, countdown || score);
    score_flash_ = false;
    if (countdown) {
        shown_score_ = INT64_MIN;
        if (const auto s = static_cast<long long>(std::max(0.0, *data.countdown_seconds)); s != shown_countdown_) {
            shown_countdown_ = s;
            nav.set_text(ids_.countdown, clock(*data.countdown_seconds));
        }
        if (ids_.countdown >= 0) {
            nav.node(ids_.countdown).text_color.reset();
            nav.node(ids_.countdown).blink = false;
        }
    } else if (score) {
        shown_countdown_ = -1;
        if (*data.score != shown_score_) {
            if (shown_score_ != INT64_MIN && data.state_known) {
                score_flash_until_ = now + kCounterFlashSeconds;
            }
            shown_score_ = *data.score;
            nav.set_text(ids_.countdown, std::to_string(*data.score));
        }
        score_flash_ = now < score_flash_until_;
        if (ids_.countdown >= 0) {
            nav.node(ids_.countdown).text_color = model::UiColor{}; // white; the file's red blinks
            nav.node(ids_.countdown).blink = score_flash_;
        }
    }
}

void Hud::show(const HudData& data) {
    run_ticker(data);
    show_tasks(data);
    // The game-speed sign, for a while after the speed changed: speed0 for 1x, speed1 for 2x,
    // speed2 for 4x (1x shows one triangle, `090734`, `092518`; **likely** for the others),
    // nothing while paused (**likely**).
    if (data.game_speed != shown_speed_) {
        if (shown_speed_ >= 0 && data.state_known) {
            speed_sign_until_ = data.real_time + kSpeedSignSeconds;
        }
        shown_speed_ = data.game_speed;
        const int n = data.game_speed <= 0 ? -1 : data.game_speed < 1.5f ? 0 : data.game_speed < 3 ? 1 : 2;
        speed_image_ = n < 0 ? std::string() : "mod:UI/Game/GameSpeedWindow/speed" + std::to_string(n) + ".dds";
    }
    speed_sign_ = !speed_image_.empty() && data.real_time < speed_sign_until_;
    help_.set_text(ids_.help_text, data.hint);
    help_shown_ = !data.hint.empty();
    show_info(data);

    // Navigator.
    Panel& nav = slot(Part::Navigator).panel;
    navigator_hidden_ = data.navigator_hidden;
    radar_hidden_ = data.radar_hidden;
    infobar_hidden_ = data.infobar_hidden;
    navigator_disabled_ = data.navigator_disabled;
    if (data.navigator_open_requests != open_requests_) {
        open_requests_ = data.navigator_open_requests;
        set_collapsed(Part::Navigator, false);
    }
    cursor_ = data.cursor;
    if (data.blinking_units != blinking_units_) {
        blinking_units_ = data.blinking_units;
        fill_vehicle_list();
    }
    if (!nav.empty()) {
        // Commands and equipment: one button each, its pictures by state.
        const Panel::Hit hover = hover_part_ == Part::Navigator ? nav.hover() : Panel::Hit{};
        const bool held_here = held_part_ == Part::Navigator && !held_right_;
        auto fill = [&](std::span<const int> ids, const std::vector<HudData::Command>& list, int& hovered) {
            hovered = -1;
            for (std::size_t i = 0; i < ids.size(); ++i) {
                const int b = ids[i];
                if (b < 0) {
                    continue;
                }
                const bool used = !data.action_hidden && i < list.size();
                nav.set_visible(b, used);
                if (!used) {
                    continue;
                }
                const HudData::Command& c = list[i];
                nav.node(b).blink = c.blink;
                const bool over = hover.node == b;
                if (over) {
                    hovered = static_cast<int>(i);
                }
                const std::size_t state = !c.enabled || !c.possible                       ? 3
                                          : (over && held_here && held_.node == b) || c.current ? 2
                                          : over                                         ? 1
                                                                                         : 0;
                const std::string& img = c.images[state].empty() ? c.images[0] : c.images[state];
                auto& image = nav.node(b).image;
                if (!image || *image != img) {
                    image = img;
                }
                nav.node(b).enabled = c.enabled && !navigator_disabled_;
            }
        };
        // With equipment, cell 0 is the Equip button and the rest shows the commands or,
        // while it is pressed, the equipment.
        if (data.equipment.empty() || data.selection_key != equip_key_) {
            equipment_open_ = false;
        }
        equip_key_ = data.selection_key;
        equip_shown_ = !data.equipment.empty();
        static const std::vector<HudData::Command> kNone;
        const std::span<const int> cells(command_ids_);
        if (equip_shown_) {
            HudData::Command& e = equip_button_.front();
            if (e.images != data.equip_images) {
                e.images = data.equip_images;
            }
            e.blink = data.equip_blink;
            e.current = equipment_open_;
            int over = -1;
            fill(cells.first(1), equip_button_, over);
            hovered_equip_ = over == 0;
            fill(cells.subspan(1), equipment_open_ ? kNone : data.commands, hovered_command_);
            fill(equipment_ids_, equipment_open_ ? data.equipment : kNone, hovered_equipment_);
        } else {
            hovered_equip_ = false;
            fill(cells, data.commands, hovered_command_);
            fill(equipment_ids_, kNone, hovered_equipment_);
        }
        show_counters(data);
        const int speed_button = data.game_speed <= 0 ? 0 : data.game_speed < 1.5f ? 1 : data.game_speed < 3 ? 2 : 3;
        for (int i = 0; i < 4; ++i) {
            if (const int b = ids_.speed[static_cast<std::size_t>(i)]; b >= 0) {
                nav.node(b).checked = i == speed_button;
            }
            if (const int b = ids_.service[static_cast<std::size_t>(i)]; b >= 0) {
                nav.node(b).checked = static_cast<int>(service_) == i;
                nav.node(b).enabled = data.service_enabled[static_cast<std::size_t>(i)] && !navigator_disabled_;
                nav.node(b).blink = data.service_blink[static_cast<std::size_t>(i)];
            }
        }
        if (ids_.group >= 0) {
            nav.node(ids_.group).checked = group_mode_;
        }
    }

    // Selected unit.
    Panel& info = slot(Part::Infobar).panel;
    if (!info.empty() && info_.box >= 0) {
        // The casualty box: a heartbeat strip that runs to the left (its picture holds four
        // beats in 128 texels each), a flat line for the dead, the repair picture for a
        // vehicle, and the life bar.
        const auto& c = data.casualty;
        info.set_visible(info_.box, c.has_value());
        if (c) {
            info.set_visible(info_.flat, !c->vehicle && c->dead);
            info.set_visible(info_.pulse, !c->vehicle && !c->dead);
            info.set_visible(info_.repair, c->vehicle);
            const bool living = !c->vehicle && !c->dead;
            info.set_visible(info_.rtw_on, living && c->by_ambulance);
            info.set_visible(info_.rtw_off, living && !c->by_ambulance);
            info.set_visible(info_.rhc_on, living && c->by_helicopter);
            info.set_visible(info_.rhc_off, living && !c->by_helicopter);
            if (info_.pulse >= 0 && !c->vehicle && !c->dead) {
                render::UiRect r = info.rect(info_.pulse);
                const float w = r.x1 - r.x0, period = w / 4;
                const float x = info_.pulse_x - static_cast<float>(std::fmod(data.real_time * 40.0, period));
                if (r.x0 != x) {
                    r.x1 = x + w;
                    r.x0 = x;
                    info.set_rect(info_.pulse, r);
                }
            }
            if (info_.health >= 0) {
                info.set_visible(info_.health, !c->dying || std::fmod(data.real_time, 0.5) < 0.25);
                const float health = std::clamp(c->health, 0.0f, 1.0f);
                render::UiRect r = info.rect(info_.health);
                const float y0 = info_.health_bottom - (info_.health_bottom - info_.health_top) * health;
                if (r.y0 != y0) {
                    r.y0 = y0;
                    info.set_rect(info_.health, r);
                }
            }
        }
    }
    if (!info.empty()) {
        const auto show_seats = [&](const SeatGrid& grid, const std::vector<HudData::Seat>& seats,
                                    bool crew) {
            const bool show_grid = data.selection && !seats.empty() && (crew || !data.casualty);
            info.set_visible(grid.box, show_grid);
            if (!show_grid || grid.box < 0) return;
            static const std::string empty = "mod:UI/Game/InfoBar/infoscreen_ico_leer.dds";
            static const std::array<std::string, 3> civil = {"mod:UI/Game/InfoBar/icon_civil_on.dds",
                                                            "mod:UI/Game/InfoBar/icon_civil_ov.dds",
                                                            "mod:UI/Game/InfoBar/icon_civil_cl.dds"};
            for (std::size_t i = 0; i < grid.cells.size(); ++i) {
                const auto& cell = grid.cells[i];
                const bool present = i < seats.size() && cell.button >= 0;
                info.set_visible(cell.button, present);
                info.set_visible(cell.health, present && seats[i].person && seats[i].health > 0);
                if (!present) continue;
                const auto& seat = seats[i];
                const bool over = info.hover().node == cell.button;
                const bool down = crew && held_part_ == Part::Infobar && held_.node == cell.button && !held_right_;
                const std::size_t state = !over ? 0 : down ? 2 : 1;
                const auto& icons = seat.images[0].empty() ? civil : seat.images;
                const auto& icon = seat.person ? (icons[state].empty() ? icons[0] : icons[state]) : empty;
                auto& image = info.node(cell.button).image;
                if (!image || *image != icon) image = icon;
                if (seat.person && cell.health >= 0) {
                    auto bar = cell.bar;
                    bar.y0 = bar.y1 - bar.height() * std::clamp(seat.health, 0.f, 1.f);
                    info.node(cell.health).rect = bar;
                }
                if (over && seat.person && !seat.name.empty()) {
                    seat_tip_ = seat.name;
                    tooltip_ = &seat_tip_;
                }
            }
        };
        show_seats(passengers_, data.passengers, true);
        show_seats(transports_, data.transports, false);
        info.set_visible(ids_.selection, data.selection.has_value());
        if (ids_.status >= 0) {
            auto& text = info.node(ids_.status).text;
            static const std::string kNone;
            const std::string& name = data.selection ? data.selection->name : kNone;
            if (!text || *text != name) {
                text = name;
            }
        }
        if (data.selection) {
            if (ids_.portrait >= 0) {
                auto& image = info.node(ids_.portrait).image;
                if (data.selection->portrait.empty()) {
                    image.reset();
                } else if (!image || *image != data.selection->portrait) {
                    image = data.selection->portrait;
                }
            }
            if (ids_.contam >= 0) {
                const std::string& picture = data.selection->contamination;
                info.set_visible(ids_.contam, !picture.empty());
                auto& image = info.node(ids_.contam).image;
                if (!picture.empty() && (!image || *image != picture)) {
                    image = picture;
                }
            }
            if (ids_.health >= 0) {
                // The bar shrinks from the top as health falls.
                const float health = std::clamp(data.selection->health, 0.0f, 1.0f);
                auto& r = info.node(ids_.health).rect;
                r.y1 = health_bottom_;
                r.y0 = health_bottom_ - (health_bottom_ - health_top_) * health;
            }
        }
    }

    // Minimap.
    Panel& radar = slot(Part::Radar).panel;
    if (!radar.empty()) {
        const UiRect shown =
            map_picture(data, data.minimap_image.empty() ? nullptr : resources_->image(data.minimap_image)).world;
        world_[0] = shown.x0;
        world_[1] = shown.y0;
        world_[2] = shown.x1;
        world_[3] = shown.y1;
        if (radar_map_ >= 0 && !data.minimap_image.empty()) {
            auto& n = radar.node(radar_map_);
            if (!n.image || *n.image != data.minimap_image) {
                if (const UiImage* img = resources_->image(data.minimap_image)) {
                    n.image = data.minimap_image;
                    // Without its margins, in its own shape and centred. Only a square picture without
                    // margins fills the radar. Symbols and drag input use the same rectangle.
                    const MapPicture part = map_picture(data, img);
                    n.image_x = static_cast<int>(part.pixels.x0);
                    n.image_y = static_cast<int>(part.pixels.y0);
                    n.image_width = static_cast<int>(part.pixels.width());
                    n.image_height = static_cast<int>(part.pixels.height());
                    if (!radar_map_full_) radar_map_full_ = radar.rect(radar_map_);
                    UiRect fit = *radar_map_full_;
                    if ((part.padded || img->width != img->height) && *n.image_width > 0 && *n.image_height > 0) {
                        const float scale = std::min(fit.width() / static_cast<float>(*n.image_width),
                                                     fit.height() / static_cast<float>(*n.image_height));
                        const float x = fit.x0 + (fit.width() - scale * static_cast<float>(*n.image_width)) * 0.5f;
                        const float y = fit.y0 + (fit.height() - scale * static_cast<float>(*n.image_height)) * 0.5f;
                        fit = {x, y, x + scale * static_cast<float>(*n.image_width),
                               y + scale * static_cast<float>(*n.image_height)};
                    }
                    radar.set_rect(radar_map_, fit);
                }
            }
        }
        if (radar_display_ >= 0 && radar_map_ >= 0) {
            const UiRect map = radar.rect(radar_map_);
            const float fx = (data.camera_x - world_[0]) / std::max(world_[2] - world_[0], 1e-3f);
            const float fy = (world_[3] - data.camera_y) / std::max(world_[3] - world_[1], 1e-3f);
            const UiRect d = radar.rect(radar_display_);
            const float cx = map.x0 + fx * map.width(), cy = map.y0 + fy * map.height();
            radar.set_rect(radar_display_, {cx - d.width() * 0.5f, cy - d.height() * 0.5f, cx + d.width() * 0.5f,
                                            cy + d.height() * 0.5f});
            radar.set_visible(radar_display_, fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1);
        }
        // The original view bitmap opens to the right. Camera yaw starts at north.
        if (radar_square_ >= 0)
            radar.node(radar_square_).image_rotation = data.camera_yaw - std::numbers::pi_v<float> / 2;
        symbols_.assign(data.symbols.begin(), data.symbols.end());
        markers_.assign(data.markers.begin(), data.markers.end());
        const Panel::Hit hover = hover_part_ == Part::Radar ? radar.hover() : Panel::Hit{};
        for (std::size_t l = 0; l < ids_.layer.size(); ++l) {
            const int b = ids_.layer[l];
            if (b < 0) {
                continue;
            }
            auto& image = radar.node(b).image;
            const std::string& on = layer_images_[l][hover.node == b ? 1 : 0];
            if (!layers_[l] || on.empty()) {
                image.reset();
            } else if (!image || *image != on) {
                image = on;
            }
        }
        for (std::size_t c = 0; c < ids_.camera.size(); ++c) {
            const int b = ids_.camera[c];
            if (b < 0) {
                continue;
            }
            auto& image = radar.node(b).image;
            const bool held = held_part_ == Part::Radar && held_.node == b;
            const std::string& set = camera_images_[c][held && hover.node == b ? 2 : hover.node == b ? 1 : 0];
            if (!data.camera_slots[c] || set.empty()) {
                image.reset();
            } else if (!image || *image != set) {
                image = set;
            }
        }
    }

    // Collapse tabs: "open" shows while collapsed, "close" while open.
    for (std::size_t p = 0; p < slots_.size(); ++p) {
        Slot& s = slots_[p];
        if (s.panel.empty()) {
            continue;
        }
        if (static_cast<Part>(p) == Part::Basewindow || static_cast<Part>(p) == Part::Navigator) {
            const bool base = static_cast<Part>(p) == Part::Basewindow;
            for (int button : {s.open, s.close}) {
                if (button < 0) continue;
                auto& node = s.panel.node(button);
                node.blink = base ? data.objectives_blink : data.open_close_blink;
                if (base) node.enabled = !data.objectives_locked && !(data.keep_open && button == s.close);
            }
        }
        s.panel.set_visible(s.open, collapsed_[p]);
        s.panel.set_visible(s.close, !collapsed_[p] || static_cast<Part>(p) == Part::VehicleBrowser);
    }
}

UiRect Hud::marker_rect(std::size_t i) const {
    const Slot& s = slot(Part::Radar);
    if (s.panel.empty() || !s.shown || radar_map_ < 0 || i >= markers_.size()) {
        return {};
    }
    const HudData::Marker& m = markers_[i];
    const UiRect map = s.panel.rect(radar_map_);
    const float ww = std::max(world_[2] - world_[0], 1e-3f), wh = std::max(world_[3] - world_[1], 1e-3f);
    const float fx = (m.x - world_[0]) / ww, fy = (world_[3] - m.y) / wh;
    if (!(fx >= 0 && fx <= 1 && fy >= 0 && fy <= 1)) {
        return {};
    }
    const float cx = s.at.sx(map.x0) + fx * map.width() * s.at.scale;
    const float cy = s.at.sy(map.y0) + fy * map.height() * s.at.scale;
    float w = 8, h = 8;
    if (!m.icon.empty()) {
        if (const UiImage* img = resources_->image(m.icon); img && img->width > 0 && img->height > 0) {
            w = std::min(static_cast<float>(img->width), 16.0f);
            h = std::min(static_cast<float>(img->height), 16.0f);
        }
    }
    const float hw = w * 0.5f * s.at.scale, hh = h * 0.5f * s.at.scale;
    return {cx - hw, cy - hh, cx + hw, cy + hh};
}

std::pair<float, float> Hud::minimap_to_world(float sx, float sy) const {
    const Slot& s = slot(Part::Radar);
    const UiRect map = s.panel.rect(radar_map_);
    const float fx = std::clamp((sx - s.at.sx(map.x0)) / std::max(map.width() * s.at.scale, 1.0f), 0.0f, 1.0f);
    const float fy = std::clamp((sy - s.at.sy(map.y0)) / std::max(map.height() * s.at.scale, 1.0f), 0.0f, 1.0f);
    return {world_[0] + fx * (world_[2] - world_[0]), world_[3] - fy * (world_[3] - world_[1])};
}

void Hud::clicked(Part p, const Panel::Hit& hit, bool right, HudEvents& out, const HudInput& input) {
    Slot& s = slot(p);
    const std::string& id = s.panel.id(hit.node);
    if (eq(id, "btnClose")) {
        if (p == Part::VehicleBrowser) {
            service_ = model::Service::Count;
            info_panel_.unit = nullptr;
        } else {
            set_collapsed(p, true);
        }
        return;
    }
    if (eq(id, "btnOpen")) {
        set_collapsed(p, false);
        return;
    }
    switch (p) {
    case Part::Navigator: {
        if (navigator_disabled_ || !s.panel.node(hit.node).enabled) {
            return;
        }
        for (std::size_t i = 0; i < std::size(kServiceButtons); ++i) {
            if (eq(id, kServiceButtons[i])) {
                const auto service = static_cast<model::Service>(i);
                open_service(service_ == service ? model::Service::Count : service);
                return;
            }
        }
        if (eq(id, "btnGroup")) {
            group_mode_ = !group_mode_;
            return;
        }
        if (const int g = numbered(id, "btnGroup"); g >= 1 && g <= 6) {
            if (group_mode_ || input.ctrl) {
                out.assign_group = g;
                group_mode_ = false;
            } else {
                out.select_group = g;
            }
            return;
        }
        if (const int sp = numbered(id, "btnSpeed"); sp >= 0 && sp <= 3) {
            constexpr float kSpeeds[] = {0, 1, 2, 4};
            out.set_speed = kSpeeds[sp];
            return;
        }
        if (const int c = numbered(id, "button"); c >= 0 && c < 20) {
            if (!equip_shown_) {
                out.command = c;
            } else if (c == 0) {
                equipment_open_ = !equipment_open_;
            } else {
                out.command = c - 1;
            }
        } else if (const int e = numbered(id, "buttonEqu"); e >= 0 && e < 10) {
            out.equipment = e;
        }
        return;
    }
    case Part::Radar: {
        for (std::size_t l = 0; l < std::size(kLayerButtons); ++l) {
            if (eq(id, kLayerButtons[l])) {
                layers_[l] = !layers_[l];
                return;
            }
        }
        if (const int c = numbered(id, "radar_position"); c >= 1 && c <= 3) {
            if (right) {
                out.camera_delete = c;
            } else {
                // An empty slot saves the camera, a saved one brings it back.
                if (camera_slots_[static_cast<std::size_t>(c - 1)]) {
                    out.camera_restore = c;
                } else {
                    out.camera_save = c;
                }
            }
        }
        return;
    }
    case Part::Basewindow: {
        if (const int b = numbered(id, "btn"); b >= 1 && b <= 5) {
            open_message_tab(b - 1);
        }
        return;
    }
    case Part::VehicleBrowser: {
        const int list = s.panel.find("listVehicles");
        if (list < 0) {
            return;
        }
        if (eq(id, "btnUp") || eq(id, "btnDown")) {
            s.panel.scroll_list(list, eq(id, "btnUp") ? -1 : 1, true);
        } else if (hit.node == list && hit.item >= 0) {
            // A unit of the list opens its purchase panel (without one, it is bought at once).
            const auto units = listed_units();
            if (static_cast<std::size_t>(hit.item) < units.size()) {
                const model::UnitEntry* u = units[static_cast<std::size_t>(hit.item)];
                if (slot(Part::VehicleInfo).panel.empty()) {
                    out.call_unit = u->id;
                    out.call_to_target = u->target_only;
                } else {
                    open_info(u->id);
                }
            }
        }
        return;
    }
    case Part::VehicleInfo: // the purchase panel (hud_purchase.cpp)
        clicked_info(hit, right, out);
        return;
    default:
        return;
    }
}

HudEvents Hud::update(const HudInput& input, const HudData& data, float width, float height) {
    HudEvents out;
    mouse_x_ = input.mouse_x;
    mouse_y_ = input.mouse_y;
    camera_slots_ = data.camera_slots;
    callouts_.assign(data.callouts.begin(), data.callouts.end());
    // Hit testing and drawing must see the same visibility, including the attached info panel.
    const auto layout = [&] {
        place(width, height);
        if (data.browser_hidden) {
            slot(Part::VehicleBrowser).shown = false;
            slot(Part::VehicleInfo).shown = false;
        }
        place_purchase(width, height);
    };
    layout();
    // The buy dialog and the info panel first (hud_purchase.cpp): what they take, the rest does not get.
    if (data.browser_hidden) {
        // Keep the selection, but never carry a confirmation or a press across a hidden interval.
        purchase_.trade_kind = Trade::None;
        purchase_.trade_unit = nullptr;
        purchase_.held = 0;
        purchase_.held_hit = {};
        if (held_part_ == Part::VehicleBrowser || held_part_ == Part::VehicleInfo) {
            held_part_ = Part::Count;
            held_ = {};
        }
    }
    const bool purchase_took = !data.browser_hidden && !data.browser_disabled && update_purchase(input, out);

    // What is under the pointer, front to back.
    Panel::Hit hover;
    Part hover_part = Part::Count;
    for (const Part p : kPickOrder) {
        if ((data.radar_disabled && p == Part::Radar) || (data.info_disabled && p == Part::Infobar) ||
            (data.browser_disabled && (p == Part::VehicleBrowser || p == Part::VehicleInfo))) continue;
        if (purchase_took) {
            break;
        }
        Slot& s = slot(p);
        if (s.panel.empty() || !s.shown) {
            continue;
        }
        if (const Panel::Hit h = s.panel.pick(input.mouse_x, input.mouse_y, s.at)) {
            hover = h;
            if (p == Part::VehicleBrowser && input.wheel != 0 && held_part_ == Part::Count &&
                !input.left_down && !input.right_down) {
                s.panel.scroll_list(s.panel.find("listVehicles"), input.wheel > 0 ? -1 : 1);
                hover = s.panel.pick(input.mouse_x, input.mouse_y, s.at);
            }
            hover_part = p;
            break;
        }
    }
    hover_part_ = hover_part;

    // A seat can change occupants between mouse down and mouse up.
    std::uint32_t crew_under = 0;
    if (hover_part == Part::Infobar && data.selection && hover.node >= 0) {
        for (std::size_t i = 0; i < std::min(passengers_.cells.size(), data.passengers.size()); ++i) {
            if (passengers_.cells[i].button == hover.node) crew_under = data.passengers[i].person;
        }
    }
    if ((input.left_pressed || input.right_pressed) && held_part_ == Part::Count && hover_part != Part::Count) {
        held_person_ = crew_under;
        held_part_ = hover_part;
        held_ = hover;
        held_right_ = !input.left_pressed;
    }
    const bool same = held_part_ != Part::Count && held_part_ == hover_part && held_.node == hover.node &&
                      held_.item == hover.item;
    // Dragging over the minimap moves the camera.
    if (held_part_ == Part::Radar && !held_right_ && radar_map_ >= 0) {
        const auto& id = slot(Part::Radar).panel.id(held_.node);
        if ((eq(id, "radar_map") || eq(id, "radar_map_button")) && input.left_down) {
            out.minimap_jump = minimap_to_world(input.mouse_x, input.mouse_y);
        }
    }
    const bool released = held_right_ ? input.right_released : input.left_released;
    if (held_part_ != Part::Count && released) {
        if (same) {
            if (!held_right_ && held_person_ == crew_under) out.disembark = crew_under;
            clicked(held_part_, held_, held_right_, out, input);
        }
        held_part_ = Part::Count;
        held_ = {};
    } else if (held_part_ != Part::Count && !input.left_down && !held_right_ && !input.left_pressed) {
        held_part_ = Part::Count; // the release was missed (focus lost)
        held_ = {};
    }
    // A drag that began in the world keeps going over the interface.
    captures_ = purchase_took || held_part_ != Part::Count ||
                (hover_part != Part::Count && !input.left_down && !input.right_down);

    tooltip_ = nullptr;
    for (std::size_t p = 0; p < slots_.size(); ++p) {
        Slot& s = slots_[p];
        if (s.panel.empty()) {
            continue;
        }
        const bool here = static_cast<Part>(p) == hover_part;
        s.panel.set_hover(here ? hover : Panel::Hit{});
        s.panel.set_held(static_cast<Part>(p) == held_part_ && !held_right_ ? held_ : Panel::Hit{});
        if (here && hover.node >= 0) {
            const std::string& tip = s.panel.node(hover.node).element->tooltip;
            tooltip_ = tip.empty() ? nullptr : &tip;
        }
    }
    purchase_tooltip();
    update_callouts(purchase_took ? HudInput{} : input, out);

    show(data);
    // A command button names its command under the pointer (`092119`, `092527`).
    const auto size = [](const std::vector<HudData::Command>& v) { return static_cast<int>(v.size()); };
    const HudData::Command* command =
        hovered_command_ >= 0 && hovered_command_ < size(data.commands)
            ? &data.commands[static_cast<std::size_t>(hovered_command_)]
        : hovered_equipment_ >= 0 && hovered_equipment_ < size(data.equipment)
            ? &data.equipment[static_cast<std::size_t>(hovered_equipment_)]
            : nullptr;
    if (command && !command->tooltip.empty()) {
        if (command_tip_ != command->tooltip) {
            command_tip_ = command->tooltip;
        }
        tooltip_ = &command_tip_;
    }
    if (hover_part == Part::Radar) { // a marker names itself; the last one is on top
        for (std::size_t i = markers_.size(); i-- > 0;) {
            if (!markers_[i].tooltip.empty() && marker_rect(i).contains(input.mouse_x, input.mouse_y)) {
                if (input.right_pressed && !data.radar_disabled) out.launch_area = markers_[i].launch_area;
                marker_tip_ = markers_[i].tooltip;
                tooltip_ = &marker_tip_;
                break;
            }
        }
    }
    real_time_ = data.real_time;
    // The debug overlay's lines (docs/legacy/ui.md "Screen layout": `092100`, `092142`).
    debug_shown_ = data.debug.has_value();
    if (data.debug) {
        const HudData::Debug& d = *data.debug;
        char line[64];
        std::snprintf(line, sizeof line, "FPS: %.2f (%.0f)", static_cast<double>(d.fps),
                      static_cast<double>(d.frame_fps));
        debug_lines_[0] = line;
        std::snprintf(line, sizeof line, "Tris: %llu", static_cast<unsigned long long>(d.triangles));
        debug_lines_[1] = line;
        std::snprintf(line, sizeof line, "%.0f ktris/s",
                      static_cast<double>(d.triangles) * static_cast<double>(d.fps) / 1000.0);
        debug_lines_[2] = line;
        if (debug_log_ != d.log) {
            debug_log_ = d.log;
        }
    }
    layout(); // collapsing or opening may have moved panels
    return out;
}

void Hud::draw(render::UiDrawList& list, double time) const {
    const UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
    constexpr Part kDrawOrder[] = {Part::Basewindow, Part::Radar, Part::Infobar, Part::Navigator,
                                   Part::VehicleBrowser, Part::VehicleInfo};
    for (const Part p : kDrawOrder) {
        const Slot& s = slot(p);
        if (s.panel.empty() || !s.shown) {
            continue;
        }
        s.panel.draw(list, s.at, screen, time);
        if (p == Part::Basewindow) {
            draw_ticker(list);
            draw_callouts(list);
        }
        if (p == Part::Radar && radar_map_ >= 0) {
            // Symbols over the map, cut at its edges.
            const UiRect map = s.panel.rect(radar_map_);
            const UiRect clip{s.at.sx(map.x0), s.at.sy(map.y0), s.at.sx(map.x1), s.at.sy(map.y1)};
            const float ww = std::max(world_[2] - world_[0], 1e-3f), wh = std::max(world_[3] - world_[1], 1e-3f);
            for (const auto& sym : symbols_) {
                if (sym.kind != RadarSymbol::MissionSpot && !layers_[static_cast<std::size_t>(layer_of(sym.kind))]) {
                    continue;
                }
                const float cx = clip.x0 + (sym.x - world_[0]) / ww * clip.width();
                const float cy = clip.y0 + (world_[3] - sym.y) / wh * clip.height();
                const model::UiElement* style = symbol_styles_[static_cast<std::size_t>(sym.kind)];
                const UiImage* img = style && style->look.image ? resources_->image(*style->look.image) : nullptr;
                if (!img || img->width <= 0 || img->height <= 0) {
                    if (sym.kind == RadarSymbol::Gangster)
                        draw_suspect_icon(list, *resources_, cx, cy, s.at.scale, clip);
                    continue;
                }
                const float w = static_cast<float>(style->width.value_or(img->width));
                const float h = static_cast<float>(style->height.value_or(img->height));
                const float iw = static_cast<float>(style->look.image_width.value_or(img->width));
                const float ih = static_cast<float>(style->look.image_height.value_or(img->height));
                const float hw = w * 0.5f * s.at.scale, hh = h * 0.5f * s.at.scale;
                const std::uint32_t color = style->look.image_color.value_or(model::UiColor{}).packed();
                list.quad({cx - hw, cy - hh, cx + hw, cy + hh},
                          {0, 0, iw / static_cast<float>(img->width), ih / static_cast<float>(img->height)},
                          img->texture, color, clip);
            }
            for (std::size_t i = 0; i < markers_.size(); ++i) {
                const HudData::Marker& m = markers_[i];
                const UiRect r = marker_rect(i);
                if (r.empty()) {
                    continue;
                }
                const UiImage* img = m.icon.empty() ? nullptr : resources_->image(m.icon);
                if (img) {
                    list.quad(r, {0, 0, 1, 1}, img->texture, m.color != 0 ? m.color : 0xffffffffu, clip);
                    continue;
                }
                // A round-looking dot: a dark rim behind two crossed bars.
                const std::uint32_t color = m.color != 0 ? m.color : 0xff30d8ffu;
                const float e = r.width() / 6.0f;
                list.quad({r.x0 + e, r.y0, r.x1 - e, r.y1}, {0, 0, 1, 1}, 0, 0xc0000000u, clip);
                list.quad({r.x0, r.y0 + e, r.x1, r.y1 - e}, {0, 0, 1, 1}, 0, 0xc0000000u, clip);
                list.quad({r.x0 + 2 * e, r.y0 + e, r.x1 - 2 * e, r.y1 - e}, {0, 0, 1, 1}, 0, color, clip);
                list.quad({r.x0 + e, r.y0 + 2 * e, r.x1 - e, r.y1 - 2 * e}, {0, 0, 1, 1}, 0, color, clip);
            }
        }
    }
    if (help_shown_ && !help_.empty()) {
        help_.draw(list, help_at_, screen, time);
    }
    draw_purchase(list, time); // the info panel and the buy dialog, over the rest
    // The game-speed sign: its picture texel for pixel where GameSpeedWindow.xml puts it, over
    // the messages panel's edge (`090734`).
    if (const UiRect r = speed_sign_rect(); !r.empty()) {
        list.quad(r, {0, 0, 1, 1}, resources_->image(speed_image_)->texture, 0xffffffffu, screen);
    }
    draw_debug(list);
    // The command's cursor at the pointer, over everything (not over the interface).
    if (!cursor_.empty() && !captures_ && mouse_x_ >= 0) {
        if (const UiImage* img = resources_->image(cursor_); img && img->width > 0) {
            const float w = static_cast<float>(img->width) * scale_, h = static_cast<float>(img->height) * scale_;
            list.quad({mouse_x_, mouse_y_, mouse_x_ + w, mouse_y_ + h}, {0, 0, 1, 1}, img->texture, 0xffffffffu, screen);
        }
    }
    draw_tooltip(list);
}

namespace {

// The small font of the tooltips and the debug overlay, and its spacing: its glyph cells carry a
// shadow margin, as arial_8_bold's (docs/formats/ui-xml.md "charspaceh").
const char* const kSmallFont = "mod:Fonts/arial_8";
constexpr float kSmallSpacing = -6.0f;

} // namespace

void Hud::draw_tooltip(render::UiDrawList& list) const {
    if (!tooltip_ || tooltip_->empty() || mouse_x_ < 0 || !resources_) {
        return;
    }
    const std::string& text = resources_->strings().text(*tooltip_);
    render::UiTextStyle look;
    look.font = resources_->font(kSmallFont);
    if (text.empty() || !look.font) {
        return;
    }
    look.scale = scale_;
    look.char_spacing = look.font->natural_char_spacing(kSmallSpacing);
    look.color = 0xffffffffu;
    look.valign = model::UiVAlign::Center;
    // A dark box just below and right of the pointer's tip, one line of white text in it
    // (`092119`, `092527`), moved inside the screen where it would leave it.
    const float pad = 3 * scale_;
    const float w = render::text_width(text, look) + 2 * pad;
    const float h = look.font->line_height() * scale_ + 2 * pad;
    float x = mouse_x_ + 5 * scale_, y = mouse_y_ + 6 * scale_;
    x = std::max(0.0f, std::min(x, width_ - w));
    if (y + h > height_) {
        y = mouse_y_ - h - 2 * scale_;
    }
    const UiRect box{x, y, x + w, y + h};
    const UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
    list.quad(box, {0, 0, 1, 1}, 0, style::rgba(24, 24, 24, 215), screen);
    render::draw_text(list, text, {box.x0 + pad, box.y0, box.x1, box.y1}, look, screen);
}

void Hud::draw_debug(render::UiDrawList& list) const {
    if (!debug_shown_ || !resources_) {
        return;
    }
    render::UiTextStyle look;
    look.font = resources_->font(kSmallFont);
    if (!look.font) {
        return;
    }
    look.scale = scale_;
    look.char_spacing = look.font->natural_char_spacing(kSmallSpacing);
    look.color = 0xffffffffu;
    const UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
    // Frame rate and triangles at the top left, 13 layout pixels apart (`092119`).
    const float k = scale_;
    for (std::size_t i = 0; i < debug_lines_.size(); ++i) {
        const float y = (57 + 13 * static_cast<float>(i)) * k;
        render::draw_text(list, debug_lines_[i], {4 * k, y, 400 * k, y + 13 * k}, look, screen);
    }
    // The newest script log line at x 200, 223 layout pixels above the bottom edge (y 545 at
    // 768, above the navigator: `092100`, `092518`).
    if (!debug_log_.empty()) {
        const float y = height_ - (768 - 545) * k;
        render::draw_text(list, debug_log_, {200 * k, y, width_, y + 13 * k}, look, screen);
    }
}

} // namespace oe::ui
