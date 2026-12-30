#include "system.hpp"

namespace oe::setup {

std::filesystem::path app_folder(const std::string&) {
    return {};
}
std::string installed_version(const std::string&) {
    return {};
}
std::vector<std::filesystem::path> game_candidates(const std::string&) {
    return {};
}
bool remember_game(const std::string&, const std::filesystem::path&) {
    return false;
}
bool in_use(const std::filesystem::path&) {
    return false;
}
std::unique_ptr<Job> Job::start(const std::filesystem::path&, const std::vector<std::string>&) {
    return nullptr;
}

} // namespace oe::setup
