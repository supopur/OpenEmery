#pragma once
// What the editor edits: documents, and the commands that change them.
//
// Editor commands are not the simulation's commands (oe::sim::Command, D-018): they change a
// document, never a running world, and nothing here knows the simulation. Playing inside the editor
// (the last phase) will build a simulation from a copy of a document and throw it away, so no game
// state comes back.

#include "oe/core/result.hpp"
#include "oe/editor/selection.hpp"
#include "oe/editor/serialize.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace oe::editor {

class Document;

// One change of a document that can be taken back. It holds what it needs for both ways (old and
// new values, never a copy of the document) and can be written to bytes: for the journal that
// recovery replays, and for undo steps moved to disk.
class Command {
  public:
    virtual ~Command() = default;

    virtual std::string_view type() const = 0; // its name in journals: never changed
    virtual std::string label() const = 0;     // in the Edit menu and the history

    // apply() follows construction or revert(), revert() follows apply(). Both keep the
    // document's selection valid (what they remove is deselected) and must not crash on elements
    // that are not there: a journal can be damaged.
    virtual void apply(Document& document) = 0;
    virtual void revert(Document& document) = 0;

    // Takes over `next`, which was applied right after this one, so that both are one step (a
    // drag). False if they are about different things.
    virtual bool merge(const Command& next) {
        (void)next;
        return false;
    }

    // The files (or parts) of the document it changes, for dirty tracking.
    virtual void parts(std::vector<std::string>& out) const = 0;
    virtual std::size_t bytes() const = 0; // memory held, for the cap
    virtual void write(ByteWriter& out) const = 0;
};

// A command of one document type: apply_to() and revert_in() get that type.
template <class D> class CommandOf : public Command {
  public:
    void apply(Document& document) final { apply_to(static_cast<D&>(document)); }
    void revert(Document& document) final { revert_in(static_cast<D&>(document)); }

  protected:
    virtual void apply_to(D& document) = 0;
    virtual void revert_in(D& document) = 0;
};

// How a document type's commands are read back.
class CommandRegistry {
  public:
    // Returns null for bytes that are not a whole command.
    using Loader = std::function<std::unique_ptr<Command>(ByteReader&)>;

    void add(std::string type, Loader loader) { loaders_.emplace(std::move(type), std::move(loader)); }
    const Loader* find(const std::string& type) const {
        const auto at = loaders_.find(type);
        return at == loaders_.end() ? nullptr : &at->second;
    }

  private:
    std::unordered_map<std::string, Loader> loaders_;
};

// One thing with its own history: a map, a prototype, a mission graph.
class Document {
  public:
    Document() = default;
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
    virtual ~Document() = default;

    virtual std::string_view kind() const = 0; // "test.list"
    // The whole document, as it is saved.
    virtual Bytes write() const = 0;
    // What write() would give now, to be called later on another thread: a copy of what it needs,
    // so that an autosave does not hold up the editor. The default writes at once.
    virtual std::function<Bytes()> snapshot() const {
        return [data = write()] { return data; };
    }
    // Replaces the contents; on an error they are left as they were.
    virtual Result<void> read(ByteView data) = 0;
    virtual const CommandRegistry& commands() const = 0;

    Selection& selection() { return selection_; }
    const Selection& selection() const { return selection_; }

  private:
    Selection selection_;
};

} // namespace oe::editor
