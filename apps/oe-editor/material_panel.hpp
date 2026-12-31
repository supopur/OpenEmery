#pragma once
// The window a material is edited in (docs/editor.md "Materials"), and the card that imports one
// from a zip, a folder or pictures. The values and their history are editor::MaterialEditor.

#include "ball_preview.hpp"
#include "log.hpp"
#include "workspace.hpp"

#include "oe/editor/material_document.hpp"
#include "oe/materials/import.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace oe::editor_app {

class MaterialPanel {
  public:
    // The references must outlive it; the workspace must too (destroy this first).
    MaterialPanel(drivers::Renderer& renderer, Workspace& workspace, Log& log);

    // Opens the material `file` (a path from the root of the game's files), after asking about
    // unsaved changes of another.
    void open(const std::string& file);
    // A new material in `folder` ("" for Materials), from the values of `parent` if given (a variant).
    void create(const std::string& folder, const std::string& parent = {});
    // The card for a zip, folder or picture.
    void import_source(const std::filesystem::path& source);
    // The card for a picture among the game's files, with those beside it: nothing is copied.
    void import_texture(const std::string& texture, const std::filesystem::path& disk);
    // Runs `then`, at once or after asking about unsaved changes that it would drop.
    void guard(std::function<void()> then);

    // The window, the card and the question; once a frame.
    void draw();

    bool focused() const { return focused_; }
    bool dirty() const { return editor_ && editor_->dirty(); }
    void undo() { if (editor_) editor_->undo(); }
    void redo() { if (editor_) editor_->redo(); }
    bool save();
    // The files are about to be read anew: nothing may be reading them.
    void stop_reading();

    // Materials written since the last call, for what shows them.
    std::vector<std::string> take_saved() { return std::exchange(saved_, {}); }
    // A material that was just made: the browser selects it.
    std::string take_created() { return std::exchange(created_, {}); }

  private:
    struct Imported {
        std::string error;
        materials::Proposal proposal;
        std::shared_ptr<std::vector<materials::NamedFile>> files; // every picture of the source
        std::string in_place;                                     // their folder among the game's files
    };
    bool writable() const;
    bool write_file(const std::string& path, ByteView data);
    std::string free_path(const std::string& folder, const std::string& name) const;
    void load(const std::string& file);
    void window();
    void values();
    void layers();
    // A row's socket: hollow without a picture, filled with one; its popup picks, clears, chooses the
    // channel; a picture can be dropped on it or on the item before it.
    void socket(const char* id, model::MapRef model::SurfaceMaterial::*map);
    void set_map(model::MapRef model::SurfaceMaterial::*map, const std::string& path);
    void slider(const char* label, float value, float low, float high, const char* format,
                const std::function<void(model::SurfaceMaterial&, float)>& set, float reserve = 0);
    void change(const char* label, const std::function<void(model::SurfaceMaterial&)>& edit,
                std::uint64_t gesture = 0);
    void start_import(std::filesystem::path source, std::string in_place);
    void card();
    void finish_import();
    void question();

    Workspace& workspace_;
    Log& log_;
    std::unique_ptr<editor::MaterialEditor> editor_;
    BallPreview ball_, card_ball_;
    std::uint64_t shown_revision_ = 0;
    std::uint64_t gesture_ = 0;
    bool open_ = false, focused_ = false, bring_ = false, link_size_ = true;
    std::vector<std::string> saved_;
    std::string created_;

    std::function<void()> then_;
    bool asking_ = false;

    std::future<Imported> reading_;
    std::optional<Imported> card_;
    std::array<char, 101> name_{};
    bool card_changed_ = false;
};

} // namespace oe::editor_app
