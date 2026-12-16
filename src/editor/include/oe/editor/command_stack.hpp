#pragma once
// The history of a document: unlimited undo and redo of editor commands.
//
// Undo is bounded in memory, not in length: steps far from the present are moved to a file and come
// back when undo or redo reaches them.

#include "oe/editor/document.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>

namespace oe::editor {

// What happened to a document, as a journal records it.
enum class Change : std::uint8_t { Apply = 1, Merge = 2, Undo = 3, Redo = 4 };

class CommandStack {
  public:
    struct Options {
        std::size_t memory_cap = std::size_t{1} << 30;
        std::filesystem::path spill_file; // empty: every step stays in memory, whatever the cap
    };
    // Told every change, with the written command: replaying them on the document as it was gives
    // the document as it is.
    using Listener = std::function<void(Change, std::uint64_t serial, const Bytes& command)>;

    CommandStack(Document& document, Options options);
    CommandStack(const CommandStack&) = delete;
    CommandStack& operator=(const CommandStack&) = delete;
    ~CommandStack();

    void set_listener(Listener listener) { listener_ = std::move(listener); }

    // Applies the command and makes it a step, or part of the last step (Command::merge). The redo
    // steps are gone.
    void push(std::unique_ptr<Command> command);
    // The next push starts a step of its own: called when a drag or a brush stroke ends.
    void seal() { sealed_ = true; }

    // Commands pushed from begin() to the matching end() are one step. abort() takes them back.
    void begin(std::string label);
    void end();
    void abort();
    bool in_transaction() const { return depth_ > 0; }

    // False if there is nothing to undo or redo, inside a transaction, or if a step on disk cannot
    // be read back (take_problem() says why).
    bool undo();
    bool redo();
    // Forgets the undone steps: a drag that was cancelled is undone and not offered again.
    void discard_redo() { drop_redo(); }
    // Undoes or redoes until `position` steps are applied.
    void jump(std::size_t position);
    // Forgets every step; the document stays as it is and counts as saved.
    void clear();

    std::size_t size() const { return steps_.size(); }
    std::size_t position() const { return position_; } // steps applied
    bool can_undo() const { return position_ > 0 && depth_ == 0; }
    bool can_redo() const { return position_ < steps_.size() && depth_ == 0; }
    const std::string& label(std::size_t step) const { return steps_[step].label; }

    // Unsaved changes: some part of the document is not as it was saved. Undoing back to the saved
    // state makes it clean again.
    bool dirty() const { return unsaved_ || dirty_parts_ > 0; }
    std::vector<std::string> dirty_parts() const;
    void mark_saved();
    // The document differs from its file for a reason the steps do not show (recovery).
    void mark_unsaved() { unsaved_ = true; }
    // Whether the document at `position` is the saved one.
    bool saved_at(std::size_t position) const { return state_at(position) == saved_state_; }

    // Recovery: does again what a listener was told. The listener hears nothing of it.
    void replay(Change change, std::uint64_t serial, std::unique_ptr<Command> command);

    std::size_t memory_used() const { return memory_; }
    std::size_t memory_cap() const { return options_.memory_cap; }
    std::size_t steps_on_disk() const { return on_disk_; }
    // The last trouble with the file of old steps, once.
    std::string take_problem() { return std::exchange(problem_, {}); }

    static Bytes write_command(const Command& command);
    // Null if the bytes are damaged or of a type the registry does not have.
    static std::unique_ptr<Command> read_command(ByteView data, const CommandRegistry& registry);

  private:
    struct PartChange {
        std::uint32_t part;
        std::uint64_t before, after;
    };
    struct SelectionChange {
        Selection before, after;
    };
    struct Step {
        std::unique_ptr<Command> command; // null: on disk
        std::string label;
        std::uint64_t serial = 0;   // its name in the journal
        std::uint64_t revision = 0; // of the document after it
        std::vector<PartChange> parts;
        std::unique_ptr<SelectionChange> selection; // only if the command changed it
        std::size_t command_bytes = 0, own_bytes = 0;
        std::int64_t disk_offset = -1; // -1: not in the file
        std::uint32_t disk_size = 0;
    };

    // Makes an applied command the newest step.
    void add_step(std::unique_ptr<Command> command, Selection before, std::uint64_t serial);
    bool merge_step(Command& command, const Selection& before);
    void drop_redo();
    void set_part(std::uint32_t part, std::uint64_t revision);
    void apply_parts(Step& step, const Command& command);
    void account(Step& step);
    bool load(std::size_t index);
    bool spill(Step& step);
    void enforce_cap();
    void tell(Change change, const Step& step);
    std::uint64_t state_at(std::size_t position) const {
        return position == 0 ? 0 : steps_[position - 1].revision;
    }

    Document& document_;
    Options options_;
    Listener listener_;
    std::vector<Step> steps_;
    std::size_t position_ = 0;
    // Steps [resident_from_, resident_to_) hold their command; the others are on disk.
    std::size_t resident_from_ = 0, resident_to_ = 0;
    bool sealed_ = true;
    int depth_ = 0;
    std::vector<std::unique_ptr<Command>> transaction_;
    std::string transaction_label_;
    Selection transaction_selection_;

    std::uint64_t next_serial_;
    std::uint64_t saved_state_ = 0;
    bool unsaved_ = false;
    std::unordered_map<std::string, std::uint32_t> part_ids_;
    std::vector<std::string> part_names_;
    std::vector<std::uint64_t> part_now_, part_saved_;
    std::size_t dirty_parts_ = 0;

    std::size_t memory_ = 0;
    std::size_t on_disk_ = 0;
    std::fstream file_;
    std::int64_t file_end_ = 0;
    std::string problem_;
};

} // namespace oe::editor
