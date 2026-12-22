#include "oe/editor/open_document.hpp"

#include <algorithm>
#include <chrono>
#include <system_error>

namespace oe::editor {
namespace {

constexpr const char* kJournal = "journal.bin";
constexpr const char* kAutosave = "autosave.bin";

std::string name_of(const std::filesystem::path& file) {
    const auto name = file.filename().u8string();
    return std::string(name.begin(), name.end());
}

} // namespace

namespace {

class FileStore final : public DocumentStore {
  public:
    explicit FileStore(std::filesystem::path file) : file_(std::move(file)) {}
    bool exists() override {
        std::error_code error;
        return std::filesystem::exists(file_, error);
    }
    Result<Bytes> load() override { return read_file(file_); }
    Result<void> save(ByteView data) override { return write_file_atomic(file_, data); }

  private:
    std::filesystem::path file_;
};

std::filesystem::path state_of(const std::filesystem::path& file, const OpenDocument::Options& options) {
    return options.state_folder.empty() ? file.parent_path() / ".oe-editor" : options.state_folder;
}

std::filesystem::path name_in_state(const std::filesystem::path& file, const OpenDocument::Options& options) {
    return options.state_name.empty() ? file.filename() : options.state_name;
}

} // namespace

Result<void> OpenDocument::prepare(const std::filesystem::path& file, Options options) {
    file_ = std::filesystem::absolute(file);
    options_ = std::move(options);
    if (!options_.store) {
        options_.store = std::make_shared<FileStore>(file_);
    }
    recovery_ = state_of(file_, options_) / "recovery" / name_in_state(file_, options_);
    std::error_code error;
    std::filesystem::create_directories(recovery_, error);
    if (error) {
        return make_error("cannot create " + name_of(recovery_) + ": " + error.message());
    }
    if (!lock_.try_lock(recovery("lock"))) {
        return make_error(name_of(file) + " is open in another editor");
    }
    return {};
}

void OpenDocument::listen() {
    OpenDocument* self = this; // the history dies before its owner
    history_->set_listener([self](Change change, std::uint64_t serial, const Bytes& command) {
        self->changed_since_autosave_ = true;
        self->report(self->journal_.append({change, serial, command}));
    });
}

Result<std::unique_ptr<OpenDocument>> OpenDocument::adopt(std::unique_ptr<Document>& document,
                                                          std::unique_ptr<CommandStack>& history,
                                                          const std::filesystem::path& file,
                                                          Options options) {
    std::unique_ptr<OpenDocument> d(new OpenDocument);
    if (auto r = d->prepare(file, std::move(options)); !r) {
        return r.error();
    }
    Bytes data = document->write();
    if (auto r = d->options_.store->save(data); !r) {
        return r.error();
    }
    std::error_code ignored;
    std::filesystem::rename(d->recovery(kJournal), d->recovery("journal.discarded"), ignored);
    d->document_ = std::move(document);
    d->history_ = std::move(history);
    d->base_ = std::move(data);
    d->history_->mark_saved();
    d->start_journal();
    d->listen();
    return d;
}

Result<std::unique_ptr<OpenDocument>> OpenDocument::open(std::unique_ptr<Document> document,
                                                         const std::filesystem::path& file, Options options) {
    std::unique_ptr<OpenDocument> d(new OpenDocument);
    d->document_ = std::move(document);
    if (auto r = d->prepare(file, std::move(options)); !r) {
        return r.error();
    }
    const std::filesystem::path state = state_of(d->file_, d->options_);
    const std::filesystem::path name = name_in_state(d->file_, d->options_);
    std::error_code error;
    if (d->options_.store->exists()) {
        auto data = d->options_.store->load();
        if (!data) {
            return data.error();
        }
        if (auto r = d->document_->read(*data); !r) {
            return make_error(name_of(file) + ": " + r.error().message);
        }
        d->base_ = std::move(*data);
    } else {
        d->base_ = d->document_->write();
    }
    CommandStack::Options history;
    history.memory_cap = d->options_.memory_cap;
    history.spill_file = state / "undo" / name;
    history.spill_file += ".steps";
    d->history_ = std::make_unique<CommandStack>(*d->document_, std::move(history));

    bool usable_journal = false;
    if (std::filesystem::exists(d->recovery(kJournal), error)) {
        auto journal = read_journal(d->recovery(kJournal));
        if (journal && journal->kind == d->document_->kind()) {
            usable_journal = !journal->torn || !journal->records.empty() || journal->unsaved;
            if (!journal->records.empty() || journal->unsaved) {
                d->pending_ = std::move(*journal);
            }
        } else {
            std::filesystem::rename(d->recovery(kJournal), d->recovery("journal.broken"), error);
            d->problems_.push_back("an unreadable journal was kept as journal.broken");
        }
    }
    // A missing header or a torn first record can leave the autosave as the only copy.
    // A clean empty journal, on the other hand, supersedes any snapshot left behind by save().
    if (!usable_journal && std::filesystem::exists(d->recovery(kAutosave), error)) {
        d->autosave_pending_ = true;
    }
    if (!d->recovery_available()) {
        d->start_journal();
    }
    d->listen();
    return d;
}

OpenDocument::~OpenDocument() {
    finish_autosave();
    if (history_ && !recovery_available() && !history_->dirty()) {
        discard_changes();
    }
    history_.reset();
}

void OpenDocument::report(const Result<void>& result) {
    // A journal that stopped working says so once, not at every change.
    if (!result && (problems_.empty() || problems_.back() != result.error().message)) {
        problems_.push_back(result.error().message);
    }
}

void OpenDocument::finish_autosave() {
    if (autosaving_.valid()) {
        report(autosaving_.get());
    }
}

void OpenDocument::start_journal() {
    finish_autosave(); // or it could put its file back
    report(journal_.create(recovery(kJournal), document_->kind(), base_));
    std::error_code ignored;
    std::filesystem::remove(recovery(kAutosave), ignored);
    changed_since_autosave_ = false;
}

std::size_t OpenDocument::recovery_changes() const {
    if (!pending_)
        return 0;
    return static_cast<std::size_t>(std::count_if(pending_->records.begin(), pending_->records.end(),
                                                  [](const auto& r) { return r.change != Change::Merge; }));
}

std::string OpenDocument::recover() {
    if (autosave_pending_) {
        const auto snapshot = read_file(recovery(kAutosave));
        if (!snapshot) {
            return "cannot open the autosave: " + snapshot.error().message;
        }
        // The autosave does not say what it was made on: the file may be newer (a git pull).
        std::string note = "recovered the last autosave without undo history";
        if (options_.store->exists() && *snapshot != base_) {
            if (auto r = write_file_atomic(recovery("file-before-recovery"), base_); !r) {
                return "cannot keep a copy of the file, nothing was recovered: " + r.error().message;
            }
            note += "; a copy of the file is kept as file-before-recovery";
        }
        if (auto r = document_->read(*snapshot); !r) {
            return "cannot recover the autosave: " + r.error().message;
        }
        autosave_pending_ = false;
        history_->mark_unsaved();
        // A second crash must recover this state even before the next edit.
        report(journal_.create(recovery(kJournal), document_->kind(), *snapshot, true));
        return note;
    }
    if (!pending_) {
        return "nothing to recover";
    }
    const std::size_t changes = recovery_changes();
    const Journal journal = std::move(*pending_);
    pending_.reset();
    std::string note;
    std::error_code ignored;
    if (journal.base != base_) {
        // The file was changed by something else (a git pull). The changes belong on what they
        // were made on; keep what is there now.
        report(write_file_atomic(recovery("file-before-recovery"), base_));
        if (!document_->read(journal.base)) {
            pending_ = journal;
            return "the journal's saved document cannot be read; nothing was changed";
        }
        history_->mark_unsaved();
        note = "the file had changed since; a copy of it is kept as file-before-recovery. ";
    }
    std::size_t done = 0;
    for (const auto& record : journal.records) {
        auto command = CommandStack::read_command(record.command, document_->commands());
        if (!command) {
            break;
        }
        history_->replay(record.change, record.serial, std::move(command));
        ++done;
    }
    if (done == journal.records.size()) {
        report(journal_.reopen(recovery(kJournal), journal.valid_bytes));
        note += "recovered the unsaved changes (" + std::to_string(changes) + ")";
        if (journal.torn) {
            note += "; the last one was being written and is lost";
        }
        return note;
    }
    // Some change cannot be read (a newer or older editor): the autosave has the whole document.
    std::filesystem::copy_file(recovery(kJournal), recovery("journal.broken"),
                               std::filesystem::copy_options::overwrite_existing, ignored);
    const auto autosave = read_file(recovery(kAutosave));
    if (autosave && document_->read(*autosave)) {
        history_->clear(); // its steps do not lead there
        history_->mark_unsaved();
        note += "the journal could not be replayed; recovered the last autosave";
    } else {
        note += done == 0 ? "nothing could be recovered" : "only the first changes could be recovered";
    }
    note += "; the old journal is kept as journal.broken";
    // A new journal from here, so that nothing appended later hides behind what cannot be read.
    report(journal_.create(recovery(kJournal), document_->kind(), document_->write(), true));
    return note;
}

void OpenDocument::discard_recovery() {
    if (!recovery_available()) {
        return;
    }
    autosave_pending_ = false;
    pending_.reset();
    std::error_code ignored;
    std::filesystem::rename(recovery(kJournal), recovery("journal.discarded"), ignored);
    start_journal();
}

Result<void> OpenDocument::save() {
    if (recovery_available()) {
        return make_error("recover or discard the unsaved changes first");
    }
    Bytes data = document_->write();
    if (auto r = options_.store->save(data); !r) {
        return r;
    }
    base_ = std::move(data);
    history_->mark_saved();
    start_journal();
    return {};
}

void OpenDocument::discard_changes() {
    finish_autosave();
    journal_.close();
    pending_.reset();
    autosave_pending_ = false;
    std::error_code ignored;
    std::filesystem::remove(recovery(kJournal), ignored);
    std::filesystem::remove(recovery(kAutosave), ignored);
}

void OpenDocument::tick(double now) {
    if (autosaving_.valid() && autosaving_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        finish_autosave();
    }
    if (recovery_available() || history().in_transaction() || !changed_since_autosave_ || autosaving_.valid() ||
        now - last_autosave_ < options_.autosave_seconds) {
        return;
    }
    last_autosave_ = now;
    changed_since_autosave_ = false;
    journal_.sync();
    autosaving_ = std::async(std::launch::async, [make = document_->snapshot(), file = recovery(kAutosave)] {
        return write_file_atomic(file, make());
    });
}

std::vector<std::string> OpenDocument::take_problems() {
    if (auto p = history_->take_problem(); !p.empty()) {
        problems_.push_back(std::move(p));
    }
    return std::exchange(problems_, {});
}

} // namespace oe::editor
