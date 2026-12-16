#pragma once
// Small pieces every panel uses. The editor's rule (docs/editor-plan.md 4): labels of one to
// three words, explanations in tooltips, nothing cut off in a narrow panel.

namespace oe::editor_app {

// `text` on one line from `left` to `right` at height `top`, ending in "..." where it does not fit.
void ellipsis_text(float left, float top, float right, const char* text);
// A tooltip of the last item, wrapped.
void tip(const char* text);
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
