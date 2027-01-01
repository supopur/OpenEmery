// oe-studio <game dir> [mod dir...] <recording or film>: opens it in Studio. The map comes from the file; the
// mods have to be those it was recorded with.

#include "session.hpp"
#include "studio_files.hpp"

#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: oe-studio <game dir> [mod dir...] <file.oereplay or file.oefilm>\n");
        return 2;
    }
    const std::string path = argv[argc - 1];
    const auto file = oe::viewer::read_studio_file(path);
    if (!file || !file->problem.empty()) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(),
                     file ? file->problem.c_str() : file.error().message.c_str());
        return 1;
    }
    std::vector<std::string> arguments{"--studio", path, "--audio"};
    arguments.insert(arguments.end(), argv + 1, argv + argc - 1);
    arguments.push_back(file->info.map);
    oe::viewer::Session session;
    return oe::viewer::run(arguments, session);
}
