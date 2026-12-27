#include "oe/vfs/pack.hpp"

#include "oe/vfs/path.hpp"

#include <zlib.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <random>
#include <system_error>

namespace oe::vfs {
namespace {

// The layout is described in docs/formats/oemod.md.
constexpr std::array<std::uint8_t, 8> kMagic{'O', 'E', 'M', 'O', 'D', 'P', 'K', 0x1A};
constexpr std::uint32_t kVersion = 1;
constexpr std::size_t kHeaderSize = 56;
constexpr std::size_t kHeaderCrcAt = kHeaderSize - 4;
constexpr std::uint64_t kMaxEntry = 512ULL * 1024 * 1024; // as DirectoryMount::read_raw
constexpr std::uint64_t kMaxDirectory = 256ULL * 1024 * 1024;
constexpr std::size_t kMaxPath = 0xFFFF;
constexpr std::size_t kMaxMetaValue = 1024 * 1024;
constexpr std::uint64_t kPageAlign = 4096;
constexpr std::uint64_t kSmallAlign = 16;
constexpr std::uint64_t kPageAlignFrom = 64 * 1024; // Store entries this large start on a page
// path length, path, codec, flags, offset, size, stored, hash
constexpr std::uint64_t kMinEntryBytes = 2 + 1 + 1 + 1 + 8 + 8 + 8 + 32;

std::string shown(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

void put(Bytes& out, std::uint64_t value, std::size_t bytes) {
    for (std::size_t i = 0; i < bytes; ++i) {
        out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
}

void put(Bytes& out, std::string_view text) { out.insert(out.end(), text.begin(), text.end()); }

std::uint32_t checksum(ByteView data) {
    return static_cast<std::uint32_t>(
        ::crc32(::crc32(0L, Z_NULL, 0), data.data(), static_cast<uInt>(data.size())));
}

// A stored name must be a relative path that normalize() leaves as it is.
bool valid_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxPath || name.find('\0') != name.npos) {
        return false;
    }
    if (name.size() >= 2 && name[1] == ':') {
        return false; // a Windows drive
    }
    return normalize(name) == name;
}

std::uint64_t align_up(std::uint64_t n, std::uint64_t alignment) {
    return (n + alignment - 1) / alignment * alignment;
}

// A read-only file: mapped, or read by position when mapping fails.
class File {
public:
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;

#ifdef _WIN32
    ~File() {
        if (map_) {
            UnmapViewOfFile(map_);
        }
        if (mapping_) {
            CloseHandle(mapping_);
        }
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
    }

    bool open(const std::filesystem::path& path) {
        handle_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER size{};
        if (handle_ == INVALID_HANDLE_VALUE || !GetFileSizeEx(handle_, &size) || size.QuadPart < 0) {
            return false;
        }
        size_ = static_cast<std::uint64_t>(size.QuadPart);
        if (size_ > 0) {
            mapping_ = CreateFileMappingW(handle_, nullptr, PAGE_READONLY, 0, 0, nullptr);
            if (mapping_) {
                map_ = static_cast<const std::uint8_t*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 0));
            }
        }
        return true;
    }

    bool read_at(std::uint64_t offset, std::uint8_t* out, std::size_t count) const {
        if (map_) {
            std::memcpy(out, map_ + offset, count);
            return true;
        }
        while (count > 0) {
            OVERLAPPED at{};
            at.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
            at.OffsetHigh = static_cast<DWORD>(offset >> 32);
            DWORD got = 0;
            const auto want = static_cast<DWORD>(std::min<std::size_t>(count, 1U << 30));
            if (!ReadFile(handle_, out, want, &got, &at) || got == 0) {
                return false;
            }
            out += got;
            offset += got;
            count -= got;
        }
        return true;
    }
#else
    ~File() {
        if (map_) {
            ::munmap(const_cast<std::uint8_t*>(map_), static_cast<std::size_t>(size_));
        }
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    bool open(const std::filesystem::path& path) {
        fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat st {};
        if (fd_ < 0 || ::fstat(fd_, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
            return false;
        }
        size_ = static_cast<std::uint64_t>(st.st_size);
        if (size_ > 0) {
            void* p = ::mmap(nullptr, static_cast<std::size_t>(size_), PROT_READ, MAP_PRIVATE, fd_, 0);
            if (p != MAP_FAILED) {
                map_ = static_cast<const std::uint8_t*>(p);
            }
        }
        return true;
    }

    bool read_at(std::uint64_t offset, std::uint8_t* out, std::size_t count) const {
        if (map_) {
            std::memcpy(out, map_ + offset, count);
            return true;
        }
        while (count > 0) {
            const auto got = ::pread(fd_, out, count, static_cast<off_t>(offset));
            if (got < 0 && errno == EINTR) {
                continue;
            }
            if (got <= 0) {
                return false;
            }
            out += got;
            offset += static_cast<std::uint64_t>(got);
            count -= static_cast<std::size_t>(got);
        }
        return true;
    }
#endif

    std::uint64_t size() const { return size_; }
    const std::uint8_t* mapped() const { return map_; }

private:
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    HANDLE mapping_ = nullptr;
#else
    int fd_ = -1;
#endif
    const std::uint8_t* map_ = nullptr;
    std::uint64_t size_ = 0;
};

struct Record {
    PackEntryInfo info;
    std::uint64_t offset = 0;
};

} // namespace

// --- Writer -----------------------------------------------------------------

struct PackWriter::Impl {
    std::filesystem::path target;
    std::filesystem::path temporary;
    std::ofstream out;
    std::map<std::string, Record, std::less<>> entries; // by folded key: directory order
    std::map<std::string, std::string, std::less<>> meta;
    std::uint64_t end = kHeaderSize;
    bool failed = false;
    bool finished = false;

    ~Impl() {
        if (!finished && !temporary.empty()) {
            out.close();
            std::error_code ec;
            std::filesystem::remove(temporary, ec);
        }
    }

    bool write(ByteView data) {
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return out.good();
    }
};

PackWriter::PackWriter(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PackWriter::PackWriter(PackWriter&&) noexcept = default;
PackWriter& PackWriter::operator=(PackWriter&&) noexcept = default;
PackWriter::~PackWriter() = default;

Result<PackWriter> PackWriter::create(const std::filesystem::path& file) {
    auto impl = std::make_unique<Impl>();
    impl->target = file;
    std::random_device random;
    std::filesystem::path temporary;
    std::error_code ec;
    for (int attempt = 0; attempt < 16; ++attempt) {
        temporary = file;
        temporary += ".tmp-" + std::to_string(random());
        if (!std::filesystem::exists(temporary, ec)) {
            break;
        }
        temporary.clear();
    }
    if (temporary.empty()) {
        return make_error("cannot find a free temporary name beside " + shown(file));
    }
    impl->out.open(temporary, std::ios::binary | std::ios::trunc);
    if (!impl->out) {
        return make_error("cannot create " + shown(temporary));
    }
    impl->temporary = std::move(temporary);
    const Bytes placeholder(kHeaderSize, 0);
    if (!impl->write(placeholder)) {
        return make_error("cannot write " + shown(impl->temporary));
    }
    return PackWriter(std::move(impl));
}

Result<void> PackWriter::add(std::string_view path, ByteView data, PackCodec codec, const ContentHash& hash) {
    if (!impl_ || impl_->finished || impl_->failed) {
        return make_error("the pack writer is closed or has failed");
    }
    // normalize() would silently resolve these; a pack refuses them.
    bool bad = path.empty() || path.front() == '/' || path.front() == '\\';
    for (std::size_t start = 0; !bad && start <= path.size();) {
        const auto slash = path.find_first_of("/\\", start);
        const auto end = slash == path.npos ? path.size() : slash;
        bad = path.substr(start, end - start) == "..";
        start = end + 1;
    }
    Record record;
    record.info.path = bad ? std::string() : normalize(path);
    if (!valid_name(record.info.path)) {
        return make_error("not a relative file path: " + std::string(path));
    }
    const std::string key = fold_case(record.info.path);
    if (const auto it = impl_->entries.find(key); it != impl_->entries.end()) {
        return make_error("duplicate path in the pack: " + it->second.info.path + " and " + record.info.path);
    }
    if (data.size() > kMaxEntry) {
        return make_error("file too large for a pack: " + record.info.path);
    }

    ByteView payload = data;
    Bytes packed;
    record.info.codec = PackCodec::Store;
    if (codec == PackCodec::Deflate && !data.empty()) {
        uLongf length = compressBound(static_cast<uLong>(data.size()));
        packed.resize(length);
        if (compress2(packed.data(), &length, data.data(), static_cast<uLong>(data.size()),
                      Z_DEFAULT_COMPRESSION) != Z_OK) {
            return make_error("cannot compress " + record.info.path);
        }
        if (length < data.size()) {
            payload = ByteView(packed.data(), length);
            record.info.codec = PackCodec::Deflate;
        }
    }
    record.info.size = data.size();
    record.info.stored = payload.size();
    record.info.hash = hash;

    const bool page = record.info.codec == PackCodec::Store && payload.size() >= kPageAlignFrom;
    record.offset = align_up(impl_->end, page ? kPageAlign : kSmallAlign);
    const Bytes padding(static_cast<std::size_t>(record.offset - impl_->end), 0);
    if (!impl_->write(padding) || !impl_->write(payload)) {
        impl_->failed = true;
        return make_error("cannot write " + shown(impl_->temporary));
    }
    impl_->end = record.offset + payload.size();
    impl_->entries.emplace(key, std::move(record));
    return {};
}

void PackWriter::set_meta(std::string key, std::string value) {
    if (impl_) {
        impl_->meta.insert_or_assign(std::move(key), std::move(value));
    }
}

Result<void> PackWriter::finish() {
    if (!impl_ || impl_->finished || impl_->failed) {
        return make_error("the pack writer is closed or has failed");
    }
    Bytes directory;
    put(directory, impl_->meta.size(), 4);
    for (const auto& [key, value] : impl_->meta) {
        if (key.size() > kMaxPath || value.size() > kMaxMetaValue) {
            return make_error("pack meta entry too long: " + key.substr(0, 64));
        }
        put(directory, key.size(), 2);
        put(directory, key);
        put(directory, value.size(), 4);
        put(directory, value);
    }
    for (const auto& [key, record] : impl_->entries) {
        put(directory, record.info.path.size(), 2);
        put(directory, record.info.path);
        put(directory, static_cast<std::uint8_t>(record.info.codec), 1);
        put(directory, 0, 1); // flags
        put(directory, record.offset, 8);
        put(directory, record.info.size, 8);
        put(directory, record.info.stored, 8);
        directory.insert(directory.end(), record.info.hash.begin(), record.info.hash.end());
    }
    if (directory.size() > kMaxDirectory || impl_->entries.size() > 0xFFFFFFFFULL) {
        return make_error("too many files for one pack");
    }

    Bytes header(kMagic.begin(), kMagic.end());
    put(header, kVersion, 4);
    put(header, 0, 4); // flags
    put(header, impl_->end, 8);
    put(header, directory.size(), 8);
    put(header, impl_->end + directory.size(), 8);
    put(header, impl_->entries.size(), 4);
    put(header, checksum(directory), 4);
    put(header, 0, 4); // reserved
    put(header, checksum(header), 4);

    impl_->failed = true; // until the rename succeeds
    if (!impl_->write(directory)) {
        return make_error("cannot write " + shown(impl_->temporary));
    }
    impl_->out.seekp(0);
    if (!impl_->write(header)) {
        return make_error("cannot write " + shown(impl_->temporary));
    }
    impl_->out.close();
    if (!impl_->out) {
        return make_error("cannot write " + shown(impl_->temporary));
    }
    std::error_code ec;
    std::filesystem::rename(impl_->temporary, impl_->target, ec);
    if (ec) {
        return make_error("cannot replace " + shown(impl_->target) + ": " + ec.message());
    }
    impl_->failed = false;
    impl_->finished = true;
    return {};
}

// --- Mount ------------------------------------------------------------------

struct PackMount::Impl {
    struct Entry {
        std::string key;
        PackEntryInfo info;
        std::uint64_t offset = 0;
    };

    std::shared_ptr<File> file = std::make_shared<File>(); // shared views keep it mapped
    std::string name;
    std::vector<Entry> entries; // sorted by key
    std::map<std::string, std::string, std::less<>> meta;

    const Entry* lookup(std::string_view key) const {
        const auto it = std::lower_bound(entries.begin(), entries.end(), key,
                                         [](const Entry& e, std::string_view k) { return e.key < k; });
        return it != entries.end() && it->key == key ? &*it : nullptr;
    }

    // Everything read here comes from the file and is checked.
    Result<void> parse() {
        const Error damaged = make_error("damaged pack: bad directory");
        std::array<std::uint8_t, kHeaderSize> header{};
        if (file->size() < kHeaderSize || !file->read_at(0, header.data(), header.size()) ||
            !std::equal(kMagic.begin(), kMagic.end(), header.begin())) {
            return make_error("not an .oemod pack, or cut short");
        }
        ByteReader h(header);
        h.skip(kMagic.size());
        const std::uint32_t version = *h.u32();
        const std::uint32_t flags = *h.u32();
        const std::uint64_t directory_at = *h.u64();
        const std::uint64_t directory_size = *h.u64();
        const std::uint64_t file_size = *h.u64();
        const std::uint32_t count = *h.u32();
        const std::uint32_t directory_crc = *h.u32();
        h.skip(4);
        if (*h.u32() != checksum(ByteView(header).first(kHeaderCrcAt))) {
            return make_error("damaged pack: bad header checksum");
        }
        if (version != kVersion || flags != 0) {
            return make_error("pack version " + std::to_string(version) +
                              " is not supported; bake the mod again");
        }
        if (file_size != file->size()) {
            return make_error("damaged pack: it is truncated or has extra bytes");
        }
        if (directory_at < kHeaderSize || directory_at > file_size ||
            directory_size != file_size - directory_at || directory_size > kMaxDirectory) {
            return damaged;
        }
        Bytes copy;
        ByteView directory;
        if (file->mapped()) {
            directory = ByteView(file->mapped() + directory_at, static_cast<std::size_t>(directory_size));
        } else {
            copy.resize(static_cast<std::size_t>(directory_size));
            if (!file->read_at(directory_at, copy.data(), copy.size())) {
                return make_error("cannot read the pack directory");
            }
            directory = copy;
        }
        if (checksum(directory) != directory_crc) {
            return make_error("damaged pack: bad directory checksum");
        }

        ByteReader r(directory);
        const auto text = [&r](std::optional<std::uint32_t> length) -> std::optional<std::string> {
            if (!length) {
                return std::nullopt;
            }
            const auto bytes = r.bytes(*length);
            if (!bytes) {
                return std::nullopt;
            }
            return std::string(bytes->begin(), bytes->end());
        };
        const auto meta_count = r.u32();
        if (!meta_count) {
            return damaged;
        }
        for (std::uint32_t i = 0; i < *meta_count; ++i) {
            const auto key_length = r.u16();
            auto key = text(key_length ? std::optional<std::uint32_t>(*key_length) : std::nullopt);
            if (!key) {
                return damaged;
            }
            const auto value_length = r.u32();
            if (!value_length || *value_length > kMaxMetaValue) {
                return damaged;
            }
            auto value = text(value_length);
            if (!value || !meta.emplace(std::move(*key), std::move(*value)).second) {
                return damaged;
            }
        }
        if (count > r.remaining() / kMinEntryBytes) {
            return damaged;
        }
        entries.reserve(count);
        std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges; // offset, end
        ranges.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto length = r.u16();
            auto path = text(length ? std::optional<std::uint32_t>(*length) : std::nullopt);
            const auto codec = r.u8();
            const auto entry_flags = r.u8();
            const auto offset = r.u64();
            const auto size = r.u64();
            const auto stored = r.u64();
            const auto hash = r.bytes(sizeof(ContentHash));
            if (!path || !codec || !entry_flags || !offset || !size || !stored || !hash) {
                return damaged;
            }
            if (!valid_name(*path)) {
                return make_error("damaged pack: bad file name");
            }
            if (*codec > static_cast<std::uint8_t>(PackCodec::Deflate) || *entry_flags != 0 ||
                *size > kMaxEntry || *stored > kMaxEntry || *offset < kHeaderSize || *offset > directory_at ||
                *stored > directory_at - *offset) {
                return make_error("damaged pack: bad entry " + *path);
            }
            const auto kind = static_cast<PackCodec>(*codec);
            // Deflate cannot expand more than about 1032 times.
            if (kind == PackCodec::Store ? *size != *stored
                                         : *stored == 0 || *size == 0 || *size / 1040 > *stored) {
                return make_error("damaged pack: bad entry " + *path);
            }
            Entry entry;
            entry.key = fold_case(*path);
            if (!entries.empty() && !(entries.back().key < entry.key)) {
                return make_error("damaged pack: files out of order or twice");
            }
            entry.info.path = std::move(*path);
            entry.info.size = *size;
            entry.info.stored = *stored;
            entry.info.codec = kind;
            std::copy(hash->begin(), hash->end(), entry.info.hash.begin());
            entry.offset = *offset;
            if (*stored > 0) {
                ranges.emplace_back(*offset, *offset + *stored);
            }
            entries.push_back(std::move(entry));
        }
        if (!r.at_end()) {
            return damaged;
        }
        std::sort(ranges.begin(), ranges.end());
        for (std::size_t i = 1; i < ranges.size(); ++i) {
            if (ranges[i].first < ranges[i - 1].second) {
                return make_error("damaged pack: files overlap");
            }
        }
        return {};
    }
};

PackMount::PackMount(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PackMount::~PackMount() = default;

Result<std::unique_ptr<PackMount>> PackMount::open(const std::filesystem::path& file) {
    auto impl = std::make_unique<Impl>();
    if (!impl->file->open(file)) {
        return make_error("cannot open " + shown(file));
    }
    if (auto parsed = impl->parse(); !parsed) {
        return make_error(shown(file) + ": " + parsed.error().message);
    }
    impl->name = shown(file.stem());
    return std::unique_ptr<PackMount>(new PackMount(std::move(impl)));
}

const std::string* PackMount::find(std::string_view key) const {
    const auto* entry = impl_->lookup(key);
    return entry ? &entry->info.path : nullptr;
}

Result<Bytes> PackMount::read_raw(std::string_view key) const {
    return read_limited(key, static_cast<std::size_t>(kMaxEntry));
}

Result<Bytes> PackMount::read_limited(std::string_view key, std::size_t max_bytes) const {
    const auto* entry = impl_->lookup(key);
    if (!entry) {
        return make_error("not found: " + std::string(key));
    }
    if (entry->info.size > max_bytes) {
        return make_error("file exceeds read limit");
    }
    Bytes data(static_cast<std::size_t>(entry->info.size));
    if (entry->info.codec == PackCodec::Store) {
        if (!data.empty() && !impl_->file->read_at(entry->offset, data.data(), data.size())) {
            return make_error("cannot read " + entry->info.path);
        }
        return data;
    }
    const auto stored = static_cast<std::size_t>(entry->info.stored);
    Bytes copy;
    const std::uint8_t* source = nullptr;
    if (impl_->file->mapped()) {
        source = impl_->file->mapped() + entry->offset;
    } else {
        copy.resize(stored);
        if (!impl_->file->read_at(entry->offset, copy.data(), copy.size())) {
            return make_error("cannot read " + entry->info.path);
        }
        source = copy.data();
    }
    uLongf length = static_cast<uLongf>(data.size());
    if (uncompress(data.data(), &length, source, static_cast<uLong>(stored)) != Z_OK ||
        length != data.size()) {
        return make_error("damaged pack: cannot unpack " + entry->info.path);
    }
    return data;
}

void PackMount::for_each(const std::function<void(const std::string&)>& fn) const {
    for (const auto& entry : impl_->entries) {
        fn(entry.info.path);
    }
}

std::string PackMount::folder_name() const { return impl_->name; }

std::optional<ByteView> PackMount::view(std::string_view key) const {
    const auto* entry = impl_->lookup(key);
    if (!entry || entry->info.codec != PackCodec::Store || !impl_->file->mapped()) {
        return std::nullopt;
    }
    return ByteView(impl_->file->mapped() + entry->offset, static_cast<std::size_t>(entry->info.size));
}

std::optional<FileView> PackMount::share(std::string_view key) const {
    const auto bytes = view(key);
    return bytes ? std::optional(FileView{*bytes, impl_->file}) : std::nullopt;
}

const PackEntryInfo* PackMount::info(std::string_view key) const {
    const auto* entry = impl_->lookup(key);
    return entry ? &entry->info : nullptr;
}

const std::map<std::string, std::string, std::less<>>& PackMount::meta() const { return impl_->meta; }

Result<std::unique_ptr<Mount>> open_mount(const std::filesystem::path& folder_or_pack) {
    std::error_code ec;
    if (std::filesystem::is_directory(folder_or_pack, ec)) {
        auto folder = DirectoryMount::open(folder_or_pack);
        if (!folder) {
            return folder.error();
        }
        return std::unique_ptr<Mount>(std::move(folder).value());
    }
    if (fold_case(shown(folder_or_pack.extension())) == ".oemod") {
        auto pack = PackMount::open(folder_or_pack);
        if (!pack) {
            return pack.error();
        }
        return std::unique_ptr<Mount>(std::move(pack).value());
    }
    return make_error("not a folder or an .oemod file: " + shown(folder_or_pack));
}

} // namespace oe::vfs
