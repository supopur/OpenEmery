#include "bug_dialog.hpp"

#include "log.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/crash/send.hpp"
#include "oe/drivers/renderer.hpp"

#include "imgui.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace oe::editor_app {
namespace {

constexpr const char* kTitle = "Report a bug";

} // namespace

BugDialog::~BugDialog() {
    drop_picture();
}

void BugDialog::drop_picture() {
    if (image_) {
        renderer_.destroy_ui_image(image_);
    }
    image_ = 0;
    picture_ = {};
}

void BugDialog::open(model::Image picture) {
    drop_picture();
    for (std::size_t i = 3; i < picture.rgba.size(); i += 4) {
        picture.rgba[i] = 255;
    }
    picture_ = codec::image::shrink(std::move(picture), 1920, 1200);
    if (!picture_.rgba.empty()) {
        if (auto image = renderer_.create_ui_image(picture_)) {
            image_ = *image;
        } else {
            picture_ = {}; // what cannot be shown is not sent
        }
    }
    details_ = crash::bug_details();
    error_.clear();
    attach_ = true;
    open_ = true;
}

void BugDialog::draw() {
    const crash::BugSending sending = crash::bug_sending();
    if (sending_ && !sending.busy) {
        sending_ = false;
        if (sending.last == crash::Answer::Taken) {
            note_.fill(0);
            open_ = false;
            log_.add("Bug report sent. Thank you!");
        } else {
            error_ = crash::explain(sending.last);
            if (!open_) {
                log_.add("Bug report not sent: " + error_);
            }
        }
    }
    if (!open_ && !ImGui::IsPopupOpen(kTitle)) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    const float em = ImGui::GetFontSize();
    const ImVec2 screen = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize({std::min(62 * em, screen.x * 0.95f), 0});
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    const float gap = 2 * ImGui::GetStyle().ItemSpacing.x;
    const float half = (ImGui::GetContentRegionAvail().x - gap) / 2;
    const float height = std::min(24 * em, screen.y * 0.6f);

    ImGui::BeginGroup();
    ImGui::TextUnformatted("What went wrong?");
    const std::array<char, 2001> before = note_;
    ImGui::InputTextMultiline("##note", note_.data(), note_.size(), {half, height * 0.42f},
                              ImGuiInputTextFlags_WordWrap);
    ui_mark("bug.note");
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        note_ = before; // Escape closes the dialog; the field would also take back what was typed
    }
    ImGui::Spacing();
    ImGui::TextUnformatted("Sent with it");
    ImGui::BeginChild("details", {half, std::max(4 * em, height - (ImGui::GetCursorPosY() - ImGui::GetCursorStartPos().y))},
                      ImGuiChildFlags_Borders);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(details_.data(), details_.data() + details_.size());
    ImGui::PopTextWrapPos();
    ImGui::EndChild();
    ImGui::EndGroup();

    ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    if (image_) {
        ImGui::BeginDisabled(sending.busy);
        ImGui::Checkbox("Attach picture", &attach_);
        ImGui::EndDisabled();
        ui_mark("bug.attach");
        const float width = static_cast<float>(picture_.width), tall = static_cast<float>(picture_.height);
        const float by = std::min(half / width, (height - 2 * em) / tall);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, attach_ ? 1.0f : 0.2f);
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(image_)), {width * by, tall * by});
        ImGui::PopStyleVar();
    } else {
        ImGui::TextDisabled("No picture");
    }
    ImGui::EndGroup();

    if (!error_.empty()) {
        warning(error_.c_str());
    } else {
        ImGui::TextDisabled("%s", sending.busy ? "Sending the report." : "Nothing is sent until you press Send.");
    }
    const bool written = std::string_view(note_.data()).find_first_not_of(" \n") != std::string_view::npos;
    const int pressed = dialog_footer("Send", written && !sending.busy, "bug.send", "bug.cancel");
    if (pressed > 0) {
        crash::BugReport report{note_.data(), details_, {}};
        if (attach_ && image_) {
            if (auto file = codec::image::write_jpeg(picture_, 85)) {
                const auto* bytes = reinterpret_cast<const std::uint8_t*>(file->data());
                report.picture.assign(bytes, bytes + file->size());
            }
        }
        error_.clear();
        sending_ = true;
        crash::send_bug(std::move(report));
    } else if (pressed < 0) {
        open_ = false;
    }
    if (!open_) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace oe::editor_app
