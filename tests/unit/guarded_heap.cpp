#include <windows.h>
#include <cstdlib>
#include <cstring>
#include <new>
// Test-only allocator. Every block ends at an inaccessible page and stays
// inaccessible after free. Link with --wrap for malloc, calloc, free, realloc.
namespace {
constexpr size_t kPage = 4096, kKept = 60000;
SRWLOCK lock = SRWLOCK_INIT; // needs no constructor, so the first free cannot recurse
void* kept[kKept];
size_t next = 0;
void* Allocate(size_t n) {
    const size_t want = n ? n : 1;
    size_t align = want & (~want + 1); if (align > 16) align = 16;
    const size_t body = (want + kPage - 1) / kPage * kPage;
    // First page holds the size; the page after the body is only reserved.
    auto* base = static_cast<char*>(VirtualAlloc(nullptr, kPage + body + kPage, MEM_RESERVE, PAGE_NOACCESS));
    if (!base || !VirtualAlloc(base, kPage + body, MEM_COMMIT, PAGE_READWRITE)) return nullptr;
    *reinterpret_cast<size_t*>(base) = n;
    char* user = base + kPage + (body - want);
    std::memset(user, 0xCD, want);
    DWORD old; VirtualProtect(base, kPage, PAGE_READONLY, &old); // catches writes before the block
    return user;
}
char* Base(void* p) { MEMORY_BASIC_INFORMATION i{}; VirtualQuery(p, &i, sizeof i); return static_cast<char*>(i.AllocationBase); }
void Free(void* p) {
    if (!p) return;
    char* base = Base(p);
    MEMORY_BASIC_INFORMATION i{}; VirtualQuery(base, &i, sizeof i);
    // A second free ends here; abort() could wait on a dialog.
    if (i.State != MEM_COMMIT) { TerminateProcess(GetCurrentProcess(), 3); }
    VirtualFree(base, 0, MEM_DECOMMIT);
    AcquireSRWLockExclusive(&lock);
    void* old = kept[next];
    kept[next] = base;
    next = (next + 1) % kKept;
    ReleaseSRWLockExclusive(&lock);
    if (old) VirtualFree(old, 0, MEM_RELEASE);
}
}
extern "C" {
void* __wrap_malloc(size_t n) { return Allocate(n); }
void* __wrap_calloc(size_t a, size_t b) { if (b && a > SIZE_MAX / b) return nullptr; void* p = Allocate(a * b); if (p) std::memset(p, 0, a * b); return p; }
void __wrap_free(void* p) { Free(p); }
void* __wrap_realloc(void* p, size_t n) {
    if (!p) return Allocate(n);
    if (!n) { Free(p); return nullptr; }
    const size_t old = *reinterpret_cast<size_t*>(Base(p)); void* q = Allocate(n);
    if (q) { std::memcpy(q, p, old < n ? old : n); Free(p); } return q;
}
}
void* operator new(size_t n) { if (void* p = Allocate(n)) return p; throw std::bad_alloc(); }
void* operator new[](size_t n) { return operator new(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return Allocate(n); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return Allocate(n); }
void operator delete(void* p) noexcept { Free(p); }
void operator delete[](void* p) noexcept { Free(p); }
void operator delete(void* p, size_t) noexcept { Free(p); }
void operator delete[](void* p, size_t) noexcept { Free(p); }
