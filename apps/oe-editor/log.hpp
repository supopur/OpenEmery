#pragma once
// What the Log panel shows; also written to stderr and remembered for a crash report.

#include "oe/crash/crash.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace oe::editor_app {

class Log {
  public:
    // Shown over the picture for a moment too.
    void add(std::string line) {
        said_ = line;
        ++says_;
        note(std::move(line));
    }
    // Only for the panel: details nobody has to act on now.
    void note(std::string line) {
        std::fprintf(stderr, "%s\n", line.c_str());
        crash::note(line);
        lines_.push_back(std::move(line));
    }
    const std::vector<std::string>& lines() const { return lines_; }

    const std::string& said() const { return said_; }
    std::size_t says() const { return says_; }

  private:
    std::string said_;
    std::size_t says_ = 0;
    std::vector<std::string> lines_;
};

} // namespace oe::editor_app
