// Clicks of the messages panel (HudMessagesPage::act).
function msgToggle() { oe.send("msg_toggle"); }
function msgTab(i) { oe.send("msg_tab", { i }); }
function msgTask(i) { oe.send("msg_task", { i }); }
function msgCall(i) { oe.send("msg_call", { i }); }
