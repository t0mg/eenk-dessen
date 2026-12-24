// Freestanding RV32IM C/C++ runtime shims for running EenkCore + inkcpp
// inside the dessen sandbox.
//
// Provides:
//   - _sbrk() over the guest memory region [__heap_start, __heap_end)
//   - Minimal newlib-nano syscall stubs (_exit, _write, _read, _close, ...)
//   - Zero-exception C++ abort/throw handlers routed to dsn_panic()
//   - esp_rom_printf() no-op sink (for inkcpp assert diagnostics)

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <errno.h>
#include <new>
#include <reent.h>
#include <sys/stat.h>

extern "C" {
#include "dessen.h"
}

extern "C" {

static struct _reent g_reent = _REENT_INIT(g_reent);
struct _reent* __getreent(void) { return &g_reent; }

// Single-threaded stubs for any libstdc++ internal mutex calls (e.g. __exchange_and_add).
int pthread_mutex_init(void*, const void*) { return 0; }
int pthread_mutex_destroy(void*) { return 0; }
int pthread_mutex_lock(void*) { return 0; }
int pthread_mutex_unlock(void*) { return 0; }
int pthread_key_create(void*, void (*)(void*)) { return 0; }
void* pthread_getspecific(int) { return nullptr; }
int pthread_setspecific(int, const void*) { return 0; }

extern char __heap_start[];
extern char __heap_end[];

static char* g_heap_brk = nullptr;

// Expose heap usage metrics for diagnostics/tests.
uint32_t eenk_heap_used(void) {
  if (!g_heap_brk) return 0;
  return static_cast<uint32_t>(g_heap_brk - __heap_start);
}

uint32_t eenk_heap_capacity(void) {
  return static_cast<uint32_t>(__heap_end - __heap_start);
}

void* _sbrk(ptrdiff_t incr) {
  if (!g_heap_brk) g_heap_brk = __heap_start;

  // Keep heap pointer 8-byte aligned.
  uintptr_t cur = reinterpret_cast<uintptr_t>(g_heap_brk);
  uintptr_t next = cur + incr;
  if (incr > 0) {
    next = (next + 7u) & ~uintptr_t(7u);
  }

  if (next < reinterpret_cast<uintptr_t>(__heap_start) ||
      next > reinterpret_cast<uintptr_t>(__heap_end)) {
    errno = ENOMEM;
    return reinterpret_cast<void*>(-1);
  }

  g_heap_brk = reinterpret_cast<char*>(next);
  return reinterpret_cast<void*>(cur);
}

// Reentrant variants used by newlib-nano when linked with _r symbols.
void* _sbrk_r(struct _reent*, ptrdiff_t incr) { return _sbrk(incr); }

void _exit(int status) {
  dsn_exit(status);
  for (;;) {}
}

int _close(int) { return -1; }
int _close_r(struct _reent*, int) { return -1; }

int _fstat(int, struct stat* st) {
  if (st) st->st_mode = S_IFCHR;
  return 0;
}
int _fstat_r(struct _reent*, int fd, struct stat* st) { return _fstat(fd, st); }

int _isatty(int) { return 1; }
int _isatty_r(struct _reent*, int) { return 1; }

int _lseek(int, int, int) { return 0; }
_off_t _lseek_r(struct _reent*, int, _off_t, int) { return 0; }

int _read(int, char*, int) { return 0; }
_ssize_t _read_r(struct _reent*, int, void*, size_t) { return 0; }

int _write(int, const char*, int len) { return len; }
_ssize_t _write_r(struct _reent*, int, const void*, size_t len) { return static_cast<_ssize_t>(len); }

int _kill(int, int) {
  errno = EINVAL;
  return -1;
}
int _kill_r(struct _reent*, int, int) { return -1; }

int _getpid(void) { return 1; }
int _getpid_r(struct _reent*) { return 1; }

void abort(void) {
  static const char msg[] = "abort";
  dsn_panic(msg, sizeof(msg) - 1);
  for (;;) {}
}

int esp_rom_printf(const char*, ...) { return 0; }

// Single-threaded guest: C++ static local guard needs no locks.
int __cxa_guard_acquire(uint64_t* g) { return !*reinterpret_cast<uint8_t*>(g); }
void __cxa_guard_release(uint64_t* g) { *reinterpret_cast<uint8_t*>(g) = 1; }
void __cxa_guard_abort(uint64_t*) {}

void __cxa_pure_virtual(void) {
  static const char msg[] = "pure virtual call";
  dsn_panic(msg, sizeof(msg) - 1);
  for (;;) {}
}

// Stub C++ exception personality/unwinder/ABI calls so libstdc++.a's precompiled
// string-inst.o never pulls in eh_*.o / libgcc's unwind-dw2.o (which emits RVV
// CSR instructions like `csrr vlenb` rejected by dessen and adds ~25 KB).
int __gxx_personality_v0(void) { abort(); }
void _Unwind_Resume(void*) { abort(); }
void* __cxa_allocate_exception(size_t) { abort(); }
void __cxa_free_exception(void*) { abort(); }
void __cxa_throw(void*, void*, void (*)(void*)) { abort(); }
void __cxa_rethrow(void) { abort(); }
void* __cxa_begin_catch(void*) { abort(); }
void __cxa_end_catch(void) { abort(); }

int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
void* __dso_handle = nullptr;

// Stack protector hooks (in case any library TU references them).
uintptr_t __stack_chk_guard = 0x595e9fbdU;
void __stack_chk_fail(void) {
  static const char msg[] = "stack smash";
  dsn_panic(msg, sizeof(msg) - 1);
  for (;;) {}
}

}  // extern "C"

// Replace libstdc++ throwing helpers and std::nothrow so zero exception/unwind
// machinery (eh_alloc, unwind-dw2) is pulled in from libstdc++.a.
namespace std {

const nothrow_t nothrow{};

[[noreturn]] void __throw_bad_alloc() {
  static const char msg[] = "out of memory";
  dsn_panic(msg, sizeof(msg) - 1);
  for (;;) {}
}

[[noreturn]] void __throw_bad_array_new_length() {
  static const char msg[] = "bad array new length";
  dsn_panic(msg, sizeof(msg) - 1);
  for (;;) {}
}

[[noreturn]] void __throw_length_error(const char* s) {
  const char* m = s ? s : "length_error";
  dsn_panic(m, static_cast<int>(std::strlen(m)));
  for (;;) {}
}

[[noreturn]] void __throw_logic_error(const char* s) {
  const char* m = s ? s : "logic_error";
  dsn_panic(m, static_cast<int>(std::strlen(m)));
  for (;;) {}
}

[[noreturn]] void __throw_out_of_range(const char* s) {
  const char* m = s ? s : "out_of_range";
  dsn_panic(m, static_cast<int>(std::strlen(m)));
  for (;;) {}
}

[[noreturn]] void __throw_out_of_range_fmt(const char* fmt, ...) {
  const char* m = fmt ? fmt : "out_of_range";
  dsn_panic(m, static_cast<int>(std::strlen(m)));
  for (;;) {}
}

[[noreturn]] void __throw_bad_function_call() {
  static const char msg[] = "bad_function_call";
  dsn_panic(msg, sizeof(msg) - 1);
  for (;;) {}
}

[[noreturn]] void __throw_runtime_error(const char* s) {
  const char* m = s ? s : "runtime_error";
  dsn_panic(m, static_cast<int>(std::strlen(m)));
  for (;;) {}
}

[[noreturn]] void __throw_invalid_argument(const char* s) {
  const char* m = s ? s : "invalid_argument";
  dsn_panic(m, static_cast<int>(std::strlen(m)));
  for (;;) {}
}

}  // namespace std

// Explicit no-throw / panic-on-OOM global new/delete so libstdc++'s throwing
// new_op.cc (and its unwind references) are never pulled in.
void* operator new(std::size_t n) {
  void* p = std::malloc(n ? n : 1);
  if (!p) std::__throw_bad_alloc();
  return p;
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
  return std::malloc(n ? n : 1);
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
  return std::malloc(n ? n : 1);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
