#include "oe/ui/event_names.hpp"

#include <doctest/doctest.h>

using namespace oe;

TEST_CASE("ui: free play events are named when the dispatcher's line is blank") {
    model::StringTable t;
    t.entries = {{"ID_SUPERV_EVENT03", " "},
                 {"ID_SUPERV_EVENT30", " "},
                 {"ID_SUPERV_EVENT34", " "},
                 {"ID_SUPERV_EVENT40", " "},
                 {"ID_SUPERV_EVENT50", "Barn on fire! +++ Put it out."},
                 {"ID_FREEPLAY_EVENT_SHORTCIRCUIT_HOUSE", "House fire"},
                 {"ID_FREEPLAY_EVENT_FIREWORKS", "Fireworks"},
                 {"ID_FREEPLAY_EVENT_AUTO_IGNITION", "Cause unknown"},
                 {"ID_FREEPLAY_EVENT_RANDOMFIRE_UNKNOWN", "Fire"},
                 {"ID_FREEPLAY_EVENT_HOSTAGETAKING", "Hostages"}};
    CHECK(ui::event_title(t, "EFPEventShortCircuit", "ID_SUPERV_EVENT03") == "ID_FREEPLAY_EVENT_SHORTCIRCUIT_HOUSE");
    CHECK(ui::event_title(t, "EFPRandomFire", "ID_SUPERV_EVENT34") == "ID_FREEPLAY_EVENT_AUTO_IGNITION");
    CHECK(ui::event_title(t, "EFPRandomFire", "ID_OWN") == "ID_FREEPLAY_EVENT_RANDOMFIRE_UNKNOWN");
    CHECK(ui::event_title(t, "EFPEventCigarette", "ID_SUPERV_EVENT30") == "ID_FREEPLAY_EVENT_FIREWORKS");
    // Another event's line does not rename one that has a name of its own.
    CHECK(ui::event_title(t, "EFPHostageTaking", "ID_SUPERV_EVENT40") == "ID_FREEPLAY_EVENT_HOSTAGETAKING");
    // Neither a blank row nor a key when the tables have nothing.
    CHECK(ui::event_title(t, "EFPElectricShock", "ID_SUPERV_EVENT_D11") == "Electric Shock");
    CHECK(ui::event_title(t, "EFPRowdy", "ID_SUPERV_EVENT40") == "Rowdy");
    CHECK(ui::event_title(t, "", "ID_SUPERV_EVENT50") == "Barn on fire!");
    CHECK(ui::event_title(t, "", "Own words") == "Own words");

    const auto title = [] { return std::string("title"); };
    CHECK(ui::ticker_text(t, "ID_SUPERV_EVENT50", title) == "ID_SUPERV_EVENT50");
    CHECK(ui::ticker_text(t, "ID_SUPERV_EVENT03", title) == "title");
    CHECK(ui::ticker_text(t, "ID_SUPERV_EVENT_D11", title) == "title");
    CHECK(ui::ticker_text(t, "Anything else", title) == "Anything else");
}
