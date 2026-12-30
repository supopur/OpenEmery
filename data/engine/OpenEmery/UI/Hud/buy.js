// The buy menu's clicks (HudBuyPage::act); nothing is decided here. b is the mouse button, 1 the right one.
function buyclose() { oe.send("buyclose"); }
function buyback() { oe.send("buyback"); }
function buyselect(i) { oe.send("buyselect", { i }); }
function buypicture() { oe.send("buypicture"); }
function buyabout() { oe.send("buyabout"); }
function buyseat(i) { oe.send("buyseat", { i }); }
function buyseatinfo(i, b) { if (b == 1) oe.send("buyseatinfo", { i }); }
function buyperson(i) { oe.send("buyperson", { i }); }
function buypersoninfo(i, b) { if (b == 1) oe.send("buypersoninfo", { i }); }
function buyless() { oe.send("buyless"); }
function buymore() { oe.send("buymore"); }
function buysend(i) { oe.send("buysend", { i }); }
function buytrade(i) { oe.send("buytrade", { i }); }
function buyok() { oe.send("buyok"); }
function buycancel() { oe.send("buycancel"); }
