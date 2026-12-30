// Every click is a question to the game (HudPage::act); nothing is decided here.
function service(i) { oe.send("service", { i }); }
function group(i) { oe.send("group", { i }); }
function speed(i) { oe.send("speed", { i }); }
function command(i) { oe.send("command", { i }); }
function crew(i) { oe.send("crew", { i }); }
function pick(i) { oe.send("pick", { i }); }
function fold(what) { oe.send("fold", { what }); }
