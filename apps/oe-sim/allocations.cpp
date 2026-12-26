// Keep the allocator replacements separate from instrumented call sites.
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {
thread_local std::size_t allocations = 0;
}

// As in the viewer, count ordinary C++ allocations without touching the engine.
// This benchmark samples the calling thread only.
void* operator new(std::size_t size) {
    ++allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace oe::simtool {
std::size_t allocation_count() {
    return allocations;
}
} // namespace oe::simtool
