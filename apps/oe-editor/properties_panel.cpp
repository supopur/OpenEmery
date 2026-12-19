// The "Map properties" panel (Shift+F9): the original's properties dialog as plain forms: time and
// light, weather, boundaries, scoring table, mission conditions and the map picture. Every change is
// a step of the map's history (editor::MapEdit::edit_settings and set_picture). The node-graph
// mission editor of a later phase reads the same conditions.

#include "editor_app.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/core/uri.hpp"
#include "oe/editor/entity_edit.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/map_picture.hpp"
#include "oe/editor/map_properties.hpp"
#include "oe/editor/transform.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>

namespace oe::editor_app {
namespace {

using editor::MapSettings;

constexpr float kUnit = editor::kUnitsPerMetre;

Result<void> preview_minimap(const std::filesystem::path& cache, ByteView png) {
    std::error_code ec;
    const auto folder = std::filesystem::absolute(cache, ec);
    if (cache.empty() || ec) {
        return make_error("Cannot locate the preview folder.");
    }
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        return make_error("Cannot create the preview folder.");
    }
    const auto path = folder / "minimap-preview.png";
    if (auto result = editor::write_file_atomic(path, png); !result) {
        return result.error();
    }
    const auto utf8 = path.generic_u8string();
    const auto uri = text::file_uri(std::string(utf8.begin(), utf8.end()));
    const auto open = ImGui::GetPlatformIO().Platform_OpenInShellFn;
    if (!open || !open(ImGui::GetCurrentContext(), uri.c_str())) {
        return make_error("Could not open the system PNG viewer.");
    }
    return {};
}

// A text field that changes the value as it is typed (one history step per time it is active).
struct TextBox {
    std::array<char, 256> text{};
};

} // namespace

void EditorApp::properties_panel() {
    if (!preferences_.show_properties) {
        return;
    }
    if (!ImGui::Begin(kPropertiesWindow, &preferences_.show_properties)) {
        ImGui::End();
        return;
    }
    editor::MapDocument* document = view_ ? view_->document() : nullptr;
    if (!document || !tools_) {
        ImGui::TextDisabled("No map");
        help("File > Open map shows its properties here.");
        ImGui::End();
        return;
    }
    editor::MapEdit& edit = tools_->edit();
    const auto origin = ImGui::GetWindowPos();
    ui_mark_at("properties.panel", origin.x + 40, origin.y + 60);
    const MapSettings settings = document->settings();

    // One drag or typing session is one step.
    const auto began = [&] {
        if (ImGui::IsItemActivated()) {
            properties_gesture_ = edit.new_gesture();
        }
    };
    const auto ended = [&] {
        if (ImGui::IsItemDeactivated()) {
            edit.history().seal();
        }
    };
    const auto change = [&](const std::function<void(MapSettings&)>& what, const char* label) {
        edit.edit_settings(what, label, properties_gesture_);
    };
    const auto number = [&](const char* label, const char* what, float value, float low, float high, float speed,
                            const std::function<void(MapSettings&, float)>& set, const char* format = "%.2f") {
        float v = value;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        const bool changed = ImGui::DragFloat(label, &v, speed, low, high, format, ImGuiSliderFlags_AlwaysClamp);
        tip(what);
        began();
        if (changed) {
            change([&](MapSettings& s) { set(s, v); }, label);
        }
        ended();
    };
    const auto text = [&](const char* label, const char* what, const std::string& value,
                          const std::function<void(MapSettings&, const std::string&)>& set) {
        TextBox box;
        std::snprintf(box.text.data(), box.text.size(), "%s", value.c_str());
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        const bool changed = ImGui::InputText(label, box.text.data(), box.text.size());
        tip(what);
        began();
        if (changed) {
            const std::string typed = box.text.data();
            change([&](MapSettings& s) { set(s, typed); }, label);
        }
        ended();
    };

    // --- Time and light ------------------------------------------------------------------------
    if (ImGui::CollapsingHeader("Time and light", ImGuiTreeNodeFlags_DefaultOpen)) {
        text("Light texture", "The colour gradient of the day, such as Textures/Timegradients/timegradient_satur.tga",
             settings.time_gradient, [](MapSettings& s, const std::string& v) { s.time_gradient = v; });
        ui_mark("properties.gradient");
        bool has_time = settings.start_time.has_value();
        if (ImGui::Checkbox("Start time", &has_time)) {
            edit.edit_settings([&](MapSettings& s) { s.start_time = has_time ? std::optional<double>(12 * 3600.0) : std::nullopt; },
                               "Set start time");
        }
        tip("The time of day the map starts at; off: the game's own");
        ui_mark("properties.start_time_on");
        if (settings.start_time) {
            ImGui::SameLine();
            TextBox box;
            std::snprintf(box.text.data(), box.text.size(), "%s", editor::time_text(*settings.start_time).c_str());
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4);
            const bool changed = ImGui::InputText("##start_time", box.text.data(), box.text.size());
            tip("Hours and minutes, such as 14:30");
            began();
            double seconds = 0;
            if (changed && editor::parse_time(box.text.data(), seconds)) {
                change([&](MapSettings& s) { s.start_time = seconds; }, "Set start time");
            }
            ended();
        }
    }

    // --- Weather -------------------------------------------------------------------------------
    if (ImGui::CollapsingHeader("Weather and shadows")) {
        using E = model::MapEnvironment;
        const E& e = settings.environment;
        const auto field = [&](const char* label, const char* what, float E::*member, float low, float high,
                               float speed) {
            number(label, what, e.*member, low, high, speed, [member](MapSettings& s, float v) { s.environment.*member = v; });
        };
        field("Fog", "How thick the fog is, 0 to 1", &E::fog_intensity, 0, 1, 0.01f);
        float colour[3] = {e.fog_colour.x, e.fog_colour.y, e.fog_colour.z};
        const bool tinted = ImGui::ColorEdit3("Fog colour", colour, ImGuiColorEditFlags_NoInputs);
        began();
        if (tinted) {
            change([&](MapSettings& s) { s.environment.fog_colour = {colour[0], colour[1], colour[2]}; }, "Fog colour");
        }
        ended();
        field("Rain", "How hard it rains, 0 to 1", &E::rain, 0, 1, 0.01f);
        field("Snow", "How hard it snows, 0 to 1", &E::snow, 0, 1, 0.01f);
        field("Storm", "How strong the storm is, 0 to 1", &E::storm_intensity, 0, 1, 0.01f);
        field("Storm speed", "How fast the clouds and wind move", &E::storm_speed, 0, 100, 0.1f);
        field("Flashes", "How often it lightens during a storm", &E::storm_flashes, 0, 100, 0.1f);
        field("Lightning", "How bright a flash is, 0 to 1", &E::lightning_flash, 0, 1, 0.01f);
        field("Object shadows", "How dark the shadows of objects are, 0 to 1", &E::object_shadow, 0, 1, 0.01f);
        field("Terrain shadows", "How dark the shadows of the ground are, 0 to 1", &E::terrain_shadow, 0, 1, 0.01f);
        field("Current min", "The slowest the water flows", &E::current_min, 0, 100, 0.1f);
        field("Current max", "The fastest the water flows", &E::current_max, 0, 100, 0.1f);
        bool bloom = e.bloom;
        if (ImGui::Checkbox("Bloom", &bloom)) {
            edit.edit_settings([&](MapSettings& s) { s.environment.bloom = bloom; }, "Bloom");
        }
        tip("Bright things bleed light. Needs a renderer that does it");
        if (e.bloom) {
            int passes = static_cast<int>(e.bloom_passes);
            const float label_width = ImGui::CalcTextSize("Brightness").x + ImGui::GetStyle().ItemInnerSpacing.x;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - label_width));
            const bool changed = ImGui::DragInt("Bloom passes", &passes, 0.1f, 0, 16);
            began();
            if (changed) {
                change([&](MapSettings& s) { s.environment.bloom_passes = static_cast<std::uint32_t>(passes); }, "Bloom passes");
            }
            ended();
            field("Bloom bias", "Which brightness starts to bloom", &E::bloom_bias, 0, 10, 0.01f);
            field("Bloom exponent", "How sharply the bloom rises", &E::bloom_exponent, 0, 10, 0.01f);
            field("Bloom scale", "How much light blooms", &E::bloom_scale, 0, 10, 0.01f);
            field("Bloom offset", "Added to the bloom", &E::bloom_offset, -10, 10, 0.01f);
        }
        help("The original's weather values are not decoded yet, so these are saved in the native map only.");
    }

    // --- Boundaries ----------------------------------------------------------------------------
    if (ImGui::CollapsingHeader("Boundaries")) {
        const model::Heightfield& terrain = document->map().terrain;
        for (std::size_t b = 0; b < 2; ++b) {
            ImGui::PushID(static_cast<int>(b));
            const bool have = b < settings.boundaries.size();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s boundary: %s", b == 0 ? "Outer" : "Inner",
                        have ? (std::to_string(settings.boundaries[b].points.size()) + " points").c_str() : "none");
            tip(b == 0 ? "The edge of the playable map: nothing leaves it"
                       : "Inside the outer one: where units are brought back from");
            ImGui::SameLine();
            if (b == 0) {
                if (ImGui::SmallButton("Fit to terrain")) {
                    edit.edit_settings([&](MapSettings& s) {
                        if (s.boundaries.empty()) {
                            s.boundaries.resize(1);
                        }
                        s.boundaries[0] = editor::terrain_boundary(terrain);
                    }, "Outer boundary");
                }
                ui_mark("properties.boundary.fit");
                tip("Make it the rectangle of the terrain");
            } else {
                ImGui::BeginDisabled(settings.boundaries.empty());
                if (ImGui::SmallButton("From outer")) {
                    const auto inner = editor::inset_polygon(settings.boundaries[0], boundary_inset_m_ * kUnit);
                    if (inner) {
                        edit.edit_settings([&](MapSettings& s) {
                            s.boundaries.resize(2);
                            s.boundaries[1] = *inner;
                        }, "Inner boundary");
                    }
                }
                ui_mark("properties.boundary.inset");
                tip("Make it the outer boundary pulled in by the distance on the right");
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5);
                ImGui::DragFloat("##inset", &boundary_inset_m_, 0.5f, 1, 2000, "%.0f m");
                tip("How far the inner boundary lies inside the outer one");
            }
            if (have) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) {
                    edit.edit_settings([&](MapSettings& s) {
                        s.boundaries.erase(s.boundaries.begin() + static_cast<std::ptrdiff_t>(b));
                    }, "Remove boundary");
                }
                tip("Delete this boundary");
            }
            if (have && ImGui::TreeNode("Points")) {
                const std::vector<Vec3>& points = settings.boundaries[b].points;
                for (std::size_t i = 0; i < points.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    float at[2] = {points[i].x / kUnit, points[i].y / kUnit};
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
                    const bool changed = ImGui::DragFloat2("##point", at, 0.5f, 0, 0, "%.1f m");
                    began();
                    if (changed) {
                        change([&](MapSettings& s) {
                            auto& polygon = s.boundaries[b];
                            polygon.points[i].x = at[0] * kUnit;
                            polygon.points[i].y = at[1] * kUnit;
                            polygon.bounds = editor::box_of(polygon.points);
                        }, "Move boundary point");
                    }
                    ended();
                    ImGui::SameLine();
                    if (remove_button("Take this point out") && points.size() > 3) {
                        edit.edit_settings([&](MapSettings& s) {
                            auto& polygon = s.boundaries[b];
                            polygon.points.erase(polygon.points.begin() + static_cast<std::ptrdiff_t>(i));
                            polygon.bounds = editor::box_of(polygon.points);
                        }, "Remove boundary point");
                    }
                    ImGui::PopID();
                }
                if (ImGui::SmallButton("Add point")) {
                    edit.edit_settings([&](MapSettings& s) {
                        auto& polygon = s.boundaries[b];
                        const Vec3 a = polygon.points.back(), c = polygon.points.front();
                        polygon.points.push_back({(a.x + c.x) / 2, (a.y + c.y) / 2, 0});
                        polygon.bounds = editor::box_of(polygon.points);
                    }, "Add boundary point");
                }
                tip("A new point between the last and the first");
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }

    // --- Scoring table -------------------------------------------------------------------------
    if (ImGui::CollapsingHeader("Scoring table")) {
        number("Budget", "What the mission starts with", settings.scoring.budget, -1e9f, 1e9f, 10, [](MapSettings& s, float v) {
            s.scoring.budget = v;
        }, "%.0f");
        for (std::size_t i = 0; i < settings.scoring.rows.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const model::MapScoreRow& row = settings.scoring.rows[i];
            TextBox box;
            std::snprintf(box.text.data(), box.text.size(), "%s", row.name.c_str());
            const float label_width = ImGui::CalcTextSize("Brightness").x + ImGui::GetStyle().ItemInnerSpacing.x;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - label_width));
            const bool renamed = ImGui::InputText("##name", box.text.data(), box.text.size());
            tip("What is scored");
            began();
            if (renamed) {
                const std::string typed = box.text.data();
                change([&](MapSettings& s) { s.scoring.rows[i].name = typed; }, "Score name");
            }
            ended();
            ImGui::SameLine();
            float points = row.points;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5);
            const bool scored = ImGui::DragFloat("##points", &points, 1, -1e6f, 1e6f, "%.0f");
            tip("The points it gives, or takes if negative");
            began();
            if (scored) {
                change([&](MapSettings& s) { s.scoring.rows[i].points = points; }, "Score points");
            }
            ended();
            ImGui::SameLine();
            if (remove_button("Delete this row")) {
                edit.edit_settings([&](MapSettings& s) {
                    s.scoring.rows.erase(s.scoring.rows.begin() + static_cast<std::ptrdiff_t>(i));
                }, "Remove score row");
            }
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add row")) {
            edit.edit_settings([](MapSettings& s) { s.scoring.rows.push_back({"New", 0}); }, "Add score row");
        }
        ui_mark("properties.score.add");
        help("The original's table is not known field by field, so a row is a name and a number.");
    }

    // --- Mission conditions --------------------------------------------------------------------
    if (ImGui::CollapsingHeader("Mission conditions")) {
        for (std::size_t i = 0; i < settings.conditions.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const model::MapCondition& c = settings.conditions[i];
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4);
            if (ImGui::BeginCombo("##kind", c.positive ? "Win" : "Lose")) {
                for (const bool positive : {true, false}) {
                    if (ImGui::Selectable(positive ? "Win" : "Lose", positive == c.positive)) {
                        edit.edit_settings([&](MapSettings& s) { s.conditions[i].positive = positive; }, "Condition kind");
                    }
                }
                ImGui::EndCombo();
            }
            tip("Win: the mission is won when it holds. Lose: it is lost");
            ImGui::SameLine();
            const editor::ConditionCounter* counter = editor::find_counter(c.counter);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11);
            if (ImGui::BeginCombo("##counter", counter ? counter->label : (c.counter.empty() ? "?" : c.counter.c_str()))) {
                const char* group = "";
                for (const editor::ConditionCounter& k : editor::condition_counters()) {
                    if (std::string(group) != k.group) {
                        group = k.group;
                        ImGui::SeparatorText(group);
                    }
                    if (ImGui::Selectable(k.label, c.counter == k.id)) {
                        const std::string id = k.id;
                        edit.edit_settings([&](MapSettings& s) { s.conditions[i].counter = id; }, "Condition counter");
                    }
                }
                ImGui::EndCombo();
            }
            tip("What is counted");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3);
            if (ImGui::BeginCombo("##comparison", c.comparison.c_str())) {
                for (const char* k : editor::comparisons()) {
                    if (ImGui::Selectable(k, c.comparison == k)) {
                        const std::string chosen = k;
                        edit.edit_settings([&](MapSettings& s) { s.conditions[i].comparison = chosen; }, "Condition comparison");
                    }
                }
                ImGui::EndCombo();
            }
            tip("How the count is compared with the value");
            ImGui::SameLine();
            float value = c.value;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5);
            const bool changed = ImGui::DragFloat("##value", &value, 1, 0, 1e6f, "%.0f");
            tip("The value to compare with");
            began();
            if (changed) {
                change([&](MapSettings& s) { s.conditions[i].value = value; }, "Condition value");
            }
            ended();
            ImGui::SameLine();
            if (remove_button("Delete this condition")) {
                edit.edit_settings([&](MapSettings& s) {
                    s.conditions.erase(s.conditions.begin() + static_cast<std::ptrdiff_t>(i));
                }, "Remove condition");
            }
            bool objective = c.objective;
            if (ImGui::Checkbox("Objective", &objective)) {
                edit.edit_settings([&](MapSettings& s) { s.conditions[i].objective = objective; }, "Condition objective");
            }
            tip("Shown in the list of objectives");
            if (c.objective) {
                ImGui::SameLine();
                TextBox box;
                std::snprintf(box.text.data(), box.text.size(), "%s", c.text.c_str());
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
                const bool typed = ImGui::InputText("##text", box.text.data(), box.text.size());
                tip("What the objective list says");
                began();
                if (typed) {
                    const std::string now = box.text.data();
                    change([&](MapSettings& s) { s.conditions[i].text = now; }, "Condition text");
                }
                ended();
            }
            ImGui::Separator();
            ImGui::PopID();
        }
        if (ImGui::SmallButton("Add condition")) {
            edit.edit_settings([](MapSettings& s) {
                model::MapCondition c;
                c.counter = "houses_burnt";
                c.comparison = ">=";
                c.value = 10;
                c.positive = false;
                s.conditions.push_back(c);
            }, "Add condition");
        }
        ui_mark("properties.condition.add");
        help("A later node editor for missions reads these as they are.");
    }

    // --- Problems ------------------------------------------------------------------------------
    for (const std::string& problem : editor::settings_problems(settings)) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
        ImGui::TextWrapped("%s", problem.c_str());
        ImGui::PopStyleColor();
    }

    // --- The map picture -----------------------------------------------------------------------
    if (ImGui::CollapsingHeader("Map picture", ImGuiTreeNodeFlags_DefaultOpen)) {
        picture_section(*document, edit);
    }
    ImGui::End();
}

void EditorApp::picture_section(editor::MapDocument& document, editor::MapEdit& edit) {
    const auto clear = [&] {
        if (picture_image_) {
            renderer_.destroy_ui_image(picture_image_);
            picture_image_ = 0;
        }
    };
    const auto show = [&](const model::Image& image) {
        clear();
        if (auto ui = renderer_.create_ui_image(image)) {
            picture_image_ = *ui;
            picture_aspect_ = static_cast<float>(image.width) / static_cast<float>(image.height);
        }
    };
    // What the document has, once per change.
    if (picture_source_.rgba.empty() && (!picture_loaded_ || *picture_loaded_ != document.picture())) {
        picture_loaded_ = document.picture();
        if (!document.picture().empty()) {
            if (auto image = codec::image::read_image(document.picture())) {
                show(*image);
            } else {
                clear();
                picture_message_ = image.error().message;
            }
        } else {
            clear();
        }
    }
    // ImGui retains the texture id until submission. Replace the preview before queuing
    // this frame's image, never from a control below it in the same frame.
    if (picture_refresh_ && !picture_source_.rgba.empty()) {
        show(editor::native_picture(picture_source_, picture_look_));
    }
    picture_refresh_ = false;
    const bool working = !picture_source_.rgba.empty();
    const auto adjusted_png = [&] {
        return editor::picture_png(editor::native_picture(picture_source_, picture_look_));
    };
    if (picture_image_) {
        // Use the window height, independent of scrolling. Leave room for the controls below.
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
        const float height = std::min(width / picture_aspect_, ImGui::GetWindowHeight() * 0.75f);
        const ImVec2 size{height * picture_aspect_, height};
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (width - size.x) * 0.5f);
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(picture_image_)), size);
        tip("North up. Preview opens the full-resolution image.");
        if (ImGui::Button("Preview")) {
            picture_message_.clear();
            const auto open = [&](ByteView png) {
                if (auto result = preview_minimap(setup_.cache_root, png); !result) {
                    picture_message_ = result.error().message;
                }
            };
            if (!working) {
                open(document.picture());
            } else if (auto png = adjusted_png()) {
                open(*png);
            } else {
                picture_message_ = png.error().message;
            }
        }
        ui_mark("properties.picture.preview");
        tip("Open the current picture, including adjustments, in your default PNG viewer.");
        same_line_if_fits(ImGui::GetFontSize() * 6 + ImGui::CalcTextSize("Render size").x +
                          ImGui::GetStyle().ItemInnerSpacing.x);
    } else {
        ImGui::TextDisabled("No picture yet");
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    ImGui::Combo("Render size", &picture_resolution_, "256\0" "512\0" "1024\0" "2048\0");
    tip("Longest edge in pixels. Render again to change resolution.");
    if (ImGui::Button("Render")) {
        if (auto image = view_->render_overview(256u << picture_resolution_)) {
            picture_source_ = std::move(*image);
            picture_refresh_ = true;
            picture_message_.clear();
        } else {
            picture_message_ = image.error().message;
        }
    }
    ui_mark("properties.picture.render");
    tip("Draw the terrain edge to edge at noon without lamps.");
    const float import_width = button_width("Import") + ImGui::GetStyle().ItemSpacing.x;
    same_line_if_fits(import_width + ImGui::GetFontSize() * 6);
    ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - import_width));
    ImGui::InputText("##picture_path", picture_path_.data(), picture_path_.size());
    tip("A picture file of your own (PNG, JPEG, TGA, BMP or DDS)");
    ImGui::SameLine();
    if (ImGui::Button("Import")) {
        std::ifstream in(std::filesystem::path(std::u8string(picture_path_.data(), picture_path_.data() + std::strlen(picture_path_.data()))),
                         std::ios::binary);
        const Bytes data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        auto image = data.empty() ? Result<model::Image>(make_error("cannot read that file"))
                                  : codec::image::read_image(data);
        if (image) {
            if (editor::is_picture(*image) && image->width <= 4096 && image->height <= 4096) {
                picture_source_ = std::move(*image);
                picture_look_ = {0, 0, 0, false};
                picture_refresh_ = true;
                picture_message_.clear();
            } else {
                picture_message_ = "Choose an image up to 4096 pixels per side.";
            }
        } else {
            picture_message_ = image.error().message;
        }
    }
    ui_mark("properties.picture.import");
    tip("Keep the original image size, up to 4096 pixels per side.");
    if (!picture_message_.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%s", picture_message_.c_str());
    }
    if (working) {
        bool again = false;
        const auto slider = [&](const char* label, const char* what, float& value) {
            const float label_width = ImGui::CalcTextSize("Brightness").x + ImGui::GetStyle().ItemInnerSpacing.x;
            ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - label_width));
            again = ImGui::SliderFloat(label, &value, -100, 100, "%.0f") || again;
            ui_mark(std::string("properties.picture.") + label);
            tip(what);
        };
        slider("Brightness", "Lighter or darker, in percent", picture_look_.brightness);
        slider("Contrast", "Flatter or harder, in percent", picture_look_.contrast);
        slider("Colour", "Greyer or more colourful, in percent", picture_look_.saturation);
        again = ImGui::Checkbox("Sharpen", &picture_look_.sharpen) || again;
        ui_mark("properties.picture.sharpen");
        if (again) {
            picture_refresh_ = true;
        }
        if (ImGui::Button("Use this picture")) {
            if (auto png = adjusted_png()) {
                edit.set_picture(std::move(*png), "Map picture");
                picture_source_ = {};
                picture_loaded_.reset();
            }
        }
        ui_mark("properties.picture.use");
        tip("Keep it: it is saved with the map");
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            picture_source_ = {};
            picture_loaded_.reset();
        }
    }
    if (!document.picture().empty() && !working) {
        if (ImGui::SmallButton("Remove picture")) {
            edit.set_picture({}, "Remove map picture");
            picture_loaded_.reset();
        }
        tip("The map has none then");
    }
    help("Render again after changing the map. Bake writes a DDS at the saved resolution.");
}

} // namespace oe::editor_app
