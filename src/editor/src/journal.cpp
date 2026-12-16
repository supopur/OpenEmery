#include "oe/editor/journal.hpp"

#include <system_error>

namespace oe::editor {
namespace {

constexpr std::string_view kMagic = "OEJRNL01";

// FNV-1a: finds torn and damaged records; not a defence against anyone.
std::uint32_t checksum(ByteView data) {
    std::uint32_t h = 2166136261u;
    for (const std::uint8_t b : data) {
        h = (h ^ b) * 16777619u;
    }
    return h;
}

} // namespace

Result<Journal> read_journal(const std::filesystem::path& file) {
    const auto data = read_file(file);
    if (!data) {
        return data.error();
    }
    ByteReader in(*data);
    const auto magic = in.bytes(kMagic.size());
    if (!magic || std::string_view(reinterpret_cast<const char*>(magic->data()), magic->size()) != kMagic) {
        return make_error("not a journal");
    }
    Journal journal;
    auto kind = read_text(in);
    const auto base_size = in.u32();
    const auto base = base_size ? in.bytes(*base_size) : std::nullopt;
    const auto base_sum = in.u32();
    const auto unsaved = in.u8();
    if (!kind || !base || !base_sum || !unsaved || *base_sum != checksum(*base)) {
        return make_error("the journal's saved document is damaged");
    }
    journal.unsaved = *unsaved != 0;
    journal.kind = std::move(*kind);
    journal.base.assign(base->begin(), base->end());
    journal.valid_bytes = in.position();
    while (!in.at_end()) {
        const auto size = in.u32();
        const auto sum = in.u32();
        const auto payload = size && sum ? in.bytes(*size) : std::nullopt;
        if (!payload || *sum != checksum(*payload)) {
            break;
        }
        ByteReader record(*payload);
        const auto change = record.u8();
        const auto serial = record.u64();
        if (!change || !serial || *change < 1 || *change > 4) {
            break;
        }
        const auto command = record.bytes(record.remaining());
        journal.records.push_back(
            {static_cast<Change>(*change), *serial, Bytes(command->begin(), command->end())});
        journal.valid_bytes = in.position();
    }
    journal.torn = journal.valid_bytes != data->size();
    return journal;
}

Result<void> JournalWriter::create(const std::filesystem::path& file, std::string_view kind, ByteView base,
                                   bool unsaved) {
    close();
    ByteWriter out;
    out.bytes({reinterpret_cast<const std::uint8_t*>(kMagic.data()), kMagic.size()});
    out.text(kind);
    out.u32(static_cast<std::uint32_t>(base.size()));
    out.bytes(base);
    out.u32(checksum(base));
    out.u8(unsaved ? 1 : 0);
    if (auto r = write_file_atomic(file, out.data()); !r) {
        return r;
    }
    file_ = open_file(file, "ab");
    if (!file_) {
        return make_error("cannot append to the journal");
    }
    return {};
}

Result<void> JournalWriter::reopen(const std::filesystem::path& file, std::size_t valid_bytes) {
    close();
    std::error_code error;
    std::filesystem::resize_file(file, valid_bytes, error);
    if (!error) {
        file_ = open_file(file, "ab");
    }
    if (!file_) {
        return make_error("cannot continue the journal");
    }
    return {};
}

Result<void> JournalWriter::append(const JournalRecord& record) {
    if (!file_) {
        return make_error("there is no journal");
    }
    ByteWriter payload;
    payload.u8(static_cast<std::uint8_t>(record.change));
    payload.u64(record.serial);
    payload.bytes(record.command);
    ByteWriter out;
    out.u32(static_cast<std::uint32_t>(payload.data().size()));
    out.u32(checksum(payload.data()));
    out.bytes(payload.data());
    if (std::fwrite(out.data().data(), 1, out.data().size(), file_) != out.data().size() ||
        std::fflush(file_) != 0) {
        close(); // a half record would hide the ones after it
        return make_error("cannot write the journal: a crash would now lose changes, save soon");
    }
    return {};
}

bool JournalWriter::sync() {
    return file_ && sync_file(file_);
}

void JournalWriter::close() {
    if (file_) {
        std::fclose(file_);
        file_ = nullptr;
    }
}

} // namespace oe::editor
