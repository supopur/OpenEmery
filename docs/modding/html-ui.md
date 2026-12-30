# HTML interfaces

A mod can make its interface from HTML, CSS and JavaScript. A script opens a page for a player with
`OEUI::Document`; the page shows what the script gives it and asks the script for what it wants.
Working examples: `examples/dispatch`, a small dispatch desk, and
`examples/pages`: a garage, a patient list, weather sliders and messages.

It is **not a web browser**. RmlUi lays the page out and the game's own renderer draws it, so a page
costs little, but websites, React and npm packages do not run in it.

## Who does what

| On the player's client, at once | On the server, in the `.script` |
|---|---|
| tabs, search, folding, sorting, hover | anything that changes the game |
| what this player has open or picked | whether a player may do it |
| | the data everybody shares |

If another player should notice it, it goes through `oe.send`. Otherwise it is state of the page.
Two players with the same page have the same data and their own state.

## The script

```cpp
int page = OEUI::Document("mod:UI/dispatch/index.html");   // for everybody; a player number for one

OEUI::SetString(page, "title", "Dispatch");                // data.title
OEUI::SetRowString(page, "units", id, "name", "RTW 1");    // a row of the table "units"
OEUI::OnAction(page, "dispatch", "OnDispatch");

void OnDispatch(GameObject* owner, int page, int user)
{
    int player = OEUI::GetPlayer();      // set by the engine
    int unit = OEUI::ArgInt("unit");     // sent by the page: check it
    if (!MayUse(player, unit)) { OEUI::Reject("Not your unit"); return; }
    Send(unit);
    OEUI::Accept("On its way");
}
```

| Function | |
|---|---|
| `Document(path, player = 0, owner = NULL)` | opens a page; its number, or 0. `SetVisible` and `Destroy` work on it |
| `SetInt`, `SetFloat`, `SetBool`, `SetString(page, name, value)` | plain values |
| `SetRowInt`, `SetRowFloat`, `SetRowBool`, `SetRowString(page, table, row, field, value)` | one field of a row; makes the row. The row's number is its `id` |
| `RemoveRow(page, table, row)`, `ClearRows(page, table)` | |
| `OnAction(page, action, callback)` | what a page may ask for. Anything else is refused |
| `HasArg`, `ArgInt`, `ArgFloat`, `ArgBool`, `ArgString(name, fallback)` | in the callback: what the page sent |
| `Accept(text = "")`, `Reject(reason = "")` | in the callback: the answer. Without one it is accepted |
| `SendEvent(page, event, value = 0, text = "", player = 0)` | one message to the pages, for `oe.on` |

Writing a value that did not change costs nothing, and only changed rows are sent.

**Never trust a page.** A player can change their client and send any action with any arguments.
Check every number in the callback, and do not put data in a page that its player must not know:
hiding it in the HTML does not hide it from them.

## The HTML

```html
<div data-if="open">
  <button data-class-on="tab == 'units'" data-event-click="tab = 'units'">Units {{data.units.length}}</button>
  <input type="text" data-value="search">
  <div data-for="u : shown">{{u.name}} <button data-event-click="dispatch(u.id)">Send</button></div>
</div>
```

| | |
|---|---|
| `{{expression}}` | text. It is never read as HTML |
| `data-if="x"` | there only while `x` is true |
| `data-for="u : units"` | once for each item; `it` and `it_index` without a name |
| `data-value="search"`, `data-checked="on"` | a field and a value that follow each other |
| `data-class-NAME="x"`, `data-style-NAME="x"`, `data-attr-NAME="x"` | |
| `data-event-click="..."` | assigns (`tab = 'units'`) or calls a function of the page's script |

In a condition, empty text, `"0"`, `"false"`, 0 and nothing are false; everything else is true.

Names are those of `oe.state`, and `data` for what the script on the server wrote. The full list is in
[RmlUi's documentation](https://mikke89.github.io/RmlUiDoc/pages/data_bindings/views_and_controllers.html).

- Nothing outside the visible elements takes the mouse. A click there goes to the game.
- Give the first value of everything the HTML uses in `oe.state`. Names added later are not shown.
- A `<script>` runs before the page is shown, wherever it stands. There is no `document` and no `window`.

## Files

`mod:UI/dispatch/truck.png` is a file of the game with all mods over it, as in scripts; a mod can use the
original game's files and those of other mods this way. Without `mod:` a path is relative to the file it
stands in. This is the same for pictures, sounds, style sheets and scripts. There are no web addresses.

```html
<img src="mod:Units/Vehicles/Ambulance/020RTW/big.dds">
<img src="truck.png">
<img data-if="u.picture" data-attr-src="u.picture">
```

Pictures are PNG, JPEG, DDS, TGA or BMP. Many of the original's pictures have an empty, transparent
border at the right and bottom (`big.dds` is 128 × 128, its drawing about 110 × 95), which counts as part of the picture. There is no `<video>`, `<audio>` (use `oe.play`), `<svg>`, `<canvas>` or
`<iframe>`, and GIFs do not play.

## The CSS

Flexbox, grid, variables, `position`, percentages, `:hover`, transitions, `@keyframes` and media queries work.
A `px` is a pixel at 1080 lines and grows with the interface. The font is `Sofia Sans`.

Background pictures: `background: #222 url("mod:UI/a.png") center / cover no-repeat`, or the single properties, all
**in the same rule**. Sizes are `cover`, `contain` and `100% 100%`, without one the picture has its own size;
positions are `left`, `center`, `right`, `top` and `bottom`. One picture for an element.

### Grid

```css
:root { --row: 48px; --line: #ffd200; }
.panel {
  display: grid;
  grid-template-columns: 200px 1fr auto;
  grid-template-areas: "map units orders"
                       "map text  orders";
  grid-auto-rows: var(--row);
  gap: 4px;
}
.map { grid-area: map; border: 1px solid var(--line); }
```

- `display: grid` and `inline-grid`; `grid-template-columns`, `-rows`, `-areas`; `grid-auto-columns`, `-rows`, `-flow`
  (with `dense`); `grid-column`, `grid-row` and `grid-area` with numbers, negative numbers, `span` and names; `gap`.
- Sizes of tracks: lengths, `%`, `fr`, `auto`, `min-content`, `max-content`, `minmax()`, `fit-content()`, and `repeat()` with a
  number, `auto-fill` or `auto-fit`.
- `justify-` and `align-` with `-items`, `-self` and `-content`, and `place-` for both. `baseline` counts as `start`.
- Text directly in a grid is not shown: put it in an element. This is the same in a flexbox.
- `grid-template` takes rows and columns (`40px 1fr / 200px 1fr`), not areas. The shorthand `grid` and `subgrid` do not exist, and
  `span` takes a number, not a name.
- At most 1024 written tracks, and line numbers up to 256.

### Variables

`--name: value` and `var(--name, fallback)` work as in a browser, also in `:root`, in a class that is switched on later and inside
other variables. A script cannot set one directly; switch a class.

### What is missing

`calc()`, `transform`, gradients, web fonts, and borders that are not solid. What is not understood is reported in the log.

## JavaScript

```js
const units = oe.table("units");
const ui = oe.state({
  search: "",
  shown: oe.computed(() => units.filter(u => u.name.includes(ui.search))),
});

async function dispatch(unit) {
  const answer = await oe.send("dispatch", { unit });
  if (!answer.ok) ui.error = answer.error;
}
```

| | |
|---|---|
| `oe.state(object)` | the page's own state; returns the object. Change it and the HTML follows. Once per page |
| `oe.computed(fn)` | a value worked out from others |
| `oe.table(name)` | the rows of a table, kept up to date, each with its `id`. Read only |
| `oe.data` | the plain values |
| `oe.send(action, {name: value})` | asks the server. A promise of `{ok, text, error}`; after 10 s `ok` is false |
| `oe.on(event, (value, text) => ...)` | an event of `OEUI::SendEvent` |
| `oe.onKey(action, fn)` | a key the script bound with `OEInput::Bind` |
| `oe.play(file, {volume, loop})` | plays a WAV or Ogg file for this player; returns its number. Both options may be left out |
| `oe.stop(number)` | ends it. A page's sounds end with the page |
| `oe.after(seconds, fn)`, `oe.every(seconds, fn)`, `oe.cancel(id)` | timers, 0.05 s at least |
| `console.log(...)` | the game's log |

A page has the language and `oe`, and nothing else: no files, no network, no other page, no game
objects. Its script may use 32 MB. A call that runs longer than 0.25 s is stopped, and after three such
calls the page's script stays off.

## Limits

8 pages for a player, 1024 rows in a page, 32 fields in a row, 16 arguments, 10 new sounds a second and 16 at once for a page, 512 bytes of text, 30 actions
a second from a player. Names are letters, digits and `_`, 32 at most.

## What it costs

Measured 2026-12-29 on an Apple M4, Release, base game free play at 1920 x 1080, CPU time a frame:

| | Time | Memory of the game |
|---|---|---|
| no page | 0 | 598 MB |
| the dispatch desk, 3 units | 0.06 ms | +5 MB |
| the four pages of `examples/pages` open | 0.24 ms | +9 MB |

The desk with 200 units, outside the game (`oe_tests_webui --no-skip --test-case="webui: cost*"`): closed
0.03 ms, open 0.36 ms, open while all units change every frame 1.0 ms. Loading it takes 7 to 9 ms once and opening it 2 ms.
Long lists are drawn whole, also the rows scrolled out of sight. `OE_VIEWER_VERBOSE=1` prints
the cost of a mod's pages when the viewer ends. The libraries add about 4 MB to the program.

## Not there yet

Reloading a changed page without restarting the map, a map element, drag and drop, saved state,
fonts of a mod, and opening the page in a browser on a second screen.
