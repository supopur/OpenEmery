#include "loading_host.hpp"

#include "oe/crash/crash.hpp"

#include <atomic>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace oe::viewer {
namespace {

// As the server's thread (server.cpp): std::thread cannot choose the size of its stack.
constexpr std::size_t kStackBytes = 16 * 1024 * 1024;

struct Work {
    const std::function<void()>& job;
    std::atomic<bool> done{false};
    void run() {
        crash::prepare_thread();
        job();
        done = true;
    }
};

} // namespace

void run_loading(LoadingHost* host, const SetupProgress& progress, const std::function<void()>& job) {
    if (!host) {
        job();
        return;
    }
    Work work{job};
#ifdef _WIN32
    const auto entry = [](void* self) -> unsigned {
        static_cast<Work*>(self)->run();
        return 0;
    };
    const auto thread =
        reinterpret_cast<HANDLE>(::_beginthreadex(nullptr, static_cast<unsigned>(kStackBytes), entry, &work,
                                                  STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    const bool started = thread != nullptr;
#else
    const auto entry = [](void* self) -> void* {
        static_cast<Work*>(self)->run();
        return nullptr;
    };
    pthread_t thread{};
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStackBytes);
    const bool started = pthread_create(&thread, &attributes, entry, &work) == 0;
    pthread_attr_destroy(&attributes);
#endif
    if (!started) {
        job();
        return;
    }
    while (!work.done) {
        host->draw(progress);
    }
#ifdef _WIN32
    ::WaitForSingleObject(thread, INFINITE);
    ::CloseHandle(thread);
#else
    pthread_join(thread, nullptr);
#endif
}

} // namespace oe::viewer
