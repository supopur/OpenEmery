#include "package_dialog.hpp"

#include "log.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/drivers/map_picture.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace oe::editor_app {

namespace {

std::string utf8(const std::filesystem::path& path) {
    const std::u8string s = path.u8string();
    return {s.begin(), s.end()};
}

std::filesystem::path from_utf8(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::string size_text(std::uint64_t bytes) {
    char text[32];
    const double mb = static_cast<double>(bytes) / (1024 * 1024);
    if (mb >= 1) {
        std::snprintf(text, sizeof text, mb >= 100 ? "%.0f MB" : "%.1f MB", mb);
    } else {
        std::snprintf(text, sizeof text, "%.0f KB", static_cast<double>(bytes) / 1024);
    }
    return text;
}

} // namespace

PackageDialog::~PackageDialog() {
    stop_ = true; // the future waits for the job
}

void PackageDialog::open(std::filesystem::path mod, std::vector<std::filesystem::path> below) {
    if (running_.valid()) {
        open_ = true;
        return;
    }
    mod_ = std::move(mod);
    below_ = std::move(below);
    if (!mod_.has_filename()) { // a path that ends in a slash
        mod_ = mod_.parent_path();
    }
    std::snprintf(in_.data(), in_.size(), "%s", utf8(mod_.parent_path()).c_str());
    std::snprintf(name_.data(), name_.size(), "%s", utf8(mod_.filename()).c_str());
    query_ = {};
    message_.clear();
    report_ = {};
    checked_ = false;
    open_ = true;
    start(Job::Check);
}

std::filesystem::path PackageDialog::target() const {
    const std::string name = name_.data();
    return from_utf8(in_.data()) / from_utf8(folder_ ? name + " export" : name + ".oemod");
}

void PackageDialog::start(Job job) {
    bake::ModBakeOptions options;
    options.mod = mod_;
    options.below = below_;
    options.out = target();
    options.dry_run = job == Job::Check;
    options.progress = [this](std::string_view stage, std::size_t done, std::size_t total) {
        part_ = total == 0 ? 0.0f : static_cast<float>(done) / static_cast<float>(total);
        const std::lock_guard lock(stage_lock_);
        stage_ = stage;
        return !stop_;
    };
    if (job == Job::Write && !folder_) {
        // The menus' pictures, so that players need not wait for them.
        if (const std::string program = drivers::find_picture_program(); !program.empty()) {
            std::vector<std::string> folders;
            for (const auto& folder : below_) {
                folders.push_back(utf8(folder));
            }
            folders.push_back(utf8(mod_));
            options.draw_map = [program, folders](const auto& picture, const auto& keep_going) {
                return drivers::draw_map_picture(program, folders, picture, keep_going);
            };
            options.draw_units = [program, folders](const auto& keep_going) {
                return drivers::draw_unit_pictures(program, folders, keep_going);
            };
        }
    }
    stop_ = false;
    part_ = 0;
    job_ = job;
    running_ = std::async(std::launch::async, [options = std::move(options), folder = folder_] {
        return folder ? bake::export_mod(options) : bake::bake_mod(options);
    });
}

void PackageDialog::report_lists() {
    const auto count = [](const char* name, std::size_t n) {
        return std::string(name) + " " + std::to_string(n) + "###" + name;
    };
    const std::string tabs[] = {count("Left out", report_.dropped.size()),
                                count("Unsure", report_.by_pattern.size()),
                                count("Problems", report_.warnings.size() + report_.errors.size())};
    constexpr const char* kAbout[] = {
        "Nothing refers to these files. They are not in the result; your mod keeps them.",
        "Kept, but only because a script builds file names that could mean them.",
        "What could not be read or converted. Such files are kept as they are."};
    switch (button_row({{tabs[0].c_str(), kAbout[0]}, {tabs[1].c_str(), kAbout[1]}, {tabs[2].c_str(), kAbout[2]}})) {
    case 0:
        list_ = 0;
        break;
    case 1:
        list_ = 1;
        break;
    case 2:
        list_ = 2;
        break;
    default:
        break;
    }
    ImGui::TextDisabled("%s", kAbout[list_]);
    if (list_ == 2) {
        if (ImGui::BeginChild("problems", ImVec2(0, 16 * ImGui::GetFontSize()), ImGuiChildFlags_Borders)) {
            for (const auto* list : {&report_.errors, &report_.warnings}) {
                for (const std::string& line : *list) {
                    ImGui::TextWrapped("%s", line.c_str());
                }
            }
        }
        ImGui::EndChild();
        return;
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##find", "Search", query_.data(), query_.size());
    const std::vector<bake::ReportedFile>& files = list_ == 0 ? report_.dropped : report_.by_pattern;
    const std::string wanted = vfs::fold_case(query_.data());
    if (const std::string now = std::to_string(list_) + wanted; now != rows_for_) {
        rows_for_ = now;
        rows_.clear();
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (wanted.empty() || vfs::fold_case(files[i].path).find(wanted) != std::string::npos) {
                rows_.push_back(i);
            }
        }
    }
    if (!ImGui::BeginTable("files", 3,
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Borders |
                               ImGuiTableFlags_Resizable,
                           ImVec2(0, 16 * ImGui::GetFontSize()))) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("File", ImGuiTableColumnFlags_WidthStretch, 3);
    ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 5 * ImGui::GetFontSize());
    ImGui::TableSetupColumn("Why", ImGuiTableColumnFlags_WidthStretch, 2);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows_.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const bake::ReportedFile& file = files[rows_[static_cast<std::size_t>(i)]];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(file.path.c_str());
            tip(file.path.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(size_text(file.size).c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", file.reason.c_str());
            tip(file.reason.c_str());
        }
    }
    ImGui::EndTable();
}

void PackageDialog::draw(drivers::Renderer& renderer, Log& log) {
    if (running_.valid() && running_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const Job done = std::exchange(job_, Job::None);
        bake::ModBakeReport report = running_.get();
        rows_for_ = "-";
        if (stop_) {
            message_ = "Stopped";
        } else {
            report_ = std::move(report);
            checked_ = true;
            if (done == Job::Write && report_.errors.empty()) {
                message_ = "Written: " + utf8(target());
                log.add(message_ + " (" + size_text(report_.bytes_out) + ")");
            } else if (!report_.errors.empty()) {
                message_ = report_.errors.front();
                log.add("pack: " + message_);
            }
        }
    }
    constexpr const char* kTitle = "Pack mod";
    if (!open_) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(46 * em, 0));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize)) {
        return;
    }
    const bool busy = running_.valid();
    ImGui::BeginDisabled(busy);
    int kind = folder_ ? 1 : 0;
    if (ImGui::Combo(prop("Result"), &kind, "One file for players (.oemod)\0Folder to edit further\0")) {
        folder_ = kind == 1;
        message_.clear();
    }
    ui_mark("pack.kind");
    tip("Package format");
    if (auto chosen = renderer.take_chosen_folder()) {
        std::snprintf(in_.data(), in_.size(), "%s", chosen->c_str());
    }
    ImGui::InputText(prop("Save in", button_width("Browse...") + ImGui::GetStyle().ItemSpacing.x), in_.data(),
                     in_.size());
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        renderer.choose_folder(in_.data());
    }
    ImGui::InputText(prop("Name"), name_.data(), name_.size());
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (busy) {
        std::string stage;
        {
            const std::lock_guard lock(stage_lock_);
            stage = stage_;
        }
        ImGui::ProgressBar(part_, ImVec2(-FLT_MIN, 0),
                           (stage.empty() ? std::string(job_ == Job::Check ? "Looking" : "Packing") : stage).c_str());
    } else if (checked_) {
        ImGui::Text("%zu of %zu files kept, %s of %s left out", report_.kept, report_.files,
                    size_text(report_.bytes_dropped).c_str(), size_text(report_.bytes_in).c_str());
        ui_mark("pack.checked");
    }
    if (checked_ && !busy) {
        report_lists();
    }
    if (!message_.empty()) {
        ImGui::TextWrapped("%s", message_.c_str());
    }
    std::error_code error;
    const bool there = !busy && std::filesystem::exists(target(), error);
    if (there && folder_) {
        ImGui::TextDisabled("That folder is there already: choose another name.");
    } else if (there) {
        ImGui::TextDisabled("Replaces the file that is there.");
    }
    const int pressed =
        dialog_footer(folder_ ? "Export" : "Pack", !busy && checked_ && name_[0] && in_[0] && !(there && folder_),
                      "pack.ok", "pack.cancel");
    if (pressed > 0) {
        message_.clear();
        start(Job::Write);
    } else if (pressed < 0) {
        if (busy) {
            stop_ = true; // once more closes
        } else {
            open_ = false;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

} // namespace oe::editor_app
