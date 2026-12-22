#pragma once
// The "New prototype" window (docs/editor.md "New prototypes"): one screen with the type, what to
// start from, the name and the folder. The logic is in oe/editor/new_prototype.hpp.

#include "workspace.hpp"

#include "oe/editor/asset_folders.hpp"
#include "oe/editor/new_prototype.hpp"

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace oe::editor_app {

// What is filled in already, by whoever asked for the window.
struct NewPrefill {
    editor::PrototypeStart start = editor::PrototypeStart::Model;
    std::string source; // of a copy or variant, a path the files read
    std::string folder; // "Prototypes/..." or ""
    std::string model;
};

class NewPrototypeDialog {
  public:
    enum class Outcome { None, Created, NewMod, OpenMod };

    void open(const NewPrefill& prefill);
    bool is_open() const { return open_; }
    void close() { open_ = false; }
    // Draws the window while it is open.
    Outcome draw(Workspace& workspace, drivers::Renderer& renderer);
    // After Created: the new prototype, as the path the engine names it by ("mod:....e4p") and as
    // its file in the mod.
    const std::string& created() const { return created_; }
    const std::string& created_file() const { return created_file_; }
    // A model was copied into the mod since the last call: the asset list is to be read again.
    bool take_imported() { return std::exchange(imported_, false); }
    // Why the last Create failed; for scripts and tests.
    const std::string& error() const { return error_; }

  private:
    void refresh(Workspace& workspace);
    void set_kind(editor::PrototypeKind kind);
    void pick_source(const std::string& path);
    void asset_list(Workspace& workspace, const std::vector<std::uint32_t>& list, std::string& chosen,
                    float height, bool source);
    bool folder_combo(const Workspace& workspace);
    void import_model(Workspace& workspace, const std::string& file);
    bool create(Workspace& workspace);
    std::string folder_text() const;

    bool open_ = false, appearing_ = false, imported_ = false, importing_ = false;
    editor::PrototypeStart start_ = editor::PrototypeStart::Model;
    editor::PrototypeKind kind_ = editor::PrototypeKind::Object;
    std::string source_, model_;
    std::array<char, 101> name_{};
    std::array<char, 65> file_{};
    std::array<char, 256> folder_{};
    bool file_typed_ = false, folder_chosen_ = false;
    std::array<char, 128> query_{}, model_query_{};
    std::vector<std::uint32_t> sources_, models_;
    std::vector<std::string> folders_;
    std::shared_ptr<const editor::AssetIndex> index_; // what the lists index
    bool stale_ = true;
    std::string error_, created_, created_file_;
};

} // namespace oe::editor_app
