#pragma once
// What the Log panel shows; also written to stderr and remembered for a crash report.

#include "crash_log.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace oe::editor_app {

class Log {
  public:
    void add(std::string line) {
        std::fprintf(stderr, "%s\n", line.c_str());
        crash_log_note(line);
        lines_.push_back(std::move(line));
    }
    const std::vector<std::string>& lines() const { return lines_; }

  private:
    std::vector<std::string> lines_;
};

} // namespace oe::editor_app
