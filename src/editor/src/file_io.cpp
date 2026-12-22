#include "oe/editor/file_io.hpp"

#include <algorithm>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace oe::editor {

std::FILE* open_file(const std::filesystem::path& file, const char* mode) {
#ifdef _WIN32
    const std::wstring wide(mode, mode + std::char_traits<char>::length(mode));
    return _wfsopen(file.c_str(), wide.c_str(), _SH_DENYNO);
#else
    return std::fopen(file.c_str(), mode);
#endif
}

bool sync_file(std::FILE* file) {
    if (std::fflush(file) != 0) {
        return false;
    }
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return ::fsync(fileno(file)) == 0;
#endif
}

Result<Bytes> read_file(const std::filesystem::path& file, std::size_t limit) {
    const auto utf8 = file.filename().u8string();
    const std::string name(utf8.begin(), utf8.end());
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error || size > limit) {
        return make_error("cannot read " + name);
    }
    std::FILE* in = open_file(file, "rb");
    if (!in) {
        return make_error("cannot open " + name);
    }
    Bytes data(static_cast<std::size_t>(size));
    const std::size_t got = data.empty() ? 0 : std::fread(data.data(), 1, data.size(), in);
    std::fclose(in);
    if (got != data.size()) {
        return make_error("cannot read " + name);
    }
    return data;
}

Result<bool> write_keeping_newer(const std::filesystem::path& file, const std::optional<Bytes>& base,
                                 ByteView data) {
    bool kept = false;
    std::error_code error;
    if (std::filesystem::exists(file, error)) {
        const auto there = read_file(file);
        if (!there) {
            return there.error();
        }
        if ((!base || *there != *base) && !std::ranges::equal(*there, data)) {
            std::filesystem::path copy = file;
            copy += ".bak";
            if (auto r = write_file_atomic(copy, *there); !r) {
                return r.error();
            }
            kept = true;
        }
    }
    if (auto r = write_file_atomic(file, data); !r) {
        return r.error();
    }
    return kept;
}

Result<void> write_file_atomic(const std::filesystem::path& file, ByteView data) {
    const auto utf8 = file.filename().u8string();
    const std::string name(utf8.begin(), utf8.end());
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    std::FILE* out = open_file(temporary, "wb");
    if (!out) {
        return make_error("cannot create a temporary file for " + name);
    }
    bool ok = data.empty() || std::fwrite(data.data(), 1, data.size(), out) == data.size();
    ok = sync_file(out) && ok;
    ok = std::fclose(out) == 0 && ok;
    std::error_code error;
    if (ok) {
        std::filesystem::rename(temporary, file, error);
    }
    if (!ok || error) {
        std::filesystem::remove(temporary, error);
        return make_error("cannot write " + name);
    }
    return {};
}

bool FileLock::try_lock(const std::filesystem::path& file) {
    unlock();
#ifdef _WIN32
    // No sharing: a second open fails while this one is.
    if (_wsopen_s(&fd_, file.c_str(), _O_RDWR | _O_CREAT, _SH_DENYRW, _S_IREAD | _S_IWRITE) != 0) {
        fd_ = -1;
    }
#else
    fd_ = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd_ >= 0 && ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd_);
        fd_ = -1;
    }
#endif
    return fd_ >= 0;
}

void FileLock::unlock() {
    if (fd_ >= 0) {
#ifdef _WIN32
        _close(fd_);
#else
        ::close(fd_);
#endif
        fd_ = -1;
    }
}

} // namespace oe::editor
