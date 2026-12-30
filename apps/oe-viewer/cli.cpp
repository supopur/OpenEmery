#include "session.hpp"

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

int main(int argc, char** argv) {
    oe::viewer::Session session;
    // A bare name is found again the way it was found now.
    std::error_code ec;
    if (const std::filesystem::path program(argc > 0 ? argv[0] : ""); program.has_parent_path()) {
        const auto name = std::filesystem::absolute(program, ec).u8string();
        session.program.assign(name.begin(), name.end());
    } else {
        session.program = argc > 0 ? argv[0] : "";
    }
    return oe::viewer::run(std::vector<std::string>(argv + 1, argv + argc), session);
}
