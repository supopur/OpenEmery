#pragma once
// The buy menu of the new interface (data/engine/OpenEmery/UI/Hud/buy.html): the vehicle list of a service,
// the purchase panel, the info panel and the buy and sell dialog, as the original's VehicleBrowser.xml,
// VehicleInfo.xml, AddInfo.xml and FreeplayBuySell.xml (hud_purchase.cpp) do them. It turns HudData into the
// page's values and rows (all named `buy...`) and the page's clicks into HudEvents. It knows no HTML engine.

#include "oe/model/ui_document.hpp"
#include "oe/model/ui.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/page_rows.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::ui {

class HudBuyPage {
  public:
    // The picture of a unit, rendered from its model (vehicles 640 x 400, people 320 x 268); empty: none.
    // Asked every frame for what is shown, so pictures may arrive late.
    using Picture = std::function<std::string_view(const std::string& prototype, bool vehicle)>;
    // The row of table "" that holds the menu's values.
    static constexpr std::int32_t kValuesRow = 20;

    HudBuyPage(const model::StringTable& strings, const model::UnitCatalog& catalog, Picture picture);

    // Adds the menu's rows (between rows.begin() and rows.finish()). Closes what has become invalid.
    void rows(PageRows& rows, const HudData& data);
    // An action of the page; true if it was the menu's (also when it was ignored).
    bool act(const std::string& name, std::span<const model::UiField> arguments, const HudData& data,
             HudEvents& out);

    // The service whose list is open, or Count. open(Count) closes; the caller toggles.
    model::Service service() const { return service_; }
    void open(model::Service s);
    // Opens the purchase panel of a unit of the open list (UnitEntry id); false if the service has none such.
    bool open_info(const std::string& id);
    // The unit of the purchase panel (UnitEntry id), for HudData::info_active; empty when closed.
    const std::string& info_unit() const;
    // The unit the info panel describes, for HudData::add_info_active; empty when not shown.
    const std::string& add_info_unit() const;
    // The persons in the purchase panel's seats (person UnitEntry ids).
    const std::vector<std::string>& info_crew() const { return seats_; }
    // The buy or sell dialog is open.
    bool modal() const { return trade_ != Trade::None; }

  private:
    enum class Trade : std::uint8_t { None, Buy, Sell };
    struct Figures {
        const HudFleetUnit* fleet = nullptr; // of the panel's unit
        bool fleet_active = false;
        std::int64_t cost = 0; // one vehicle with the crew in its seats
        int at_base = 0, most = 1;
        bool can_buy = false, can_sell = false, can_send = false;
    };
    struct UnitRow {
        const model::UnitEntry* unit = nullptr;
        std::string name, price, owned, free;
        bool blink = false;
    };
    struct PersonRow {
        const model::UnitEntry* person = nullptr; // null: an empty seat
        std::string name, tip;
        bool blink = false;
    };
    struct GearRow {
        const model::EquipmentEntry* gear = nullptr;
        std::string name;
    };
    // What the rows were last made from.
    struct Seen {
        std::shared_ptr<const HudFleet> fleet;
        std::int32_t money = 0;
        int info_active = -1, add_info_active = -1;
        std::vector<std::string> blinking;
        std::string crew_blink;
        std::array<bool, 4> enabled{};
        bool hidden = false, disabled = false, send_blink = false, target_blink = false;
    };

    bool listed(const model::UnitEntry& u, const HudData& data) const;
    Figures figures(const HudData& data) const;
    void sync(const HudData& data); // drops what is no longer valid
    void refresh(const HudData& data);
    void rebuild(const HudData& data);
    void select(const model::UnitEntry& u);
    void describe(const model::UnitEntry* u);
    void close_unit();
    std::string unit_name(const model::UnitEntry& u) const;
    std::string text_or(const char* id, const char* fallback) const;

    const model::StringTable& strings_;
    const model::UnitCatalog& catalog_;
    Picture picture_;

    model::Service service_ = model::Service::Count;
    const model::UnitEntry* unit_ = nullptr; // the purchase panel's
    int count_ = 1;                          // how many to send
    std::vector<std::string> seats_;
    std::vector<const model::UnitEntry*> options_; // the persons it can seat
    const model::UnitEntry* about_ = nullptr;      // the info panel's
    bool about_open_ = true;                       // the info button toggles it
    Trade trade_ = Trade::None;
    bool dirty_ = true;
    Seen seen_;

    // Made by rebuild().
    std::vector<UnitRow> units_;
    std::vector<PersonRow> seat_rows_, option_rows_;
    std::vector<GearRow> gear_rows_;
    std::vector<InfoTextRun> about_text_;
    const model::UnitEntry* text_of_ = nullptr; // whose description about_text_ is
    Figures figures_;
    std::string name_, cost_, deployed_, parking_, budget_, remaining_, count_text_, buy_tip_, sell_tip_;
    std::string about_name_, about_cost_, about_count_;
    std::string dialog_title_, dialog_price_label_, dialog_price_, dialog_budget_label_, dialog_message_,
        dialog_ok_, dialog_cancel_, dialog_spaces_;
    bool short_of_money_ = false, dialog_can_ = false;
};

} // namespace oe::ui
