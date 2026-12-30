#include "oe/crash/report.hpp"

#include "oe/core/text.hpp"
#include "record.hpp"

#include <algorithm>
#include <ctime>
#include <fstream>

namespace oe::crash {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kReportsKept = 20, kLogShown = 60;

const char* explain(Reason reason) {
    switch (reason) {
    case Reason::Memory:
        return "It used memory that isn't there";
    case Reason::Stack:
        return "A function called itself too many times";
    case Reason::Abort:
        return "It stopped itself after an internal error";
    case Reason::Exception:
        return "An error nobody handled";
    case Reason::Arithmetic:
        return "It divided by zero";
    case Reason::Instruction:
        return "It ran something that isn't code";
    case Reason::Unknown:
        break;
    }
    return "The cause isn't known";
}

std::vector<std::string> last_lines(const fs::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) {
        return {};
    }
    constexpr std::streamoff kBytes = 32 * 1024;
    const std::streamoff size = in.tellg(), from = std::max<std::streamoff>(0, size - kBytes);
    in.seekg(from);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line.substr(0, 400));
    }
    if (from > 0 && !lines.empty()) {
        lines.erase(lines.begin()); // cut in the middle
    }
    if (lines.size() > kLogShown) {
        lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(kLogShown));
    }
    return lines;
}

std::string local_time(std::int64_t seconds, const char* format) {
    const auto t = static_cast<std::time_t>(seconds);
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &t);
#else
    localtime_r(&t, &parts);
#endif
    char out[64];
    return {out, std::strftime(out, sizeof out, format, &parts)};
}

fs::path path_of(std::string_view s) {
    return std::u8string(s.begin(), s.end());
}

// The files in `folder` named `<start>...<extension>`, sorted by name.
std::vector<fs::path> files(const fs::path& folder, std::string_view start, std::string_view extension) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().u8string();
        const std::string_view s(reinterpret_cast<const char*>(name.data()), name.size());
        if (s.starts_with(start) && s.ends_with(extension)) {
            out.push_back(it->path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

// What another process wrote, cut in the middle of a character or not text at all.
std::string clean(std::string_view text) {
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        const auto c = static_cast<unsigned char>(text[at]);
        std::size_t n = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
        n = std::min(n, text.size() - at);
        if (const auto one = text.substr(at, n); c >= 0x20 && c != 0x7f && text::is_valid_utf8(one)) {
            out += one;
            at += n;
        } else {
            out += c == '\t' ? ' ' : '?';
            ++at;
        }
    }
    return out;
}

void keep_newest(const fs::path& folder, std::string_view start, std::size_t keep) {
    auto old = files(folder, start, ".txt");
    for (std::size_t i = 0; i + keep < old.size(); ++i) {
        std::error_code ec;
        fs::remove(old[i], ec);
        fs::remove(old[i].replace_extension(".dmp"), ec);
    }
}

namespace {
std::vector<std::string> log_of(const Record& r) {
    std::vector<std::string> lines;
    const std::uint32_t next = r.next_line.load();
    for (std::uint32_t i = next < kLogLines ? 0 : next - static_cast<std::uint32_t>(kLogLines); i != next; ++i) {
        lines.emplace_back(get(r.log[i % kLogLines]));
    }
    return lines.empty() ? last_lines(path_of(get(r.log_file))) : lines;
}
} // namespace

std::vector<std::string> session_log() {
    return g_record ? log_of(*g_record) : std::vector<std::string>{};
}

Result<Report> read_record(const fs::path& file) {
    Record* r = map_record(file, false);
    if (!r) {
        return make_error("not a crash record of this version");
    }
    const Private names = private_names();
    const auto text = [&](std::string_view s) { return scrub(clean(s), names); };
    Report report;
    report.folder = file.parent_path();
    report.stamp = "crash-" + local_time(r->crashed_at, "%Y-%m-%d_%H-%M-%S");
    report.when = local_time(r->crashed_at, "%Y-%m-%d %H:%M:%S");
    report.name = clean(get(r->name));
    report.version = clean(get(r->program_version));
    report.reason = explain(static_cast<Reason>(r->reason));
    report.detail = text(get(r->detail));
    report.script = text(get(r->script));
    for (const auto& fact : r->facts) {
        if (fact.key[0] && fact.value[0]) {
            report.facts.emplace_back(clean(get(fact.key)), text(get(fact.value)));
        }
    }
    const auto frames = std::min<std::size_t>(r->frame_count, kFrames);
    for (std::size_t i = 0; i < frames; ++i) {
        const auto& f = r->frames[i];
        report.frames.push_back(
            {r->addresses[i], text(get(f.module)), f.offset, clean(get(f.symbol))});
    }
    for (const auto& line : log_of(*r)) {
        report.log.push_back(text(line));
    }
    for (const auto& argument : r->restart) {
        if (!argument[0]) {
            break;
        }
        report.restart.emplace_back(get(argument));
    }
    unmap_record(r);
    // Windows: the dump written while the program could not say its time yet.
    std::error_code ec;
    fs::path dump = file;
    fs::rename(dump.replace_extension(".dmp"), report.folder / (report.stamp + ".dmp"), ec);
    return report;
}

Result<fs::path> save(const Report& report) {
    const fs::path file = report.folder / (report.stamp + ".txt");
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const std::string text = to_text(report);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) {
        return make_error("cannot write the report");
    }
    keep_newest(report.folder, "crash-", kReportsKept);
    return file;
}

std::vector<fs::path> pending(const fs::path& folder) {
    std::vector<fs::path> out;
    for (const fs::path& file : files(folder, "session-", ".bin")) {
        Record* r = map_record(file, false);
        const bool ours = r != nullptr;
        const bool alive = ours && process_alive(r->pid);
        const auto state = ours ? static_cast<State>(r->state.load()) : State::Running;
        const std::int64_t age = ours ? std::time(nullptr) - r->crashed_at : 0;
        if (r) {
            unmap_record(r);
        }
        std::error_code ec;
        if (!alive && state == State::Crashed) {
            // A crash of this moment has its watcher at work on it.
            if (age > 30) {
                out.push_back(file);
            }
        } else if (!alive) {
            fs::remove(file, ec); // an open window has read it already
        }
    }
    return out;
}

void mark_shown(const fs::path& file) {
    if (Record* r = map_record(file, false)) {
        r->state.store(static_cast<std::uint32_t>(State::Shown));
        unmap_record(r);
    }
}

} // namespace oe::crash
