// Everything here belongs to this player alone: another player's desk has its own tab and search.
const units = oe.table("units");
const calls = oe.table("calls");

const ui = oe.state({
  open: false,
  tab: "units",
  search: "",
  call: 0,
  message: "",
  failed: false,
  shown: oe.computed(() =>
    units.filter(u => u.name.toLowerCase().includes(ui.search.toLowerCase()))
         .sort((a, b) => a.name.localeCompare(b.name))),
});

function toggle() { ui.open = !ui.open; }
oe.onKey("dispatch_toggle", toggle);
oe.on("open", toggle);

function say(answer) {
  ui.failed = !answer.ok;
  ui.message = answer.ok ? answer.text : answer.error;
}

async function dispatch(unit) {
  const call = calls.some(c => c.id === ui.call) ? ui.call : calls.length ? calls[0].id : 0;
  if (!call) return say({ ok: false, error: "No open calls" });
  say(await oe.send("dispatch", { unit, call }));
}

async function recall(unit) {
  say(await oe.send("recall", { unit }));
}
