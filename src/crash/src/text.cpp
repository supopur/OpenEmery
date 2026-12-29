// A report as text, without what must stay on the computer.
#include "oe/core/text.hpp"
#include "oe/crash/report.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace oe::crash {
namespace {

bool word(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || (static_cast<unsigned char>(c) & 0x80);
}
char lower(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

// Every `from`, in any case; with `whole`, only where it is a word of its own.
void replace(std::string& text, std::string_view from, std::string_view to, bool whole) {
    if (from.empty()) {
        return;
    }
    for (std::size_t at = 0; at + from.size() <= text.size();) {
        const bool same = std::equal(from.begin(), from.end(), text.begin() + static_cast<std::ptrdiff_t>(at),
                                     [](char a, char b) { return lower(a) == lower(b); });
        const std::size_t end = at + from.size();
        if (same && !(whole && ((at > 0 && word(text[at - 1])) || (end < text.size() && word(text[end]))))) {
            text.replace(at, from.size(), to);
            at += to.size();
        } else {
            ++at;
        }
    }
}

// 1.2.3.4, unless it is part of a longer number such as a driver's version.
void hide_addresses(std::string& text) {
    for (std::size_t at = 0; at < text.size(); ++at) {
        if (!std::isdigit(static_cast<unsigned char>(text[at])) ||
            (at > 0 && (word(text[at - 1]) || text[at - 1] == '.'))) {
            continue;
        }
        std::size_t p = at;
        int parts = 0;
        for (; parts < 4; ++parts) {
            int value = 0, digits = 0;
            while (p < text.size() && std::isdigit(static_cast<unsigned char>(text[p])) && digits < 4) {
                value = value * 10 + (text[p++] - '0');
                ++digits;
            }
            if (digits == 0 || value > 255) {
                break;
            }
            if (parts < 3 && (p >= text.size() || text[p++] != '.')) {
                break;
            }
        }
        const bool longer = p < text.size() && (word(text[p]) || (text[p] == '.' && p + 1 < text.size() && word(text[p + 1])));
        if (parts == 4 && !longer) {
            text.replace(at, p - at, "<address>");
            at += 8;
        }
    }
}

} // namespace

std::string scrub(std::string text, const Private& names) {
    if (names.home.size() > 1) {
        std::string other = names.home;
        std::replace(other.begin(), other.end(), '\\', '/');
        replace(text, names.home, "~", false);
        replace(text, other, "~", false);
    }
    // Shorter names are too likely to be part of something else. The computer first: it is often named
    // after its user.
    if (names.computer.size() > 2) {
        replace(text, names.computer, "<computer>", true);
    }
    if (names.user.size() > 2) {
        replace(text, names.user, "<user>", true);
    }
    hide_addresses(text);
    return text;
}

std::string to_text(const Report& report) {
    std::string out = report.name + " " + report.version + " crashed\n" + report.when + "\n\n" + report.reason + "\n";
    if (!report.detail.empty()) {
        out += report.detail + "\n";
    }
    if (!report.player.empty()) {
        out += "\nWhat the player was doing\n" + report.player + "\n";
    }
    out += "\n";
    for (const auto& [key, value] : report.facts) {
        out += key + ": " + value + "\n";
    }
    if (!report.script.empty()) {
        out += "\nScript running at the time\n" + report.script + "\n";
    }
    out += "\nCall stack\n";
    if (report.frames.empty()) {
        out += "not available\n";
    }
    for (std::size_t i = 0; i < report.frames.size(); ++i) {
        const Frame& f = report.frames[i];
        std::size_t same = i + 1; // a function that calls itself
        while (same < report.frames.size() && report.frames[same].address == f.address) {
            ++same;
        }
        char number[48];
        std::snprintf(number, sizeof number, "%2zu  ", i);
        out += number;
        std::snprintf(number, sizeof number, "0x%llx",
                      static_cast<unsigned long long>(f.module.empty() ? f.address : f.offset));
        out += f.module.empty() ? number : f.module + "+" + number;
        if (!f.symbol.empty()) {
            out += "  " + f.symbol;
        }
        out += "\n";
        if (same > i + 2) {
            out += "    the same " + std::to_string(same - i - 1) + " more times\n";
            i = same - 1;
        }
    }
    if (!report.log.empty()) {
        out += "\nLast log lines\n";
        for (const auto& line : report.log) {
            out += line + "\n";
        }
    }
    return out;
}

} // namespace oe::crash
