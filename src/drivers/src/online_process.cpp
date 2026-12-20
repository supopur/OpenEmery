#include "oe/drivers/online_process.hpp"
#include "oe/core/text.hpp"
#include <array>
#include <SDL3/SDL.h>

namespace oe::drivers {
Result<std::unique_ptr<OnlineProcess>> OnlineProcess::start(const Fields& request) {
    const auto* base = SDL_GetBasePath();
    if (!base)
        return make_error(SDL_GetError());
    std::string path = std::string(base) + "oe-online";
#ifdef _WIN32
    path += ".exe";
#endif
    const char* args[] = {path.c_str(), "menu", nullptr};
    auto props = SDL_CreateProperties();
    if (!props)
        return make_error(SDL_GetError());
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, const_cast<char**>(args));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
#ifdef _WIN32
    // Passes CREATE_NO_WINDOW on Windows so browsing or joining never flashes a console.
    // Do not set on POSIX where background mode detaches the child PID.
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
    auto* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!process)
        return make_error("Could not start oe-online. Install it next to oe-game for internet play.");
    auto helper = std::unique_ptr<OnlineProcess>(new OnlineProcess(process));
    if (auto sent = helper->send(request); !sent)
        return sent.error();
    return helper;
}
OnlineProcess::~OnlineProcess() {
#ifdef _WIN32
    SDL_KillProcess(process_, true);
    SDL_WaitProcess(process_, true, nullptr);
#else
    if (!SDL_WaitProcess(process_, false, nullptr)) {
        SDL_KillProcess(process_, true);
        SDL_WaitProcess(process_, true, nullptr);
    }
#endif
    SDL_DestroyProcess(process_);
}
Result<void> OnlineProcess::send(const Fields& request) {
    std::string line;
    for (const auto& item : request) {
        if (!text::is_valid_utf8(item) || item.find_first_of("\t\r\n\0", 0, 4) != std::string::npos)
            return make_error("Invalid online field");
        if (!line.empty())
            line += '\t';
        line += item;
    }
    line += '\n';
    auto* input = SDL_GetProcessInput(process_);
    // SDL writes straight to the process pipe. Flushing it as a file fails on macOS
    // even after the helper has received the complete request.
    if (!input || line.size() > 2048 || SDL_WriteIO(input, line.data(), line.size()) != line.size())
        return make_error("Could not contact oe-online");
    return {};
}
Result<std::optional<OnlineProcess::Fields>> OnlineProcess::poll() {
    auto* output = SDL_GetProcessOutput(process_);
    if (!output)
        return make_error("Missing internet helper output");
    while (true) {
        const auto end = pending_.find('\n');
        if (end != std::string::npos) {
            if (end > 4096)
                return make_error("Oversized online response");
            auto line = pending_.substr(0, end);
            pending_.erase(0, end + 1);
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (!text::is_valid_utf8(line))
                return make_error("Invalid online response");
            Fields fields;
            std::size_t begin = 0;
            while (true) {
                const auto tab = line.find('\t', begin);
                fields.push_back(line.substr(begin, tab - begin));
                if (tab == std::string::npos)
                    break;
                begin = tab + 1;
            }
            if (fields[0] == "error" && fields.size() == 2)
                return make_error(fields[1]);
            return std::optional<Fields>(std::move(fields));
        }
        if (pending_.size() > 4096)
            return make_error("Oversized online response");
        std::array<char, 4096> buf;
        const auto count = SDL_ReadIO(output, buf.data(), buf.size());
        if (!count) {
            if (SDL_GetIOStatus(output) == SDL_IO_STATUS_NOT_READY)
                return std::optional<Fields>{};
            return make_error("The internet helper stopped");
        }
        pending_.append(buf.data(), count);
    }
}
} // namespace oe::drivers
