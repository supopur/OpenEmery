#include "oe/server/profile.hpp"

#include "oe/codec/native/toml.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <optional>
#include <system_error>
#include <utility>

namespace oe::server {
namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

fs::path from_utf8(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

// The whole file; nullopt if it cannot be read. One byte past the limit shows it is too large.
std::optional<std::string> read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string out;
    char block[65536];
    while (out.size() <= kMaxProfileFileBytes && (in.read(block, sizeof block), in.gcount() > 0)) {
        out.append(block, static_cast<std::size_t>(in.gcount()));
    }
    if (in.bad()) {
        return std::nullopt;
    }
    return out;
}

// Written beside the file and renamed over it, so a crash leaves the old or the new one.
bool write_file(const fs::path& path, const std::string& text) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    fs::path temporary = path;
    temporary += ".new";
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (!out) {
        return false;
    }
    fs::rename(temporary, path, error);
    return !error;
}

std::optional<sim::DataValue> value_of(const codec::native::Value& v) {
    if (const auto* b = std::get_if<bool>(&v.data)) {
        return sim::data_bool(*b);
    }
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
        if (*i < std::numeric_limits<std::int32_t>::min() || *i > std::numeric_limits<std::int32_t>::max()) {
            return std::nullopt;
        }
        return sim::data_int(static_cast<std::int32_t>(*i));
    }
    if (const auto* f = std::get_if<double>(&v.data)) {
        if (!std::isfinite(*f) || std::abs(*f) > static_cast<double>(std::numeric_limits<float>::max())) {
            return std::nullopt;
        }
        return sim::data_float(static_cast<float>(*f));
    }
    if (const auto* s = std::get_if<std::string>(&v.data)) {
        return sim::data_string(*s);
    }
    return std::nullopt;
}

std::string text_of(const sim::Simulation& sim, std::size_t mod) {
    codec::native::Table values;
    for (const auto& [key, value] : sim.profile_values(mod)) {
        using codec::native::Value;
        switch (value.type) {
        case sim::DataType::Int:
            values.entries.emplace_back(key, Value(static_cast<std::int64_t>(value.integer)));
            break;
        case sim::DataType::Bool:
            values.entries.emplace_back(key, Value(value.integer != 0));
            break;
        case sim::DataType::Float:
            values.entries.emplace_back(key, Value(static_cast<double>(value.number)));
            break;
        case sim::DataType::String:
            values.entries.emplace_back(key, Value(value.text));
            break;
        default:
            break;
        }
    }
    codec::native::Table root;
    root.set("values", codec::native::Value(std::move(values)));
    return codec::native::write_toml(root);
}

} // namespace

void ProfileStore::load(const fs::path& config_dir, sim::Simulation& sim, const ConfigLog& log) {
    if (config_dir.empty()) {
        return;
    }
    dir_ = config_dir / "profile";
    std::error_code error;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir_, error), end; !error && it != end; it.increment(error)) {
        if (it->path().extension() == ".toml") {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end()); // the same order every time
    for (const fs::path& path : files) {
        const std::string mod = sim::profile_mod_id(utf8(path.stem()));
        const auto set_aside = [&](const std::string& why) {
            fs::path aside = path;
            aside += ".broken";
            std::error_code failed;
            fs::rename(path, aside, failed);
            if (failed) {
                blocked_.insert(mod);
                log("warning: " + utf8(path) + " is broken (" + why + ") and could not be moved; it is left alone");
            } else {
                log("warning: " + utf8(path) + " is broken (" + why + "), moved to " + utf8(aside));
            }
        };
        const auto text = read_file(path);
        if (!text) {
            blocked_.insert(mod);
            log("warning: " + utf8(path) + " cannot be read; it is left alone");
            continue;
        }
        if (text->size() > kMaxProfileFileBytes) {
            set_aside("larger than 4 MiB");
            continue;
        }
        const auto root = codec::native::parse_toml(*text);
        if (!root) {
            set_aside(root.error().message);
            continue;
        }
        const codec::native::Value* found = root->find("values");
        const auto* values = found ? std::get_if<codec::native::Table>(&found->data) : nullptr;
        if (!values) {
            set_aside("no [values]");
            continue;
        }
        std::size_t dropped = 0;
        for (const auto& [key, value] : values->entries) {
            auto read = value_of(value);
            if (read) {
                sim.execute(sim::cmd::SetProfileData{mod, key, std::move(*read)});
            }
            if (!read || !sim.world().data().has(sim.profile_owner(mod), key)) {
                ++dropped;
            }
        }
        if (dropped > 0) {
            log("warning: " + utf8(path) + ": " + std::to_string(dropped) + " values do not fit and are left out");
        }
    }
    saved_.clear();
    for (std::size_t i = 0; i < sim.profile_mod_count(); ++i) {
        saved_.push_back(sim.profile_changes(i)); // what was just read needs no writing
    }
}

std::vector<ProfileStore::Job> ProfileStore::changed(const sim::Simulation& sim) {
    std::vector<Job> jobs;
    saved_.resize(sim.profile_mod_count(), 0);
    for (std::size_t i = 0; i < saved_.size(); ++i) {
        const std::string& mod = sim.profile_mod_name(i);
        if (sim.profile_changes(i) == saved_[i] || blocked_.contains(mod)) {
            continue;
        }
        saved_[i] = sim.profile_changes(i);
        jobs.push_back({i, dir_ / from_utf8(mod + ".toml"), text_of(sim, i)});
    }
    return jobs;
}

void ProfileStore::collect(const ConfigLog& log) {
    if (!writing_.valid()) {
        return;
    }
    for (const std::size_t mod : writing_.get()) {
        if (mod < saved_.size()) {
            saved_[mod] = 0; // changes are never 0 once a mod has values: tried again
        }
        log("warning: could not save the profile in " + utf8(dir_));
    }
}

void ProfileStore::update(const sim::Simulation& sim, const ConfigLog& log) {
    if (dir_.empty() || sim.profile_mod_count() == 0) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - last_ < kProfileSavePeriod ||
        (writing_.valid() && writing_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)) {
        return;
    }
    collect(log);
    std::vector<Job> jobs = changed(sim);
    if (jobs.empty()) {
        return;
    }
    last_ = now;
    writing_ = std::async(std::launch::async, [jobs = std::move(jobs)] {
        std::vector<std::size_t> failed;
        for (const Job& job : jobs) {
            if (!write_file(job.path, job.text)) {
                failed.push_back(job.mod);
            }
        }
        return failed;
    });
}

void ProfileStore::flush(const sim::Simulation& sim, const ConfigLog& log) {
    if (dir_.empty()) {
        return;
    }
    collect(log); // waits for a running write
    for (const Job& job : changed(sim)) {
        if (!write_file(job.path, job.text)) {
            saved_[job.mod] = 0;
            log("warning: could not save the profile to " + utf8(job.path));
        }
    }
}

} // namespace oe::server
