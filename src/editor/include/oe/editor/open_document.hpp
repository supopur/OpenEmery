#pragma once
// A document open in the editor: its file, its history, the journal and autosave that bring it back
// after a crash, and the lock that keeps a second editor off it.
//
// In the .oe-editor folder of the mod project (Project), or else beside the file:
//   recovery/<name>/  journal.bin, autosave.bin, lock
//   undo/<name>.steps undo steps moved out of memory
// <name> is the file's path in the project, or its file name.
// Recovery data stays unless the changes are saved or given up: an editor that is killed, or closed
// without an answer, offers them again.

#include "oe/editor/command_stack.hpp"
#include "oe/editor/journal.hpp"

#include <future>
#include <memory>

namespace oe::editor {

// Where a document's saved form is, if not the one file it is opened as (a map is a folder).
class DocumentStore {
  public:
    virtual ~DocumentStore() = default;
    virtual bool exists() = 0;
    virtual Result<Bytes> load() = 0;
    virtual Result<void> save(ByteView data) = 0;
};

class OpenDocument {
  public:
    struct Options {
        std::size_t memory_cap = std::size_t{1} << 30; // of the undo history
        double autosave_seconds = 30;
        std::filesystem::path state_folder;   // empty: .oe-editor beside the file
        std::filesystem::path state_name;     // relative; empty: the file's name
        std::shared_ptr<DocumentStore> store; // empty: `file` itself
    };

    // Reads `file` into `document`; a file that is not there is a new document. Fails if another
    // editor has it open or the file cannot be read: it is then left alone.
    static Result<std::unique_ptr<OpenDocument>> open(std::unique_ptr<Document> document,
                                                      const std::filesystem::path& file, Options options);
    // Takes over a document that is being edited, with its history, after saving it to `file`
    // (which must not be open elsewhere). What an earlier run left to recover there is set aside.
    // On an error the two are given back.
    static Result<std::unique_ptr<OpenDocument>> adopt(std::unique_ptr<Document>& document,
                                                       std::unique_ptr<CommandStack>& history,
                                                       const std::filesystem::path& file, Options options);
    OpenDocument(const OpenDocument&) = delete;
    OpenDocument& operator=(const OpenDocument&) = delete;
    ~OpenDocument(); // removes the recovery data only if there is nothing unsaved

    Document& document() { return *document_; }
    CommandStack& history() { return *history_; }
    const std::filesystem::path& file() const { return file_; }
    bool dirty() const { return history_->dirty(); }

    // Changes of an earlier run that were never saved nor given up. Until recover() or
    // discard_recovery(), do not edit: the document is the file's.
    bool recovery_available() const { return pending_.has_value() || autosave_pending_; }
    bool recovery_is_autosave() const { return autosave_pending_; }
    /// Changes waiting in the journal; the steps of one merged edit (a drag) count once.
    std::size_t recovery_changes() const;
    // Replays them. The text says what came back, and what did not.
    std::string recover();
    void discard_recovery(); // a discarded journal is kept as journal.discarded

    Result<void> save();
    void discard_changes(); // "don't save": the recovery data goes, the file stays as it is
    // Call now and then, with a clock in seconds: writes autosave.bin when there is something new.
    void tick(double now);
    // What went wrong with the journal or the history since the last call.
    std::vector<std::string> take_problems();

  private:
    OpenDocument() = default;
    std::filesystem::path recovery(const char* name) const { return recovery_ / name; }
    void start_journal();
    Result<void> prepare(const std::filesystem::path& file, Options options); // folders and the lock
    void listen();
    void finish_autosave(); // waits for the one being written
    void report(const Result<void>& result);

    std::unique_ptr<Document> document_;
    std::unique_ptr<CommandStack> history_;
    std::filesystem::path file_, recovery_;
    Options options_;
    FileLock lock_;
    JournalWriter journal_;
    Bytes base_; // the file's content as read or last saved
    std::optional<Journal> pending_;
    bool autosave_pending_ = false; // snapshot only, no usable journal
    std::vector<std::string> problems_;
    bool changed_since_autosave_ = false;
    std::future<Result<void>> autosaving_;
    double last_autosave_ = 0;
};

} // namespace oe::editor
