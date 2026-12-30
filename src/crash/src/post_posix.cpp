// The system's curl: it knows the system's certificates and proxies, and this library needs no TLS of its own.
#include "record.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace oe::crash {

int post(const std::string& url, const std::string& agent, const std::string& body) {
    // The body comes from a file without a name: writing into a pipe could end this program (SIGPIPE).
    std::FILE* const in = std::tmpfile();
    if (!in) {
        return 0;
    }
    int out[2];
    if (std::fwrite(body.data(), 1, body.size(), in) != body.size() || std::fflush(in) != 0 ||
        ::lseek(fileno(in), 0, SEEK_SET) != 0 || ::pipe(out) != 0) {
        std::fclose(in);
        return 0;
    }
    for (const int fd : {fileno(in), out[0], out[1]}) {
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    std::vector<std::string> words = {
        "curl", "-q", "--silent", "--connect-timeout", "10", "--max-time", "50",
        "--proto", url.starts_with("https:") ? "=https" : "=http", "--user-agent", agent,
        "--header", "Content-Type: application/json", "--header", "Expect:", "--data-binary", "@-",
        "--output", "/dev/null", "--write-out", "%{http_code}", "--url", url};
    std::vector<char*> arguments;
    for (std::string& word : words) {
        arguments.push_back(word.data());
    }
    arguments.push_back(nullptr);

    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, fileno(in), STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&files, out[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t curl = 0;
#ifdef __APPLE__
    const int failed = posix_spawn(&curl, "/usr/bin/curl", &files, nullptr, arguments.data(), environ);
#else
    const int failed = posix_spawnp(&curl, "curl", &files, nullptr, arguments.data(), environ);
#endif
    posix_spawn_file_actions_destroy(&files);
    std::fclose(in);
    ::close(out[1]);
    std::string answer;
    char part[64];
    for (ssize_t n = 0; !failed && ((n = ::read(out[0], part, sizeof part)) > 0 || (n < 0 && errno == EINTR));) {
        if (n > 0 && answer.size() < 64) {
            answer.append(part, static_cast<std::size_t>(n));
        }
    }
    ::close(out[0]);
    if (failed) {
        return failed == ENOENT ? -1 : 0;
    }
    int status = 0;
    while (::waitpid(curl, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
        return -1; // some systems find out only in the child
    }
    return std::atoi(answer.c_str());
}

} // namespace oe::crash
