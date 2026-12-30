#include "livery_picker.hpp"

#include "engine_data.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/new_prototype.hpp"
#include "oe/ui/livery.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace oe::editor_app {
namespace {

constexpr float kAspect = ui::kLiveryWidth / ui::kLiveryHeight;
constexpr std::size_t kMaxFile = std::size_t{16} << 20;
constexpr std::uint32_t kMaxSide = 8192;
constexpr const char* kServiceNames[] = {"Fire", "Police", "Ambulance", "Technical"};

std::filesystem::path to_path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::optional<model::Image> decode(ByteView data) {
    if (codec::image::is_dds(data)) {
        const auto texture = codec::image::read_dds(data);
        if (!texture || texture->width > kMaxSide || texture->height > kMaxSide) {
            return std::nullopt;
        }
        auto level = codec::image::decode_level(*texture, kMaxSide);
        return level ? std::optional(std::move(*level)) : std::nullopt;
    }
    const auto size = codec::image::image_size(data);
    if (!size || size->width > kMaxSide || size->height > kMaxSide) {
        return std::nullopt;
    }
    auto image = codec::image::read_image(data);
    return image ? std::optional(std::move(*image)) : std::nullopt;
}

// "OpenEmery/Liveries/north.png" -> "north"
std::string short_name(std::string_view path) {
    path.remove_prefix(path.find_last_of('/') + 1); // npos + 1 is 0
    return std::string(path.substr(0, path.find_last_of('.')));
}

} // namespace

LiveryPicker::LiveryPicker(drivers::Renderer& renderer, assets::AssetLoader& loader, Workspace& workspace,
                           const std::string* scripted)
    : renderer_(renderer), loader_(loader), workspace_(workspace), scripted_(scripted) {}

LiveryPicker::~LiveryPicker() {
    for (const auto& [path, strip] : strips_) {
        if (strip.image) {
            renderer_.destroy_ui_image(strip.image);
        }
    }
}

const LiveryPicker::Strip& LiveryPicker::strip(const std::string& path) {
    const auto [it, fresh] = strips_.try_emplace(path);
    if (!fresh) {
        return it->second;
    }
    std::optional<model::Image> image;
    if (workspace_.project) { // one just imported is not mounted yet
        const auto file = editor::file_in_folder(workspace_.project->folder(), path);
        if (std::error_code ec; !file.empty() && std::filesystem::exists(file, ec)) {
            if (const auto data = editor::read_file(file, kMaxFile)) {
                image = decode(*data);
            }
        }
    }
    if (!image) {
        image = viewer::interface_picture(loader_, path);
    }
    if (image && image->valid() && !image->rgba.empty()) {
        if (const auto made = renderer_.create_ui_image(*image)) {
            it->second = {*made, static_cast<float>(image->width) / static_cast<float>(image->height),
                          ui::light_livery(*image)};
        }
    }
    return it->second;
}

// As bar.css draws the band: the strip as high as it, over nearly black, the text in its upper part.
void LiveryPicker::draw(ImDrawList& list, ImVec2 from, ImVec2 to, const std::string& path, const char* text) {
    const Strip none, &s = path.empty() ? none : strip(path);
    const float width = to.x - from.x, height = to.y - from.y;
    list.PushClipRect(from, to, true);
    list.AddRectFilled(from, to, IM_COL32(20, 24, 26, 255));
    if (s.image) {
        list.AddImage(ImTextureRef(static_cast<ImTextureID>(s.image)), from, ImVec2(from.x + height * s.aspect, to.y));
    }
    const float size = std::min(height * 0.55f, 1.5f * ImGui::GetFontSize());
    list.AddText(ImGui::GetFont(), size, ImVec2(from.x + width * 0.028f, from.y + (height * 0.8f - size) / 2),
                 s.light ? IM_COL32(29, 35, 38, 255) : IM_COL32(243, 241, 234, 255), text);
    list.PopClipRect();
}

bool LiveryPicker::row(const char* label, const std::string& path, bool chosen) {
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 to(from.x + width, from.y + width / kAspect);
    ImGui::PushID(path.c_str());
    ImGui::PushID(label);
    const bool clicked = ImGui::InvisibleButton("##strip", ImVec2(width, width / kAspect));
    ui_mark("livery." + vfs::fold_case(label));
    if (ImGui::IsItemVisible()) {
        ImDrawList& list = *ImGui::GetWindowDrawList();
        draw(list, from, to, path, label);
        if (chosen || ImGui::IsItemHovered() || ImGui::IsItemFocused()) {
            list.AddRect(from, to, ImGui::GetColorU32(ImGuiCol_Text), 0.0f, chosen ? 3.0f : 1.0f);
        }
    }
    ImGui::PopID();
    ImGui::PopID();
    return clicked;
}

void LiveryPicker::look_up(const std::string& prototype) {
    if (unit_ == prototype) {
        return;
    }
    unit_ = prototype;
    service_ = model::Service::Count;
    title_.clear();
    if (!catalog_) {
        const codec::legacy::FileReader read = [this](const std::string& p) { return loader_.read(p); };
        catalog_ = std::make_unique<model::UnitCatalog>(
            codec::legacy::load_unit_catalog(loader_.vfs().list(), read, nullptr));
        texts_ = codec::legacy::load_string_tables(read, "us", nullptr);
    }
    if (const model::UnitEntry* unit = catalog_->for_prototype(prototype)) {
        service_ = unit->service;
    }
    if (const auto* portrait = catalog_->portrait_of(prototype)) {
        title_ = model::portrait_name(texts_, *portrait);
    }
}

std::string LiveryPicker::import(const std::string& file) {
    const std::filesystem::path from = to_path(file);
    const auto data = editor::read_file(from, kMaxFile);
    if (!data || !decode(*data)) {
        error_ = "This picture cannot be read.";
        return {};
    }
    const std::u8string stem8 = from.stem().u8string(), ending8 = from.extension().u8string();
    std::string stem = editor::file_name_from(std::string(stem8.begin(), stem8.end()));
    if (stem.empty()) {
        stem = "livery";
    }
    const std::string ending = vfs::fold_case(std::string(ending8.begin(), ending8.end()));
    // A name that is taken by another picture gets a number.
    for (int n = 1; n < 1000; ++n) {
        const std::string path = ui::kLiveryFolder + stem + (n > 1 ? "_" + std::to_string(n) : "") + ending;
        const auto to = editor::file_in_folder(workspace_.project->folder(), path);
        std::error_code ec;
        if (std::filesystem::exists(to, ec)) {
            if (const auto there = editor::read_file(to, kMaxFile); there && *there == *data) {
                return path;
            }
            continue;
        }
        std::filesystem::create_directories(to.parent_path(), ec);
        if (auto written = editor::write_file_atomic(to, *data); !written) {
            error_ = written.error().message;
            return {};
        }
        strips_.erase(path); // it was missing before
        workspace_.rescan();
        added_ = true;
        return path;
    }
    error_ = "Too many pictures have this name.";
    return {};
}

bool LiveryPicker::field(const std::string& prototype, const std::string& name, std::string& value) {
    look_up(prototype);
    const std::string before = value, own = ui::service_livery(service_);
    const std::string& title = title_.empty() ? name : title_;
    ImGui::PushID("livery");
    ImGui::TextDisabled("Livery");
    if (row(title.empty() ? "Name" : title.c_str(), value.empty() ? own : value, false)) {
        error_.clear();
        ImGui::OpenPopup("liveries");
    }
    ui_mark("prototype.livery");
    ImGui::SetItemTooltip("%s", value.empty() ? "Service livery" : value.c_str());
    if (!value.empty() && !strip(value).image) {
        warning("This picture is missing.");
    }

    const bool writable = workspace_.project && !workspace_.project->read_only();
    bool close = false;
    if (importing_) {
        auto chosen = renderer_.take_chosen_folder();
        if (scripted_ && !scripted_->empty()) {
            chosen = *scripted_;
        }
        if (chosen && writable) {
            importing_ = false;
            if (std::string path = import(*chosen); !path.empty()) {
                value = std::move(path);
                close = true;
            }
        }
    }

    const float em = ImGui::GetFontSize();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({std::min(26 * em, screen.x * 0.9f), std::min(32 * em, screen.y * 0.8f)});
    if (ImGui::BeginPopup("liveries")) {
        if (ImGui::IsWindowAppearing()) {
            search_.fill(0);
        }
        if (close || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetNextItemWidth(-(button_width("Import...") + ImGui::GetStyle().ItemSpacing.x));
        ImGui::InputTextWithHint("##query", "Search liveries", search_.data(), search_.size());
        ui_mark("livery.search");
        ImGui::SameLine();
        ImGui::BeginDisabled(!writable);
        if (ImGui::Button("Import...")) {
            error_.clear();
            (void)renderer_.take_chosen_folder(); // an answer nobody waited for
            importing_ = true;
            if (!scripted_ || scripted_->empty()) {
                renderer_.choose_file({}, "Pictures", "png;jpg;jpeg;tga;bmp;dds");
            }
        }
        ui_mark("livery.import");
        ImGui::EndDisabled();
        if (!error_.empty()) {
            warning(error_.c_str());
        }
        const std::string wanted = vfs::fold_case(search_.data()), chosen = vfs::fold_case(value);
        const auto offer = [&](const std::string& label, const std::string& shown, const std::string& path) {
            if (vfs::fold_case(label).find(wanted) != std::string::npos &&
                row(label.c_str(), shown, vfs::fold_case(path) == chosen)) {
                value = path;
                ImGui::CloseCurrentPopup();
            }
        };
        if (ImGui::BeginChild("rows", ImVec2(0, 0))) {
            offer("Service default", own, {});
            for (std::size_t i = 0; i < model::kServiceCount; ++i) {
                const std::string path = ui::service_livery(static_cast<model::Service>(i));
                offer(kServiceNames[i], path, path);
            }
            if (const auto index = workspace_.index) {
                const std::string folder = vfs::fold_case(ui::kLiveryFolder);
                for (const editor::Asset& asset : index->assets()) {
                    if (asset.kind == model::AssetKind::Texture && vfs::fold_case(asset.path).starts_with(folder)) {
                        offer(short_name(asset.path), asset.path, asset.path);
                    }
                }
            }
        }
        ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return value != before;
}

} // namespace oe::editor_app
