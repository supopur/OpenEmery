#pragma once
// The journal of a document: the document as it was saved, followed by every change since, each
// appended as it happens. After a crash, replaying it gives the document back.
//
// Layout, little endian: "OEJRNL01"; the document kind (length, text); the document the records start
// from (length, bytes, checksum) and whether it is itself unsaved (one byte); then records: length, checksum,
// payload (change, serial, command). A record cut short by a crash fails its length or checksum and ends the
// journal there.

#include "oe/editor/command_stack.hpp"
#include "oe/editor/file_io.hpp"

#include <string>
#include <vector>

namespace oe::editor {

struct JournalRecord {
    Change change = Change::Apply;
    std::uint64_t serial = 0;
    Bytes command; // CommandStack::write_command()
};

struct Journal {
    std::string kind;
    Bytes base;           // the document the records start from
    bool unsaved = false; // the base holds changes itself: it is worth recovering without records
    std::vector<JournalRecord> records;
    std::size_t valid_bytes = 0; // up to the end of the last whole record
    bool torn = false;           // something followed it
};

Result<Journal> read_journal(const std::filesystem::path& file);

class JournalWriter {
  public:
    JournalWriter() = default;
    JournalWriter(const JournalWriter&) = delete;
    JournalWriter& operator=(const JournalWriter&) = delete;
    ~JournalWriter() { close(); }

    // Replaces the file (atomically) with a journal without records.
    Result<void> create(const std::filesystem::path& file, std::string_view kind, ByteView base,
                        bool unsaved = false);
    // Continues a journal that was read: cuts it after `valid_bytes`.
    Result<void> reopen(const std::filesystem::path& file, std::size_t valid_bytes);
    // Appends and hands to the system, so that a crash of the editor keeps it.
    Result<void> append(const JournalRecord& record);
    bool sync(); // to the disk: also survives the machine going down
    void close();

  private:
    std::FILE* file_ = nullptr;
};

} // namespace oe::editor
