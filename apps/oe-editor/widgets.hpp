#pragma once
// Small pieces every panel uses. The editor's rule (docs/editor-plan.md 4): labels of one to
// three words, explanations in tooltips, nothing cut off in a narrow panel.

#include <cstddef>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>

struct ImVec2;
struct ImDrawList;

namespace oe::editor_app {

// Each is an SVG file (icons.hpp).
enum class Icon {
    Select, Move, Rotate, Scale, Measure, Add, Snap, Follow, Grid, Environment,
    Eye, EyeOff, Lock, Unlock, Dropdown, Terrain, Paint, Road, Up, Left, Right,
    ShapeEdit, ShapeAdd, Extrude, Subdivide
};
// A square button with an icon, highlighted while `on`. `size` 0: a frame's height.
bool icon_button(const char* id, Icon icon, bool on = false, float size = 0);
// A text button that stays highlighted while `on`: what a checkbox says, as a button.
bool toggle_button(const char* label, bool on);

bool map_layer_header(const char* label, std::size_t count, bool open, bool& shown, const char* tooltip);
bool object_flags(bool& shown, bool& locked, bool primary);
bool map_row(const char* label, bool selected, bool hidden);
bool prototype_group(const char* label, const char* mark);
bool prototype_row(const char* label, bool selected, bool hidden = false);

// --- Forms --------------------------------------------------------------------------------------
// Every form has one shape: labels in a left column, fields in the right one up to the panel's edge.

// Starts a row of a form: draws `label` in the left column and gives the next item the rest of the
// line, less `reserve` for what follows it there. Returns the id to pass to that item, valid until the
// next call: ImGui::DragFloat(prop("Range"), ...). tip() after the item explains the label too. A label
// starting with "##" belongs to a row that is laid out already and comes back unchanged.
const char* prop(const char* label, float reserve = 0);
// The same for a row that shows a text.
void prop_text(const char* label, const char* text);
// A foldable part of a form; false while closed.
bool section(const char* title, bool open = true, const char* mark = nullptr);
// The same with a small button at the right end of its line, for what the section lists.
bool section(const char* title, bool open, const char* button, const char* button_tip, const char* button_mark,
             bool& pressed);

struct RowButton {
    const char* label;
    const char* tooltip = nullptr;
    const char* mark = nullptr;
    bool enabled = true;
    bool danger = false;
};
// Buttons of equal width that fill the line, in as many lines as their labels need. Returns which one
// was pressed, or -1.
int button_row(std::initializer_list<RowButton> buttons);
// One button as wide as the panel.
bool wide_button(const char* label, const char* tooltip = nullptr, const char* mark = nullptr);
// The last line of a dialog: cancel and the main button at the right end. 1: the main button, -1:
// cancel or Escape, 0: neither.
int dialog_footer(const char* primary, bool enabled = true, const char* primary_mark = "dialog.ok",
                  const char* cancel_mark = "dialog.cancel");
// The last line of a question about unsaved changes: "Don't save" on the left, cancel and Save on the
// right. 1: save, 2: don't, -1: cancel or Escape, 0: nothing pressed.
int save_footer(bool can_save, const char* save_mark, const char* drop_mark, const char* cancel_mark);
// Text on the picture, on a dark plate. Returns the height it took.
float plate_text(ImDrawList& draw, ImVec2 at, unsigned colour, const char* text);
// A drop-down with a search box over `items`; true when `chosen` was set. With `none` its first row
// clears the value. `items` is asked for while it is open only.
bool search_combo(const char* label, const char* preview,
                  const std::function<std::span<const std::string>()>& items,
                  std::string& chosen, const char* none = nullptr);
// A warning in the panel, wrapped.
void warning(const char* text);
// The colours, spacing and font of the whole editor.
void apply_theme(float scale);
// Applies `ui_scale` (clamped to [0.5, 3.0]) on top of the display's DPI scale.
void apply_ui_scale(float ui_scale);

// `text` on one line from `left` to `right` at height `top`, ending in "..." where it does not fit.
void ellipsis_text(float left, float top, float right, const char* text);
// A tooltip of the last item, wrapped.
void tip(const char* text); // two words at most (AGENTS.md "Editor UX"); null or empty: none
// A dim "(?)" after the last item, with the explanation.
void help(const char* text);
// SameLine() if an item this wide still fits there, else the next line: rows of buttons and
// checkboxes wrap instead of being cut off.
void same_line_if_fits(float width);
// The width of a button, or of a checkbox, with this label.
float button_width(const char* label);
float checkbox_width(const char* label);
// A small "x" at the right end of the current line, to remove what the line shows. The item
// before it must allow overlap if it reaches there.
bool remove_button(const char* tooltip);
// The width to leave for remove_button() in a line.
float remove_button_width();

} // namespace oe::editor_app
