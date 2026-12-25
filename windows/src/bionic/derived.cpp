// derived.cpp -- the calls of libc that Bionic itself makes out of other calls: warn() is fprintf,
// sighold() is sigprocmask, lockf() is fcntl, glob() is opendir and fnmatch. Each is Bionic's own body (AOSP 14, libc/bionic and
// libc/upstream-openbsd), over the shim's functions, looked up by name (libc_fn) as the guest's
// would be. With them the calls Android's kernel refuses an app whatever it asks (setresuid to
// another user, init_module). A name missing here was the loader's stub, which answers 0: "done",
// "no such difference", "the first bit is bit 0".

#include "bionic_internal.h"

#include "winapk/abi_thunk.h"
#include "winapk/mini_bionic.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>

namespace winapk::bionic {

int glob_with_stat(const char* pattern, int flags, void* errfunc, void* result, size_t mode_at);

namespace {

// The shim's function of that name. The tables are complete before any guest call.
template <typename F>
F* libc_fn(const char* name) {
    return reinterpret_cast<F*>(mini_bionic_resolve(name));
}

int fail(int linux_errno) {
    *guest_errno() = linux_errno;
    return -1;
}

// ---- <strings.h>, <ctype.h>, <stdlib.h>, <math.h> ----------------------------------

WINAPK_GUEST_ABI int g_ffs(int v) { return __builtin_ffs(v); }
WINAPK_GUEST_ABI int g_ffsll(int64_t v) { return __builtin_ffsll(v); }  // ffsl too: Android's long has 64 bits
WINAPK_GUEST_ABI int g_toascii(int c) { return c & 0x7f; }
WINAPK_GUEST_ABI int g_tolower_only(int c) { return c | 0x20; }   // _tolower: of an upper-case letter
WINAPK_GUEST_ABI int g_toupper_only(int c) { return c ^ 0x20; }   // _toupper: of a lower-case one
WINAPK_GUEST_ABI int g_isfinite(double d) { return std::isfinite(d); }
WINAPK_GUEST_ABI int g_isnormal(double d) { return std::isnormal(d); }

WINAPK_GUEST_ABI void* g_reallocarray(void* p, size_t n, size_t size) {
    size_t bytes = 0;
    if (__builtin_mul_overflow(n, size, &bytes)) return *guest_errno() = kENOMEM, nullptr;
    static const auto guest_realloc = libc_fn<WINAPK_GUEST_ABI void*(void*, size_t)>("realloc");
    return guest_realloc(p, bytes);
}

WINAPK_GUEST_ABI int g_rand_r(uint32_t* seed) {
    *seed = *seed * 1103515245 + 12345;
    return static_cast<int>(*seed & 0x7fffffff);
}

// quick_exit: at_quick_exit's functions, the last one first, then _exit. (A stub returned to its
// caller, which the compiler knows it never does.)
using QuickExit = void(WINAPK_GUEST_ABI*)();
std::mutex g_quick_exit_lock;
std::vector<QuickExit> g_quick_exit_calls;
WINAPK_GUEST_ABI int g_at_quick_exit(QuickExit fn) {
    std::lock_guard<std::mutex> hold(g_quick_exit_lock);
    g_quick_exit_calls.push_back(fn);
    return 0;
}
WINAPK_GUEST_ABI void g_quick_exit(int status) {
    for (;;) {
        QuickExit fn = nullptr;
        {
            std::lock_guard<std::mutex> hold(g_quick_exit_lock);
            if (g_quick_exit_calls.empty()) break;
            fn = g_quick_exit_calls.back();
            g_quick_exit_calls.pop_back();
        }
        fn();
    }
    libc_fn<WINAPK_GUEST_ABI void(int)>("_exit")(status);
}

// ---- <err.h>, <error.h> -------------------------------------------------------------

void err_text(const std::string& s) { file_write(guest_stderr(), s.data(), s.size()); }

std::string progname() {
    static const auto name = libc_fn<WINAPK_GUEST_ABI const char*()>("getprogname");
    const char* p = name();
    return p ? p : "";
}

[[noreturn]] void guest_exit(int status) {
    libc_fn<WINAPK_GUEST_ABI void(int)>("exit")(status);
    std::abort();  // not reached
}

// "<program>: <message>[: <errno's text>]"; the errno is the one on entry.
void warning(const char* fmt, SysVVaList* va, bool with_errno) {
    const int error = *guest_errno();
    std::string line = progname() + ": ";
    if (fmt) line += format_va(fmt, va);
    if (with_errno) line += (fmt ? ": " : "") + std::string(errno_text(error));
    err_text(line + "\n");
    *guest_errno() = error;
}

WINAPK_GUEST_ABI void g_vwarn(const char* fmt, SysVVaList* va) { warning(fmt, va, true); }
WINAPK_GUEST_ABI void g_vwarnx(const char* fmt, SysVVaList* va) { warning(fmt, va, false); }
WINAPK_GUEST_ABI void g_verr(int status, const char* fmt, SysVVaList* va) {
    warning(fmt, va, true);
    guest_exit(status);
}
WINAPK_GUEST_ABI void g_verrx(int status, const char* fmt, SysVVaList* va) {
    warning(fmt, va, false);
    guest_exit(status);
}

uint32_t g_error_message_count = 0;
void(WINAPK_GUEST_ABI* g_error_print_progname)() = nullptr;
int32_t g_error_one_per_line = 0;

void error_message(int status, int error, const std::string& where, const char* fmt, SysVVaList* va) {
    ++g_error_message_count;
    static const auto flush = libc_fn<WINAPK_GUEST_ABI int(void*)>("fflush");
    std::string line;
    if (g_error_print_progname) {
        g_error_print_progname();
    } else {
        flush(guest_stdout());
        line = progname() + ":";
    }
    line += where + format_va(fmt, va);
    if (error) line += std::string(": ") + errno_text(error);
    err_text(line + "\n");
    flush(guest_stderr());
    if (status) guest_exit(status);
}
WINAPK_GUEST_ABI void h_error(int status, int error, const char* fmt, SysVVaList* va) {
    error_message(status, error, " ", fmt, va);
}
WINAPK_GUEST_ABI void h_error_at_line(int status, int error, const char* file, uint32_t line, const char* fmt,
                                      SysVVaList* va) {
    if (g_error_one_per_line) {
        static const char* last_file = nullptr;
        static uint32_t last_line = 0;
        if (last_line == line && last_file && std::strcmp(last_file, file) == 0) return;
        last_file = file;
        last_line = line;
    }
    error_message(status, error, std::string(file) + ":" + std::to_string(line) + ": ", fmt, va);
}

WINAPK_GUEST_ABI void g_psignal(int sig, const char* message) {
    static const auto name = libc_fn<WINAPK_GUEST_ABI const char*(int)>("strsignal");
    err_text((message && *message ? std::string(message) + ": " : std::string()) + name(sig) + "\n");
}

WINAPK_GUEST_ABI void g_psiginfo(const int32_t* info, const char* message) { g_psignal(info[0], message); }

// ---- <malloc.h> ----------------------------------------------------------------------

// Bionic's allocator settings. The tuning ones are taken and mean nothing to the host's heap, which is
// asked to give back what it does not use for the two purges; memory tagging needs hardware x86_64 has
// not, so only "none" (0) can be set. 1 for done, 0 for a setting there is none of; errno stays.
WINAPK_GUEST_ABI int g_mallopt(int param, int value) {
    switch (param) {
        case -101: case -104: _heapmin(); return 1;                                        // M_PURGE, M_PURGE_ALL
        case -100: case -103: case -200: case -201: case -202: case -203: return 1;        // decay, caches, zero init
        case -102: return value == 0 || value == 1;                                        // M_MEMTAG_TUNING
        case -204: return value == 0;  // M_BIONIC_SET_HEAP_TAGGING_LEVEL
        default: return 0;
    }
}
// Scudo's XML of the live allocations, a line for each size there is: this heap keeps no such counts,
// as mallinfo's zeros say, so there is no line.
WINAPK_GUEST_ABI int g_malloc_info(int options, void* file) {
    if (options) return fail(kEINVAL);
    const std::string xml = "<malloc version=\"scudo-1\">\n</malloc>\n";
    file_write(file, xml.data(), xml.size());
    return 0;
}
// The hooks Bionic calls when the process runs with LIBC_HOOKS_ENABLE set, which no app's does. They
// hold the allocator, as there: a library that keeps the old one to call it gets memory.
WINAPK_GUEST_ABI void* hook_malloc(size_t n, const void*) {
    return libc_fn<WINAPK_GUEST_ABI void*(size_t)>("malloc")(n);
}
WINAPK_GUEST_ABI void* hook_realloc(void* p, size_t n, const void*) {
    return libc_fn<WINAPK_GUEST_ABI void*(void*, size_t)>("realloc")(p, n);
}
WINAPK_GUEST_ABI void hook_free(void* p, const void*) { libc_fn<WINAPK_GUEST_ABI void(void*)>("free")(p); }
WINAPK_GUEST_ABI void* hook_memalign(size_t alignment, size_t n, const void*) {
    return libc_fn<WINAPK_GUEST_ABI void*(size_t, size_t)>("memalign")(alignment, n);
}
void* g_malloc_hook = reinterpret_cast<void*>(&hook_malloc);
void* g_realloc_hook = reinterpret_cast<void*>(&hook_realloc);
void* g_free_hook = reinterpret_cast<void*>(&hook_free);
void* g_memalign_hook = reinterpret_cast<void*>(&hook_memalign);

// ---- processes and sessions ----------------------------------------------------------

// daemon(3) goes on in a forked copy: fork's failure is the answer (misc.cpp says why it fails).
WINAPK_GUEST_ABI int g_daemon(int, int) { return libc_fn<WINAPK_GUEST_ABI int()>("fork")(); }
WINAPK_GUEST_ABI int g_login_tty(int fd) {
    libc_fn<WINAPK_GUEST_ABI int()>("setsid")();
    constexpr int kTiocsctty = 0x540e;
    if (libc_fn<WINAPK_GUEST_ABI int(int, int, void*)>("ioctl")(fd, kTiocsctty, nullptr) == -1) return -1;
    static const auto guest_dup2 = libc_fn<WINAPK_GUEST_ABI int(int, int)>("dup2");
    for (int to = 0; to <= 2; ++to) guest_dup2(fd, to);
    if (fd > 2) libc_fn<WINAPK_GUEST_ABI int(int)>("close")(fd);
    return 0;
}
// Advice about another process's pages, by a pidfd: the kernels of Android 14 have it and so does the
// call, but there is no pidfd of any process here.
WINAPK_GUEST_ABI int64_t g_process_madvise(int, const void*, size_t, int, unsigned) { return fail(kEBADF); }
// The zygote's, for a child to have stack guards of its own: this process was not forked.
WINAPK_GUEST_ABI void g_android_reset_stack_guards() {}

// ---- <arpa/inet.h>'s OSI addresses, <rpc/rpc.h>, <nsswitch.h> --------------------------

int hex_digit(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
WINAPK_GUEST_ABI unsigned g_inet_nsap_addr(const char* text, uint8_t* out, int max) {
    if (text[0] != '0' || (text[1] != 'x' && text[1] != 'X')) return 0;
    unsigned n = 0;
    for (text += 2; *text && n < static_cast<unsigned>(max); ++text) {
        if (*text == '.' || *text == '+' || *text == '/') continue;
        const int high = hex_digit(*text), low = high < 0 ? -1 : hex_digit(text[1]);
        if (low < 0) return 0;
        out[n++] = static_cast<uint8_t>(high << 4 | low);
        ++text;
    }
    return n;
}
WINAPK_GUEST_ABI char* g_inet_nsap_ntoa(int n, const uint8_t* binary, char* ascii) {
    static thread_local char own[2 + 255 * 2 + 128 + 1];
    char* const start = ascii ? ascii : own;
    char* p = start;
    *p++ = '0';
    *p++ = 'x';
    n = std::min(n, 255);
    for (int i = 0; i < n; ++i) {
        for (const int nibble : {binary[i] >> 4, binary[i] & 15}) *p++ = "0123456789ABCDEF"[nibble];
        if (i % 2 == 0 && i + 1 < n) *p++ = '.';
    }
    *p = '\0';
    return start;
}

// A reserved port, the first free one of 600 to 1023 from where the last call stopped.
WINAPK_GUEST_ABI int g_bindresvport(int fd, uint8_t* sin) {
    constexpr int kFirst = 600, kPorts = 1024 - kFirst;
    static const auto guest_bind = libc_fn<WINAPK_GUEST_ABI int(int, const void*, uint32_t)>("bind");
    static std::atomic<int> next{static_cast<int>(GetCurrentProcessId() % kPorts)};
    alignas(4) uint8_t any[16] = {2, 0};  // struct sockaddr_in of AF_INET
    if (!sin) sin = any;
    if (sin[0] != 2 || sin[1] != 0) return fail(96);  // EPFNOSUPPORT
    for (int tried = 0; tried < kPorts; ++tried) {
        const int port = kFirst + next++ % kPorts;
        sin[2] = static_cast<uint8_t>(port >> 8);
        sin[3] = static_cast<uint8_t>(port);
        if (guest_bind(fd, sin, 16) == 0) return 0;
        if (*guest_errno() != 98) return -1;  // EADDRINUSE: the next one
    }
    return -1;
}

// NetBSD's switch: the caller's functions for the sources it names, in its order, until one's answer is
// a reason to stop. Android has no nsswitch.conf and no built-in sources.
struct NsSource {
    const char* name;
    uint32_t flags;
};
using NsMethod = int(WINAPK_GUEST_ABI*)(void*, void*, void* /*va_list*/);
struct NsEntry {
    const char* source;
    NsMethod method;
    void* data;
};
WINAPK_GUEST_ABI int h_nsdispatch(void* result, const NsEntry* table, const char* database, const char* method,
                                  const NsSource* sources, SysVVaList* args) {
    constexpr int kUnavailable = 2, kNotFound = 4, kForceAll = 0x100, kStatus = 0xff;
    if (!database || !method || !sources) return kUnavailable;
    int status = 0;
    for (const NsSource* s = sources; s->name; ++s) {
        const NsEntry* entry = table;
        while (entry && entry->source && strcasecmp(entry->source, s->name) != 0) ++entry;
        status = 0;
        if (!entry || !entry->source || !entry->method) continue;
        SysVVaList its = *args;  // each reads them from the first
        status = entry->method(result, entry->data, &its);
        if (sources->flags & kForceAll) continue;
        if (static_cast<uint32_t>(status) & s->flags) break;
    }
    status &= kStatus;
    return status ? status : kNotFound;
}

// ---- <signal.h> ----------------------------------------------------------------------

constexpr int kSigBlock = 0, kSigUnblock = 1, kSigSetmask = 2, kSaRestart = 0x10000000;
void* const kSigErr = reinterpret_cast<void*>(-1);
void* const kSigHold = reinterpret_cast<void*>(2);
struct SigAction {  // Bionic's LP64 struct sigaction
    int32_t flags;
    int32_t pad;
    void* handler;
    uint64_t mask;
    void* restorer;
};
int sig_procmask(int how, const uint64_t* set, uint64_t* old) {
    static const auto fn = libc_fn<WINAPK_GUEST_ABI int(int, const uint64_t*, uint64_t*)>("sigprocmask");
    return fn(how, set, old);
}
int sig_action(int sig, const SigAction* act, SigAction* old) {
    static const auto fn = libc_fn<WINAPK_GUEST_ABI int(int, const SigAction*, SigAction*)>("sigaction");
    return fn(sig, act, old);
}
bool sig_bit(int sig, uint64_t* set) {
    if (sig < 1 || sig > 64) return *guest_errno() = kEINVAL, false;
    *set = uint64_t{1} << (sig - 1);
    return true;
}

int bsd_mask(int how, int mask) {
    const uint64_t set = static_cast<uint32_t>(mask);
    uint64_t old = 0;
    return sig_procmask(how, &set, &old) == -1 ? -1 : static_cast<int>(old);
}
WINAPK_GUEST_ABI int g_sigblock(int mask) { return bsd_mask(kSigBlock, mask); }
WINAPK_GUEST_ABI int g_sigsetmask(int mask) { return bsd_mask(kSigSetmask, mask); }
WINAPK_GUEST_ABI int g_sighold(int sig) {
    uint64_t set;
    return sig_bit(sig, &set) ? sig_procmask(kSigBlock, &set, nullptr) : -1;
}
WINAPK_GUEST_ABI int g_sigrelse(int sig) {
    uint64_t set;
    return sig_bit(sig, &set) ? sig_procmask(kSigUnblock, &set, nullptr) : -1;
}
WINAPK_GUEST_ABI int g_sigignore(int sig) {
    SigAction ignore{};
    ignore.handler = reinterpret_cast<void*>(1);  // SIG_IGN
    return sig_action(sig, &ignore, nullptr);
}
WINAPK_GUEST_ABI int g_sigpause(int sig) {
    uint64_t set = 0, bit;
    if (sig_procmask(kSigSetmask, nullptr, &set) == -1 || !sig_bit(sig, &bit)) return -1;
    set &= ~bit;
    static const auto suspend = libc_fn<WINAPK_GUEST_ABI int(const uint64_t*)>("sigsuspend");
    return suspend(&set);
}
WINAPK_GUEST_ABI int g_siginterrupt(int sig, int flag) {
    SigAction act{};
    if (sig_action(sig, nullptr, &act) == -1) return -1;
    act.flags = flag ? act.flags & ~kSaRestart : act.flags | kSaRestart;
    return sig_action(sig, &act, nullptr);
}
WINAPK_GUEST_ABI void* g_sigset(int sig, void* handler) {
    const bool hold = handler == kSigHold;
    SigAction act{}, old{};
    act.handler = handler;
    if (sig_action(sig, hold ? nullptr : &act, &old) == -1) return kSigErr;
    uint64_t bit, mask = 0;
    if (!sig_bit(sig, &bit) || sig_procmask(hold ? kSigBlock : kSigUnblock, &bit, &mask) == -1) return kSigErr;
    return (mask & bit) ? kSigHold : old.handler;
}
WINAPK_GUEST_ABI int g_pthread_sigqueue(const void* thread, int sig, uint64_t value) {
    if (sig < 0 || sig > 64) return kEINVAL;
    const uint32_t tid = thread_id_of(thread);
    if (!tid) return kESRCH;
    const SignalInfo info{kSiQueue, 0, value};
    return signal_send(tid, sig, &info);
}

// ---- who the process is ----------------------------------------------------------------
// An app has one user and one group, and no capability to become another: the kernel takes a change
// to what it is already (or -1, "as it is") and refuses the rest.
constexpr uint32_t kUnchanged = ~0u;
template <typename... Id>
int change_ids(Id... ids) {
    const uint32_t mine = app_uid();
    return ((ids == mine || ids == kUnchanged) && ...) ? 0 : fail(kEPERM);
}
WINAPK_GUEST_ABI int g_set_one(uint32_t e) { return e == kUnchanged ? fail(kEINVAL) : change_ids(e); }
WINAPK_GUEST_ABI int g_set_two(uint32_t r, uint32_t e) { return change_ids(r, e); }
WINAPK_GUEST_ABI int g_set_three(uint32_t r, uint32_t e, uint32_t s) { return change_ids(r, e, s); }
WINAPK_GUEST_ABI int g_get_three(uint32_t* r, uint32_t* e, uint32_t* s) {
    if (!r || !e || !s) return fail(kEFAULT);
    *r = *e = *s = app_uid();
    return 0;
}
// setfsuid and setfsgid answer who it was before, changed or not.
WINAPK_GUEST_ABI int g_setfs(uint32_t) { return static_cast<int>(app_uid()); }
WINAPK_GUEST_ABI int g_setpgrp() {
    static const auto set = libc_fn<WINAPK_GUEST_ABI int(int, int)>("setpgid");
    return set(0, 0);
}
// The groups zygote gives an app: inet (INTERNET), everybody, its own cache's and its shared one's
// (UserHandle.getCacheAppGid, getSharedAppGid).
WINAPK_GUEST_ABI int g_getgroups(int n, uint32_t* list) {
    const uint32_t app = app_uid() % 100000;
    const uint32_t groups[] = {3003, 9997, app + 10000, app + 40000};
    if (n == 0) return 4;
    if (n < 4) return fail(kEINVAL);
    if (!list) return fail(kEFAULT);
    std::memcpy(list, groups, sizeof(groups));
    return 4;
}
WINAPK_GUEST_ABI int g_not_permitted() { return fail(kEPERM); }

// ---- files, terminals, locks --------------------------------------------------------------

struct Flock {  // struct flock (and flock64), LP64
    int16_t type;
    int16_t whence;
    int64_t start;
    int64_t len;
    int32_t pid;
};
WINAPK_GUEST_ABI int g_lockf(int fd, int cmd, int64_t length) {
    constexpr int16_t kRdLck = 0, kWrLck = 1, kUnLck = 2;
    constexpr int kGetLk = 5, kSetLk = 6, kSetLkW = 7;
    static const auto fcntl = libc_fn<WINAPK_GUEST_ABI int(int, int, void*)>("fcntl");
    static const auto getpid = libc_fn<WINAPK_GUEST_ABI int()>("getpid");
    Flock fl{};
    fl.whence = 1;  // SEEK_CUR
    fl.len = length;
    switch (cmd) {
        case 0: fl.type = kUnLck; return fcntl(fd, kSetLk, &fl);    // F_ULOCK
        case 1: fl.type = kWrLck; return fcntl(fd, kSetLkW, &fl);   // F_LOCK
        case 2: fl.type = kWrLck; return fcntl(fd, kSetLk, &fl);    // F_TLOCK
        case 3:                                                      // F_TEST
            fl.type = kRdLck;
            if (fcntl(fd, kGetLk, &fl) == -1) return -1;
            return fl.type == kUnLck || fl.pid == getpid() ? 0 : fail(kEACCES);
        default: return fail(kEINVAL);
    }
}

bool stat_of(const char* path, uint64_t (&st)[32]) {
    static const auto stat = libc_fn<WINAPK_GUEST_ABI int(const char*, void*)>("stat");
    return stat(path, st) == 0;
}
WINAPK_GUEST_ABI int g_ftok(const char* path, int id) {
    uint64_t st[32] = {};  // st_dev and st_ino are its first two
    if (!stat_of(path, st)) return -1;
    return static_cast<int>(static_cast<uint32_t>(id & 0xff) << 24 | static_cast<uint32_t>(st[0] & 0xff) << 16 |
                            static_cast<uint32_t>(st[1] & 0xffff));
}

// mktemp: the template's last X's become a name no file has; an empty string when there is none.
WINAPK_GUEST_ABI char* g_mktemp(char* path) {
    static const char kLetters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    static const auto random = libc_fn<WINAPK_GUEST_ABI uint32_t(uint32_t)>("arc4random_uniform");
    char* end = path + std::strlen(path);
    char* x = end;
    while (x > path && x[-1] == 'X') --x;
    if (end - x >= 6) {
        for (int tries = 0; tries < 1000; ++tries) {
            for (char* p = x; p < end; ++p) *p = kLetters[random(sizeof(kLetters) - 1)];
            uint64_t st[32];
            const int before = *guest_errno();
            if (!stat_of(path, st)) {
                if (*guest_errno() != kENOENT) break;
                *guest_errno() = before;
                return path;
            }
        }
    } else {
        *guest_errno() = kEINVAL;
    }
    *path = '\0';
    return path;
}
WINAPK_GUEST_ABI char* g_tempnam(const char* dir, const char* prefix) {
    static const auto guest_malloc = libc_fn<WINAPK_GUEST_ABI void*(size_t)>("malloc");
    static const auto guest_free = libc_fn<WINAPK_GUEST_ABI void(void*)>("free");
    static const auto guest_getenv = libc_fn<WINAPK_GUEST_ABI const char*(const char*)>("getenv");
    for (const char* d : {guest_getenv("TMPDIR"), dir, "/data/local/tmp/"}) {
        if (!d || !*d) continue;
        std::string name = d;
        if (name.back() != '/') name += '/';
        name += std::string(prefix ? prefix : "tmp.") + "XXXXXXXXXX";
        auto* out = static_cast<char*>(guest_malloc(name.size() + 1));
        if (!out) return nullptr;
        std::memcpy(out, name.c_str(), name.size() + 1);
        if (*g_mktemp(out)) return out;
        guest_free(out);
    }
    return nullptr;
}
WINAPK_GUEST_ABI char* g_tmpnam(char* s) {
    static char own[1024];  // L_tmpnam
    if (!s) s = own;
    std::strcpy(s, "/tmp/tmp.0.XXXXXXXXXX");
    return *g_mktemp(s) ? s : nullptr;
}

WINAPK_GUEST_ABI int g_grantpt(int) { return 0; }
WINAPK_GUEST_ABI char* g_ptsname(int fd) {
    static thread_local char name[32];
    static const auto fn = libc_fn<WINAPK_GUEST_ABI int(int, char*, size_t)>("ptsname_r");
    return fn && fn(fd, name, sizeof(name)) == 0 ? name : nullptr;
}
WINAPK_GUEST_ABI char* g_ttyname(int fd) {
    static thread_local char name[64];
    static const auto fn = libc_fn<WINAPK_GUEST_ABI int(int, char*, size_t)>("ttyname_r");
    return fn && fn(fd, name, sizeof(name)) == 0 ? name : nullptr;
}

// ---- what Android has only the name of ------------------------------------------------------
// <nl_types.h> (no message catalogues), named semaphores, brk: Bionic's own bodies fail too.
WINAPK_GUEST_ABI void* g_catopen(const char*, int) { return reinterpret_cast<void*>(-1); }
WINAPK_GUEST_ABI char* g_catgets(void*, int, int, const char* message) { return const_cast<char*>(message); }
WINAPK_GUEST_ABI int g_catclose(void*) { return fail(kEBADF); }
WINAPK_GUEST_ABI void* g_sem_open(const char*, int) { return *guest_errno() = kENOSYS, nullptr; }
WINAPK_GUEST_ABI int g_sem_close(void*) { return fail(kENOSYS); }
// The program break cannot move: there is no heap of the kernel's here (malloc is not on it either).
WINAPK_GUEST_ABI int g_brk(void*) { return fail(kENOMEM); }
WINAPK_GUEST_ABI void* g_sbrk(int64_t) { return *guest_errno() = kENOMEM, reinterpret_cast<void*>(-1); }

WINAPK_GUEST_ABI const char* g_hstrerror(int error) {
    static const char* const kText[] = {"Resolver Error 0 (no error)", "Unknown host", "Host name lookup failure",
                                        "Unknown server error", "No address associated with name"};
    if (error < 0) return "Resolver internal error";
    return error < 5 ? kText[error] : "Unknown resolver error";
}
WINAPK_GUEST_ABI void g_herror(const char* message) {
    static const auto h_errno_at = libc_fn<WINAPK_GUEST_ABI int*()>("__get_h_errno");
    err_text((message && *message ? std::string(message) + ": " : std::string()) + g_hstrerror(*h_errno_at()) + "\n");
}

// ---- wcwidth ---------------------------------------------------------------------------------
// Bionic's own rules (libc/bionic/wcwidth.cpp) over ICU's properties, which Windows has in icu.dll
// (Windows 10 1903 and later); without it -1 past ASCII, as Bionic without its ICU.
WINAPK_GUEST_ABI int g_wcwidth(uint32_t wc) {
    if (wc >= 0x20 && wc < 0x7f) return 1;
    if (wc == 0) return 0;
    if (wc < ' ' || (wc >= 0x7f && wc <= 0xa0) || wc > 0x10ffff) return -1;
    static const HMODULE icu = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const auto char_type =
        icu ? reinterpret_cast<int8_t (*)(int32_t)>(GetProcAddress(icu, "u_charType")) : nullptr;
    static const auto has_property =
        icu ? reinterpret_cast<int8_t (*)(int32_t, int32_t)>(GetProcAddress(icu, "u_hasBinaryProperty")) : nullptr;
    static const auto property =
        icu ? reinterpret_cast<int32_t (*)(int32_t, int32_t)>(GetProcAddress(icu, "u_getIntPropertyValue")) : nullptr;
    if (!char_type || !has_property || !property) return -1;
    const auto c = static_cast<int32_t>(wc);
    switch (char_type(c)) {
        case 15: return -1;                  // U_CONTROL_CHAR
        case 6: case 7: case 16: return 0;   // U_NON_SPACING_MARK, U_ENCLOSING_MARK, U_FORMAT_CHAR
        default: break;
    }
    if (has_property(c, 5)) return 0;  // UCHAR_DEFAULT_IGNORABLE_CODE_POINT
    switch (property(c, 0x100b)) {     // UCHAR_HANGUL_SYLLABLE_TYPE
        case 2: case 3: return 0;           // vowel and trailing jamo
        case 1: case 4: case 5: return 2;   // leading jamo, LV and LVT syllables
        default: break;
    }
    if (wc >= 0x3248 && wc <= 0x4dff && (wc <= 0x324f || wc >= 0x4dc0)) return 2;
    const int32_t east_asian = property(c, 0x1004);  // UCHAR_EAST_ASIAN_WIDTH
    return east_asian == 3 || east_asian == 5 ? 2 : 1;  // U_EA_FULLWIDTH, U_EA_WIDE
}
WINAPK_GUEST_ABI int g_wcswidth(const uint32_t* s, size_t n) {
    int width = 0;
    for (; n && *s; ++s, --n) {
        const int w = g_wcwidth(*s);
        if (w < 0) return -1;
        width += w;
    }
    return width;
}

// ---- <glob.h> ------------------------------------------------------------------------
// glob, with the results and flags of Bionic's (FreeBSD's glob.c), over opendir, lstat and fnmatch, or
// the caller's functions (GLOB_ALTDIRFUNC).
struct GuestGlob {  // Bionic's glob_t on LP64
    size_t pathc, matchc, offs;
    int flags;
    char** pathv;
    int(WINAPK_GUEST_ABI* errfunc)(const char*, int);
    void(WINAPK_GUEST_ABI* closedir)(void*);
    void*(WINAPK_GUEST_ABI* readdir)(void*);
    void*(WINAPK_GUEST_ABI* opendir)(const char*);
    int(WINAPK_GUEST_ABI* lstat)(const char*, void*);
    int(WINAPK_GUEST_ABI* stat)(const char*, void*);
};
static_assert(sizeof(GuestGlob) == 88, "Bionic's glob_t on LP64");
constexpr int kGlobAppend = 0x1, kGlobDoOffs = 0x2, kGlobErr = 0x4, kGlobMark = 0x8, kGlobNoCheck = 0x10,
              kGlobNoSort = 0x20, kGlobAltDir = 0x40, kGlobBrace = 0x80, kGlobMagChar = 0x100,
              kGlobNoMagic = 0x200, kGlobTilde = 0x800, kGlobNoEscape = 0x2000;
constexpr int kGlobNoSpace = -1, kGlobAborted = -2, kGlobNoMatch = -3;

class Globber {
public:
    // `mode_at`: where the caller's struct stat keeps st_mode, for its own lstat.
    Globber(GuestGlob* g, int flags, size_t mode_at) : g_(*g), flags_(flags) {
        if (flags & kGlobAltDir) {
            mode_at_ = mode_at;
            return;
        }
        g_.opendir = libc_fn<WINAPK_GUEST_ABI void*(const char*)>("opendir");
        g_.readdir = libc_fn<WINAPK_GUEST_ABI void*(void*)>("readdir");
        g_.closedir = reinterpret_cast<decltype(g_.closedir)>(mini_bionic_resolve("closedir"));
        g_.lstat = libc_fn<WINAPK_GUEST_ABI int(const char*, void*)>("lstat");
        g_.stat = libc_fn<WINAPK_GUEST_ABI int(const char*, void*)>("stat");
    }

    // One pattern with no braces left: what it matches is added to `found`, in order.
    int match(std::string pattern, std::vector<std::string>* found) {
        if ((flags_ & kGlobTilde) && pattern[0] == '~' && (pattern.size() == 1 || pattern[1] == '/')) {
            static const auto getenv = libc_fn<WINAPK_GUEST_ABI const char*(const char*)>("getenv");
            if (const char* home = getenv("HOME")) pattern = home + pattern.substr(1);
        }
        std::vector<std::string> here;
        if (const int r = walk("", pattern, 0, &here)) return r;
        if (!(flags_ & kGlobNoSort)) std::sort(here.begin(), here.end());
        found->insert(found->end(), here.begin(), here.end());
        return 0;
    }
    // {a,b}: each alternative in turn. An unmatched brace, and "{}" (find's), stand for themselves.
    int braces(const std::string& pattern, std::vector<std::string>* found) {
        for (size_t open = 0; (flags_ & kGlobBrace) && open < pattern.size(); ++open) {
            if (pattern[open] == '\\' && escapes()) {
                ++open;
                continue;
            }
            if (pattern[open] != '{' || pattern.compare(open, 2, "{}") == 0) continue;
            std::vector<size_t> cuts{open};
            int depth = 0;
            for (size_t i = open; i < pattern.size(); ++i) {
                const char c = pattern[i];
                if (c == '\\' && escapes()) {
                    ++i;
                } else if (c == '[') {  // braces and commas in a bracket are its own
                    const size_t end = pattern.find(']', i + 2);
                    if (end != std::string::npos) i = end;
                } else if (c == '{') {
                    ++depth;
                } else if (c == ',' && depth == 1) {
                    cuts.push_back(i);
                } else if (c == '}' && --depth == 0) {
                    cuts.push_back(i);
                    break;
                }
            }
            if (depth != 0) break;
            const std::string head = pattern.substr(0, open), tail = pattern.substr(cuts.back() + 1);
            for (size_t i = 0; i + 1 < cuts.size(); ++i) {
                const std::string one = pattern.substr(cuts[i] + 1, cuts[i + 1] - cuts[i] - 1);
                if (const int r = braces(head + one + tail, found)) return r;
            }
            return 0;
        }
        return match(pattern, found);
    }
    bool magic() const { return magic_; }
    std::string unescaped(const std::string& s) const {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && escapes() && i + 1 < s.size()) ++i;
            out += s[i];
        }
        return out;
    }

private:
    bool escapes() const { return !(flags_ & kGlobNoEscape); }
    bool has_magic(const std::string& s) const {
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && escapes()) ++i;
            else if (s[i] == '*' || s[i] == '?' || (s[i] == '[' && s.find(']', i + 2) != std::string::npos)) return true;
        }
        return false;
    }
    bool exists(const std::string& path, bool* dir) {
        alignas(16) char st[256] = {};
        if (g_.lstat(path.c_str(), st) != 0) return false;
        uint32_t mode;
        std::memcpy(&mode, st + mode_at_, sizeof(mode));
        *dir = (mode & 0170000) == 0040000;
        return true;
    }
    // `path` so far, and the pattern from `at` on: a component with nothing magic is a name as it is.
    int walk(std::string path, const std::string& pattern, size_t at, std::vector<std::string>* found) {
        for (;;) {
            while (at < pattern.size() && pattern[at] == '/') path += pattern[at++];
            if (at == pattern.size()) {
                bool dir = false;
                if (path.empty() || !exists(path, &dir)) return 0;
                if ((flags_ & kGlobMark) && dir && path.back() != '/') path += '/';
                found->push_back(path);
                return 0;
            }
            const size_t end = std::min(pattern.find('/', at), pattern.size());
            const std::string part = pattern.substr(at, end - at);
            at = end;
            if (has_magic(part)) return expand(path, part, pattern, at, found);
            path += unescaped(part);
        }
    }
    int expand(const std::string& path, const std::string& part, const std::string& pattern, size_t at,
               std::vector<std::string>* found) {
        magic_ = true;
        *guest_errno() = 0;
        void* d = g_.opendir(path.empty() ? "." : path.c_str());
        if (!d) {
            const bool stop = g_.errfunc && g_.errfunc(path.c_str(), *guest_errno());
            return stop || (flags_ & kGlobErr) ? kGlobAborted : 0;
        }
        static const auto fnmatch = libc_fn<WINAPK_GUEST_ABI int(const char*, const char*, int)>("fnmatch");
        std::vector<std::string> names;
        constexpr size_t kNameAt = 19;  // struct dirent's d_name
        while (const void* e = g_.readdir(d)) {
            const char* name = static_cast<const char*>(e) + kNameAt;
            if (name[0] == '.' && part[0] != '.') continue;  // an initial period is matched by one only
            if (fnmatch(part.c_str(), name, escapes() ? 0 : 1 /* FNM_NOESCAPE */) == 0) names.push_back(name);
        }
        g_.closedir(d);
        for (const std::string& name : names) {
            if (const int r = walk(path + name, pattern, at, found)) return r;
        }
        return 0;
    }

    GuestGlob g_;
    const int flags_;
    size_t mode_at_ = 24;  // x86_64's, the shim's own
    bool magic_ = false;
};

WINAPK_GUEST_ABI int g_glob(const char* pattern, int flags, void* errfunc, GuestGlob* g) {
    return glob_with_stat(pattern, flags, errfunc, g, 24);
}
WINAPK_GUEST_ABI void g_globfree(GuestGlob* g) {
    static const auto guest_free = libc_fn<WINAPK_GUEST_ABI void(void*)>("free");
    if (!g->pathv) return;
    for (size_t i = 0; i < g->pathc; ++i) guest_free(g->pathv[g->offs + i]);
    guest_free(g->pathv);
    g->pathv = nullptr;
}

}  // namespace

int glob_with_stat(const char* pattern, int flags, void* errfunc, void* result, size_t mode_at) {
    static const auto guest_realloc = libc_fn<WINAPK_GUEST_ABI void*(void*, size_t)>("realloc");
    static const auto guest_strdup = libc_fn<WINAPK_GUEST_ABI char*(const char*)>("strdup");
    auto* g = static_cast<GuestGlob*>(result);
    if (!(flags & kGlobAppend)) {
        g->pathc = 0;
        g->pathv = nullptr;
        if (!(flags & kGlobDoOffs)) g->offs = 0;
    }
    g->flags = flags & ~kGlobMagChar;
    g->errfunc = reinterpret_cast<decltype(g->errfunc)>(errfunc);
    g->matchc = 0;
    Globber globber(g, flags, mode_at);
    std::vector<std::string> found;
    if (const int r = globber.braces(pattern, &found)) return r;
    if (globber.magic()) g->flags |= kGlobMagChar;
    g->matchc = found.size();
    if (found.empty()) {
        if (!(flags & kGlobNoCheck) && !((flags & kGlobNoMagic) && !globber.magic())) return kGlobNoMatch;
        found.push_back(globber.unescaped(pattern));
    }
    auto** list = static_cast<char**>(guest_realloc(g->pathv, (g->offs + g->pathc + found.size() + 1) * sizeof(char*)));
    if (!list) return kGlobNoSpace;
    if (!g->pathv) std::fill_n(list, g->offs, nullptr);
    g->pathv = list;
    for (const std::string& path : found) {
        if (!(list[g->offs + g->pathc] = guest_strdup(path.c_str()))) return kGlobNoSpace;
        list[g->offs + ++g->pathc] = nullptr;
    }
    return 0;
}

ShimTable derived_symbols() {
    static const std::vector<ShimSymbol> symbols = [] {
        auto variadic = [](int named, auto handler) {
            return make_sysv_variadic_entry(named, reinterpret_cast<void*>(handler));
        };
        return std::vector<ShimSymbol>{
            WINAPK_SHIM("ffs", g_ffs),
            WINAPK_SHIM("ffsl", g_ffsll),
            WINAPK_SHIM("ffsll", g_ffsll),
            WINAPK_SHIM("toascii", g_toascii),
            WINAPK_SHIM("_tolower", g_tolower_only),
            WINAPK_SHIM("_toupper", g_toupper_only),
            WINAPK_SHIM("isfinite", g_isfinite),
            WINAPK_SHIM("isnormal", g_isnormal),
            WINAPK_SHIM("reallocarray", g_reallocarray),
            WINAPK_SHIM("rand_r", g_rand_r),
            WINAPK_SHIM("at_quick_exit", g_at_quick_exit),
            WINAPK_SHIM("quick_exit", g_quick_exit),
            WINAPK_SHIM("vwarn", g_vwarn),
            WINAPK_SHIM("vwarnx", g_vwarnx),
            WINAPK_SHIM("verr", g_verr),
            WINAPK_SHIM("verrx", g_verrx),
            {"warn", variadic(1, &g_vwarn)},
            {"warnx", variadic(1, &g_vwarnx)},
            {"err", variadic(2, &g_verr)},
            {"errx", variadic(2, &g_verrx)},
            {"error", variadic(3, &h_error)},
            {"error_at_line", variadic(5, &h_error_at_line)},
            {"error_message_count", &g_error_message_count},
            {"error_print_progname", &g_error_print_progname},
            {"error_one_per_line", &g_error_one_per_line},
            WINAPK_SHIM("psignal", g_psignal),
            WINAPK_SHIM("psiginfo", g_psiginfo),
            WINAPK_SHIM("mallopt", g_mallopt),
            WINAPK_SHIM("malloc_info", g_malloc_info),
            {"__malloc_hook", &g_malloc_hook},
            {"__realloc_hook", &g_realloc_hook},
            {"__free_hook", &g_free_hook},
            {"__memalign_hook", &g_memalign_hook},
            WINAPK_SHIM("daemon", g_daemon),
            WINAPK_SHIM("login_tty", g_login_tty),
            WINAPK_SHIM("process_madvise", g_process_madvise),
            WINAPK_SHIM("android_reset_stack_guards", g_android_reset_stack_guards),
            WINAPK_SHIM("inet_nsap_addr", g_inet_nsap_addr),
            WINAPK_SHIM("inet_nsap_ntoa", g_inet_nsap_ntoa),
            WINAPK_SHIM("bindresvport", g_bindresvport),
            {"nsdispatch", variadic(5, &h_nsdispatch)},
            WINAPK_SHIM("sigblock", g_sigblock),
            WINAPK_SHIM("sigsetmask", g_sigsetmask),
            WINAPK_SHIM("sighold", g_sighold),
            WINAPK_SHIM("sigrelse", g_sigrelse),
            WINAPK_SHIM("sigignore", g_sigignore),
            WINAPK_SHIM("sigpause", g_sigpause),
            WINAPK_SHIM("siginterrupt", g_siginterrupt),
            WINAPK_SHIM("sigset", g_sigset),
            WINAPK_SHIM("pthread_sigqueue", g_pthread_sigqueue),
            WINAPK_SHIM("seteuid", g_set_one),
            WINAPK_SHIM("setegid", g_set_one),
            WINAPK_SHIM("setreuid", g_set_two),
            WINAPK_SHIM("setregid", g_set_two),
            WINAPK_SHIM("setresuid", g_set_three),
            WINAPK_SHIM("setresgid", g_set_three),
            WINAPK_SHIM("getresuid", g_get_three),
            WINAPK_SHIM("getresgid", g_get_three),
            WINAPK_SHIM("setfsuid", g_setfs),
            WINAPK_SHIM("setfsgid", g_setfs),
            WINAPK_SHIM("setpgrp", g_setpgrp),
            WINAPK_SHIM("getgroups", g_getgroups),
            WINAPK_SHIM("setgroups", g_not_permitted),
            WINAPK_SHIM("initgroups", g_not_permitted),
            WINAPK_SHIM("acct", g_not_permitted),
            WINAPK_SHIM("init_module", g_not_permitted),
            WINAPK_SHIM("delete_module", g_not_permitted),
            WINAPK_SHIM("klogctl", g_not_permitted),
            WINAPK_SHIM("glob", g_glob),
            WINAPK_SHIM("globfree", g_globfree),
            WINAPK_SHIM("lockf", g_lockf),
            WINAPK_SHIM("lockf64", g_lockf),
            WINAPK_SHIM("ftok", g_ftok),
            WINAPK_SHIM("mktemp", g_mktemp),
            WINAPK_SHIM("tempnam", g_tempnam),
            WINAPK_SHIM("tmpnam", g_tmpnam),
            WINAPK_SHIM("grantpt", g_grantpt),
            WINAPK_SHIM("ptsname", g_ptsname),
            WINAPK_SHIM("ttyname", g_ttyname),
            WINAPK_SHIM("catopen", g_catopen),
            WINAPK_SHIM("catgets", g_catgets),
            WINAPK_SHIM("catclose", g_catclose),
            WINAPK_SHIM("sem_open", g_sem_open),
            WINAPK_SHIM("sem_close", g_sem_close),
            WINAPK_SHIM("sem_unlink", g_sem_close),
            WINAPK_SHIM("brk", g_brk),
            WINAPK_SHIM("sbrk", g_sbrk),
            WINAPK_SHIM("hstrerror", g_hstrerror),
            WINAPK_SHIM("herror", g_herror),
            WINAPK_SHIM("wcwidth", g_wcwidth),
            WINAPK_SHIM("wcswidth", g_wcswidth),
        };
    }();
    return ShimTable{symbols.data(), symbols.size()};
}

}  // namespace winapk::bionic

namespace winapk {
int glob_with_stat(const char* pattern, int flags, void* errfunc, void* result, size_t mode_at) {
    return bionic::glob_with_stat(pattern, flags, errfunc, result, mode_at);
}
}  // namespace winapk
