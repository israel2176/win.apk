// streams.cpp -- <stdio.h>'s FILE for guest code, and <stdio_ext.h>, <mntent.h> and popen on it.
//
// A buffer over the shim's own read, write and lseek, as Bionic's is over the system calls, so a stream works on
// whatever a descriptor is: a file, a pipe, a socket, /dev/urandom; and over an app's functions (funopen) and memory
// (fmemopen, open_memstream). What each call does and answers follows Bionic (AOSP 14, libc/stdio and OpenBSD's below
// it): one direction at a time, an end of file that does not stick, a write that fails losing what it was given.
//
// The guest's stdin, stdout and stderr are streams of their own on descriptors 0, 1 and 2, which are the runtime's
// too: closing one leaves the runtime's log open, and freopen gives the guest's another file.

#include "streams.h"

#include "bionic_internal.h"
#include "winapk/mini_bionic.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>

namespace winapk::bionic {

namespace {

constexpr size_t kBufferSize = 4096;  // a file's st_blksize
constexpr int kORdOnly = 0, kOWrOnly = 1, kORdWr = 2, kOAccMode = 3, kOCreat = 0100, kOExcl = 0200, kOTrunc = 01000,
              kOAppend = 02000, kOCloexec = 02000000;
constexpr uint32_t kWEOF = 0xffffffffu;

template <class F>
F* libc(const char* name) {
    return reinterpret_cast<F*>(mini_bionic_resolve(name));
}
#define WINAPK_LIBC(name, result, ...) \
    static const auto name = libc<WINAPK_GUEST_ABI result(__VA_ARGS__)>(#name)

[[noreturn]] void fortify(const char* what) {
    std::fprintf(stderr, "[win.apk] guest FORTIFY: %s\n", what);
    std::fflush(stderr);
    std::abort();
}

// ---- the streams ---------------------------------------------------------------------------------

// Never freed, only used again, as in Bionic: a FILE* used after its fclose finds a closed stream (EBADF).
std::mutex g_streams_lock;
std::deque<Stream>& streams() {
    static auto* all = new std::deque<Stream>;  // outlives the static destructors: exit() flushes late
    return *all;
}
Stream* new_stream() {
    std::lock_guard<std::mutex> hold(g_streams_lock);
    for (Stream& s : streams()) {
        if (!s.open) {
            s.open = true;
            return &s;
        }
    }
    streams().emplace_back().open = true;
    return &streams().back();
}

// Bionic's __sF: three FILE structs, 152 bytes each on LP64. Only their addresses matter.
alignas(16) char g_sF[3 * 152];
void* g_stdin_var = g_sF;
void* g_stdout_var = g_sF + 152;
void* g_stderr_var = g_sF + 2 * 152;

void attach(Stream* s, int fd) {
    s->fd = fd;
    s->cookie = s;
    s->read = [](void* c, char* buf, int n) WINAPK_GUEST_ABI -> int {
        WINAPK_LIBC(read, int64_t, int, void*, size_t);
        int64_t got;
        do got = read(static_cast<Stream*>(c)->fd, buf, static_cast<size_t>(n));
        while (got < 0 && *guest_errno() == kEINTR);
        return static_cast<int>(got);
    };
    s->write = [](void* c, const char* buf, int n) WINAPK_GUEST_ABI -> int {
        const auto* self = static_cast<Stream*>(c);
        WINAPK_LIBC(lseek, int64_t, int, int64_t, int);
        if (self->append) lseek(self->fd, 0, SEEK_END);
        int64_t put;
        do put = fd_write(self->fd, buf, static_cast<size_t>(n));
        while (put < 0 && *guest_errno() == kEINTR);
        return static_cast<int>(put);
    };
    s->seek = [](void* c, int64_t offset, int whence) WINAPK_GUEST_ABI -> int64_t {
        WINAPK_LIBC(lseek, int64_t, int, int64_t, int);
        return lseek(static_cast<Stream*>(c)->fd, offset, whence);
    };
    s->close = [](void* c) WINAPK_GUEST_ABI -> int {
        WINAPK_LIBC(close, int, int);
        return close(static_cast<Stream*>(c)->fd);
    };
}

Stream* std_stream(int i) {
    static Stream* const three = [] {
        auto* s = new Stream[3];
        for (int k = 0; k < 3; ++k) {
            s[k].open = true;
            (k == 0 ? s[k].can_read : s[k].can_write) = true;
            s[k].reading = k == 0, s[k].writing = k != 0;
            attach(&s[k], k);
        }
        // The guest's stdout is the runtime's log: a line of it is there when it was written.
        s[1].buffering = fd_is_host_std(1) ? Stream::kLine : Stream::kFull;
        s[2].buffering = Stream::kNone;
        return s;
    }();
    return &three[i];
}

void make_buffer(Stream* s) {
    if (s->base) return;
    if (s->buffering != Stream::kNone) {
        WINAPK_LIBC(isatty, int, int);
        if (s->buffering == Stream::kFull && s->fd >= 0 && isatty(s->fd)) s->buffering = Stream::kLine;
        s->base = static_cast<uint8_t*>(std::malloc(kBufferSize));
        s->size = kBufferSize;
        s->own_buffer = s->base != nullptr;
    }
    if (!s->base) s->base = s->one, s->size = 1;
    s->at = s->base;
}
void drop_buffer(Stream* s) {
    if (s->own_buffer) std::free(s->base);
    s->base = s->at = nullptr;
    s->size = s->ahead = 0;
    s->own_buffer = false;
}
size_t pending(const Stream* s) { return s->writing && s->at ? static_cast<size_t>(s->at - s->base) : 0; }

// How much of it the descriptor or the function took: all, or up to the error.
size_t write_out(Stream* s, const uint8_t* data, size_t n) {
    size_t done = 0;
    while (done < n) {
        const auto some = static_cast<int>(std::min<size_t>(n - done, INT_MAX));
        const int put = s->write(s->cookie, reinterpret_cast<const char*>(data + done), some);
        if (put <= 0) {
            s->error = true;
            break;
        }
        done += static_cast<size_t>(put);
    }
    return done;
}
bool flush(Stream* s) {
    const size_t n = pending(s);
    if (n == 0) return true;
    s->at = s->base;
    return write_out(s, s->base, n) == n;
}

// Every open stream: the standard three and the others.
template <class F>
void each_stream(F f) {
    std::vector<Stream*> all{std_stream(0), std_stream(1), std_stream(2)};
    {
        std::lock_guard<std::mutex> hold(g_streams_lock);
        for (Stream& s : streams()) all.push_back(&s);
    }
    for (Stream* s : all) {
        if (s->open) f(s);
    }
}

bool begin_write(Stream* s) {
    if (!s->writing) {
        if (!s->can_write) return *guest_errno() = kEBADF, s->error = true, false;
        s->back.clear();
        s->ahead = 0;
        s->at = s->base;
        s->reading = false, s->writing = true;
    }
    make_buffer(s);
    return true;
}
// How much of `data` was written (or is in the buffer).
size_t put(Stream* s, const uint8_t* data, size_t n) {
    if (n == 0) return 0;
    if (!begin_write(s)) return 0;
    const auto buffered = [s](const uint8_t* from, size_t count) {
        size_t done = 0;
        while (done < count) {
            if (pending(s) == s->size && !flush(s)) return done;
            if (pending(s) == 0 && count - done >= s->size) {  // no use of the buffer
                const size_t whole = (count - done) / s->size * s->size;
                const size_t put = write_out(s, from + done, whole);
                done += put;
                if (put < whole) return done;
                continue;
            }
            const size_t some = std::min(count - done, s->size - pending(s));
            std::memcpy(s->at, from + done, some);
            s->at += some;
            done += some;
        }
        return done;
    };
    if (s->buffering == Stream::kNone) return write_out(s, data, n);
    if (s->buffering == Stream::kFull) return buffered(data, n);
    size_t lines = n;
    while (lines > 0 && data[lines - 1] != '\n') --lines;
    if (lines > 0 && (buffered(data, lines) < lines || !flush(s))) return 0;
    return lines + buffered(data + lines, n - lines);
}

int64_t tell(Stream* s) {
    flush(s);
    if (!s->seek) return *guest_errno() = kESPIPE, -1;
    const int64_t at = s->seek(s->cookie, 0, SEEK_CUR);
    if (at < 0) return -1;
    return s->reading ? at - static_cast<int64_t>(s->ahead + s->back.size()) : at + static_cast<int64_t>(pending(s));
}
int seek_to(Stream* s, int64_t offset, int whence) {
    if (whence == SEEK_CUR) {
        const int64_t at = tell(s);
        if (at < 0) return -1;
        offset += at;
        whence = SEEK_SET;
    } else if (whence != SEEK_SET && whence != SEEK_END) {
        return *guest_errno() = kEINVAL, -1;
    }
    make_buffer(s);
    if (!flush(s)) return -1;
    if (!s->seek) return *guest_errno() = kESPIPE, -1;
    if (s->seek(s->cookie, offset, whence) < 0) return -1;
    s->back.clear();
    s->at = s->base;
    s->ahead = 0;
    s->eof = false;
    return 0;
}

// ---- opening and closing ---------------------------------------------------------------------------

// fopen's mode as open's flags; letters nobody knows are passed over.
bool parse_mode(const char* mode, int* flags) {
    int access, more = 0;
    switch (*mode) {
        case 'r': access = kORdOnly; break;
        case 'w': access = kOWrOnly, more = kOCreat | kOTrunc; break;
        case 'a': access = kOWrOnly, more = kOCreat | kOAppend; break;
        default: return *guest_errno() = kEINVAL, false;
    }
    while (*++mode) {
        if (*mode == '+') access = kORdWr;
        if (*mode == 'e') more |= kOCloexec;
        if (*mode == 'x' && (more & kOCreat)) more |= kOExcl;
    }
    *flags = access | more;
    return true;
}
void set_access(Stream* s, int flags) {
    const int access = flags & kOAccMode;
    s->can_read = access != kOWrOnly;
    s->can_write = access != kORdOnly;
    s->reading = access == kORdOnly;
    s->writing = access == kOWrOnly;
}
// A stream as it was made, but for its lock.
void reset(Stream* s) {
    drop_buffer(s);
    s->back.clear();
    s->line.clear();
    s->can_read = s->can_write = s->reading = s->writing = s->eof = s->error = s->append = false;
    s->buffering = Stream::kFull;
    s->wide = 0;
    s->fd = s->child_status = -1;
    s->cookie = nullptr;
    s->read = nullptr, s->write = nullptr, s->seek = nullptr, s->close = nullptr;
}

int open_file(const char* path, int flags) {
    WINAPK_LIBC(open, int, const char*, int, unsigned);
    return open(path, flags, 0666);
}
void close_fd(int fd) {
    WINAPK_LIBC(close, int, int);
    const int saved = *guest_errno();
    close(fd);
    *guest_errno() = saved;
}
void* stream_on(int fd, int flags) {
    Stream* s = new_stream();
    set_access(s, flags);
    attach(s, fd);
    return s;
}

WINAPK_GUEST_ABI void* g_fopen(const char* path, const char* mode) {
    int flags;
    if (!parse_mode(mode, &flags)) return nullptr;
    const int fd = open_file(path, flags);
    if (fd < 0) return nullptr;
    auto* s = static_cast<Stream*>(stream_on(fd, flags));
    if (flags & kOAppend) s->seek(s, 0, SEEK_END);  // where reading, and ftell, begin
    return s;
}
WINAPK_GUEST_ABI void* g_fdopen(int fd, const char* mode) {
    WINAPK_LIBC(fcntl, int, int, int, int64_t);
    int flags;
    if (!parse_mode(mode, &flags)) return nullptr;
    const int now = fcntl(fd, 3 /* F_GETFL */, 0);
    if (now < 0) return nullptr;
    if ((now & kOAccMode) != kORdWr && (now & kOAccMode) != (flags & kOAccMode)) {
        return *guest_errno() = kEINVAL, nullptr;
    }
    if (flags & kOCloexec) fcntl(fd, 2 /* F_SETFD */, 1);
    auto* s = static_cast<Stream*>(stream_on(fd, flags));
    s->append = (flags & kOAppend) != 0;
    return s;
}

int close_stream(Stream* s) {
    int result = 0;
    {
        StreamLock hold(s);
        if (!s->open) return *guest_errno() = kEBADF, EOF;
        if (!flush(s)) result = EOF;
        // (Descriptors 0 to 2 are the runtime's too: its close leaves them.)
        if (s->close && s->close(s->cookie) < 0) result = EOF;
        if (s->child_status >= 0) result = s->child_status;
        reset(s);
    }
    s->caller_locks = false;
    std::lock_guard<std::mutex> hold(g_streams_lock);
    s->open = false;
    return result;
}
WINAPK_GUEST_ABI int g_fclose(void* f) { return close_stream(stream_of(f)); }

WINAPK_GUEST_ABI void* g_freopen(const char* path, const char* mode, void* f) {
    Stream* s = stream_of(f);
    int flags;
    if (!parse_mode(mode, &flags)) return close_stream(s), nullptr;
    StreamLock hold(s);
    char itself[32];
    std::snprintf(itself, sizeof itself, "/proc/self/fd/%d", s->fd);
    const int was = s->open ? s->fd : -1;
    if (s->open) flush(s);
    const int fd = open_file(path ? path : itself, flags);
    const int error = *guest_errno();
    const bool keeps = was >= 0 && fd_is_host_std(was);  // the runtime's own: it stays open, the guest's moves
    if (s->open && s->close && !keeps && (fd < 0 || was < 0)) s->close(s->cookie);
    reset(s);
    if (fd < 0) {
        s->open = false;
        return *guest_errno() = error, nullptr;
    }
    int at = fd;
    if (was >= 0 && !keeps) {  // the same number as before
        WINAPK_LIBC(dup3, int, int, int, int);
        if (dup3(fd, was, flags & kOCloexec) >= 0) {
            close_fd(fd);
            at = was;
        } else {
            close_fd(was);
        }
    }
    s->open = true;
    set_access(s, flags);
    attach(s, at);
    if (flags & kOAppend) s->append = at != fd, s->seek(s, 0, SEEK_END);
    if (s == std_stream(2)) s->buffering = Stream::kNone;
    return f;
}
WINAPK_GUEST_ABI void* g_tmpfile() {
    const int fd = open_temporary();
    return fd < 0 ? nullptr : stream_on(fd, kORdWr);
}

// ---- streams over functions and memory --------------------------------------------------------------

// The seek function's offset is 64 bits in both forms: funopen64 is the same.
WINAPK_GUEST_ABI void* g_funopen(void* cookie, StreamRead read, StreamWrite write, StreamSeek seek, StreamClose close) {
    if (!read && !write) return *guest_errno() = kEINVAL, nullptr;
    Stream* s = new_stream();
    set_access(s, read && write ? kORdWr : read ? kORdOnly : kOWrOnly);
    s->cookie = cookie;
    s->read = read, s->write = write, s->seek = seek, s->close = close;
    return s;
}

struct Memory {  // fmemopen's
    char* buf;
    bool own;
    size_t capacity, size, offset;
    bool append;
};
WINAPK_GUEST_ABI int memory_read(void* c, char* buf, int n) {
    auto* m = static_cast<Memory*>(c);
    const size_t some = m->offset < m->size ? std::min(static_cast<size_t>(n), m->size - m->offset) : 0;
    std::memcpy(buf, m->buf + m->offset, some);
    m->offset += some;
    return static_cast<int>(some);
}
WINAPK_GUEST_ABI int memory_write(void* c, const char* buf, int n) {
    auto* m = static_cast<Memory*>(c);
    const size_t for_nul = n > 0 && buf[n - 1] != '\0' ? 1 : 0;  // the text ends with one, its own or ours
    if (m->append) m->offset = m->size;
    const size_t room = m->capacity - m->offset;
    if (static_cast<size_t>(n) + for_nul > room) {
        if (room <= for_nul) return *guest_errno() = kENOSPC, -1;
        n = static_cast<int>(room - for_nul);
    }
    std::memcpy(m->buf + m->offset, buf, static_cast<size_t>(n));
    m->offset += static_cast<size_t>(n);
    if (n > 0 && m->offset >= m->size) {
        if (buf[n - 1] != '\0') m->buf[m->offset] = '\0';
        m->size = m->offset;
    }
    return n;
}
WINAPK_GUEST_ABI int64_t memory_seek(void* c, int64_t offset, int whence) {
    auto* m = static_cast<Memory*>(c);
    const int64_t from = whence == SEEK_SET ? 0 : static_cast<int64_t>(whence == SEEK_CUR ? m->offset : m->size);
    const int64_t to = from + offset;
    const auto end = static_cast<int64_t>(whence == SEEK_END ? m->size : m->capacity);
    if (to < 0 || to > end) return *guest_errno() = kEINVAL, -1;
    m->offset = static_cast<size_t>(to);
    return to;
}
WINAPK_GUEST_ABI int memory_close(void* c) {
    auto* m = static_cast<Memory*>(c);
    if (m->own) std::free(m->buf);
    delete m;
    return 0;
}
WINAPK_GUEST_ABI void* g_fmemopen(void* buf, size_t capacity, const char* mode) {
    int flags;
    if (!parse_mode(mode, &flags)) return nullptr;
    auto* m = new Memory{static_cast<char*>(buf), !buf, capacity, 0, 0, false};
    if (!buf) m->buf = static_cast<char*>(std::calloc(std::max<size_t>(capacity, 1), 1));
    if (!m->buf) return delete m, *guest_errno() = kENOMEM, nullptr;
    if (mode[0] == 'a') {
        m->size = m->offset = strnlen(m->buf, capacity);
        m->append = true;
    } else if (mode[0] == 'r') {
        m->size = capacity;
    } else if (capacity > 0) {
        m->buf[0] = '\0';
    }
    const int access = flags & kOAccMode;
    return g_funopen(m, access == kOWrOnly ? nullptr : memory_read, access == kORdOnly ? nullptr : memory_write,
                     memory_seek, memory_close);
}

// open_memstream and open_wmemstream: the text grows in the guest's heap, `C` its character.
template <class C>
struct GrowingText {
    C* text;
    size_t capacity, at, length;
    C** out;
    size_t* out_size;
    std::string cut;  // of a wide one, the start of a character
    bool room_for(size_t end) {
        if (end < capacity) return true;
        const size_t more = std::max(capacity * 8 / 5, end + 1);
        WINAPK_LIBC(realloc, void*, void*, size_t);
        auto* p = static_cast<C*>(realloc(text, more * sizeof(C)));
        if (!p) return false;
        std::memset(p + capacity, 0, (more - capacity) * sizeof(C));
        *out = text = p;
        capacity = more;
        return true;
    }
    bool add(const C* from, size_t n) {
        if (!room_for(at + n)) return false;
        std::memcpy(text + at, from, n * sizeof(C));
        at += n;
        if (at > length) text[length = at] = 0;
        *out_size = at;
        return true;
    }
};
template <class C>
WINAPK_GUEST_ABI int growing_write(void* c, const char* buf, int n) {
    auto* t = static_cast<GrowingText<C>*>(c);
    if constexpr (sizeof(C) == 1) {
        return t->add(buf, static_cast<size_t>(n)) ? n : -1;
    } else {
        t->cut.append(buf, static_cast<size_t>(n));
        size_t whole = t->cut.size();  // up to a character that is not all here yet
        for (size_t k = 1; k <= 3 && k <= t->cut.size(); ++k) {
            const auto b = static_cast<uint8_t>(t->cut[t->cut.size() - k]);
            if (b < 0x80) break;
            if (b < 0xc0) continue;
            if (k < (b >= 0xf0 ? 4u : b >= 0xe0 ? 3u : 2u)) whole -= k;
            break;
        }
        std::u32string wide;
        if (!utf8_to_wide(t->cut.substr(0, whole), &wide)) return -1;
        t->cut.erase(0, whole);
        return t->add(wide.data(), wide.size()) ? n : -1;
    }
}
template <class C>
WINAPK_GUEST_ABI int64_t growing_seek(void* c, int64_t offset, int whence) {
    auto* t = static_cast<GrowingText<C>*>(c);
    const int64_t from = whence == SEEK_SET ? 0 : static_cast<int64_t>(whence == SEEK_CUR ? t->at : t->length);
    if (from + offset < 0) return *guest_errno() = kEOVERFLOW, -1;
    t->at = static_cast<size_t>(from + offset);
    *t->out_size = std::min(t->at, t->length);
    return static_cast<int64_t>(t->at);
}
template <class C>
WINAPK_GUEST_ABI int growing_close(void* c) {
    delete static_cast<GrowingText<C>*>(c);
    return 0;
}
template <class C>
WINAPK_GUEST_ABI void* g_open_memstream(C** out, size_t* size) {
    if (!out || !size) return *guest_errno() = kEINVAL, nullptr;
    WINAPK_LIBC(calloc, void*, size_t, size_t);
    auto* text = static_cast<C*>(calloc(1024, sizeof(C)));
    if (!text) return nullptr;
    *out = text;
    *size = 0;
    auto* s = static_cast<Stream*>(g_funopen(new GrowingText<C>{text, 1024, 0, 0, out, size, {}}, nullptr,
                                             growing_write<C>, growing_seek<C>, growing_close<C>));
    s->wide = sizeof(C) == 1 ? -1 : 1;
    return s;
}

// ---- popen, system ---------------------------------------------------------------------------------
//
// Bionic runs the command with /system/bin/sh -c, in a child it vforks. There
// is no Android shell on Windows to run, and running the command with cmd.exe
// would be a different language, so it goes the way it goes on a device
// whose exec of the shell fails: the child exits 127. popen still hands back
// its stream, which reads end-of-file (or takes writes nobody reads), and
// pclose, or fclose as in Bionic, returns that exit status, 127 << 8.
// system(NULL), "is there a shell", is 1 in Bionic whatever the device has.
constexpr int kNoShellStatus = 127 << 8;

void report_command(const char* fn, const char* command) {
    static std::atomic<int> reported{0};
    if (reported.fetch_add(1) >= 20) return;  // a guest polling a command must not flood the log
    std::fprintf(stderr, "[win.apk] %s(\"%s\"): there is no /system/bin/sh on Windows; the command exits 127\n", fn,
                 command ? command : "");
    std::fflush(stderr);
}

WINAPK_GUEST_ABI void* g_popen(const char* command, const char* mode) {
    // Both ways with a '+', reading with an 'r' anywhere, else writing.
    report_command("popen", command);
    const char* open_mode = std::strchr(mode, '+') ? "r+" : std::strchr(mode, 'r') ? "r" : "w";
    auto* s = static_cast<Stream*>(g_fopen("/dev/null", open_mode));
    if (s) s->child_status = kNoShellStatus;
    return s;
}
WINAPK_GUEST_ABI int g_system(const char* command) {
    if (!command) return 1;
    report_command("system", command);
    return kNoShellStatus;
}

// ---- reading and writing ----------------------------------------------------------------------------

WINAPK_GUEST_ABI size_t g_fread(void* buf, size_t size, size_t count, void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    size_t total;
    if (__builtin_mul_overflow(size, count, &total)) return *guest_errno() = kEOVERFLOW, s->error = true, 0;
    if (total == 0) return 0;
    if (s->wide == 0) s->wide = -1;
    make_buffer(s);
    auto* to = static_cast<uint8_t*>(buf);
    size_t left = total;
    while (left > 0) {
        while (left > 0 && !s->back.empty()) {
            *to++ = s->back.back();
            s->back.pop_back();
            --left;
        }
        const size_t some = std::min(left, s->ahead);
        std::memcpy(to, s->at, some);
        s->at += some, s->ahead -= some;
        to += some, left -= some;
        if (left == 0) break;
        if (left < s->size || !s->reading) {  // through the buffer, or not reading yet
            if (!stream_refill(s)) break;
            continue;
        }
        const auto some_of_it = static_cast<int>(std::min<size_t>(left, INT_MAX));
        const int got = s->read(s->cookie, reinterpret_cast<char*>(to), some_of_it);
        if (got <= 0) {
            (got == 0 ? s->eof : s->error) = true;
            break;
        }
        to += got, left -= static_cast<size_t>(got);
    }
    return (total - left) / size;
}
WINAPK_GUEST_ABI size_t g_fwrite(const void* buf, size_t size, size_t count, void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    size_t total;
    if (__builtin_mul_overflow(size, count, &total)) return *guest_errno() = kEOVERFLOW, s->error = true, 0;
    if (total == 0) return 0;
    if (s->wide == 0) s->wide = -1;
    const size_t done = put(s, static_cast<const uint8_t*>(buf), total);
    return done == total ? count : done / size;
}
WINAPK_GUEST_ABI int g_fputs(const char* text, void* f) {
    const size_t n = std::strlen(text);
    return file_write(f, text, n) == n ? 0 : EOF;
}
WINAPK_GUEST_ABI int g_fputc(int c, void* f) {
    const auto b = static_cast<uint8_t>(c);
    return file_write(f, reinterpret_cast<const char*>(&b), 1) == 1 ? b : EOF;
}
WINAPK_GUEST_ABI int g_putchar(int c) { return g_fputc(c, g_stdout_var); }

WINAPK_GUEST_ABI int g_fgetc(void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = -1;
    return stream_get(s);
}
WINAPK_GUEST_ABI int g_getchar() { return g_fgetc(g_stdin_var); }
WINAPK_GUEST_ABI int g_ungetc(int c, void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    return stream_unget(s, c);
}

// The stream's bytes up to and with `delim`, `most` of them, to `take(bytes, how many)`; how many in all.
template <class Take>
size_t take_until(Stream* s, int delim, size_t most, Take take) {
    size_t total = 0;
    while (total < most) {
        uint8_t one;
        const uint8_t* from = &one;
        size_t n = 1;
        if (!s->back.empty()) {
            one = static_cast<uint8_t>(stream_get(s));
        } else {
            if (s->ahead == 0 && !stream_refill(s)) break;
            if (!s->back.empty()) continue;
            from = s->at;
            n = std::min(s->ahead, most - total);
            const auto* end = static_cast<const uint8_t*>(std::memchr(from, delim, n));
            if (end) n = static_cast<size_t>(end - from) + 1;
            s->at += n, s->ahead -= n;
        }
        if (!take(from, n)) return 0;
        total += n;
        if (from[n - 1] == static_cast<uint8_t>(delim)) break;
    }
    return total;
}
WINAPK_GUEST_ABI char* g_fgets(char* buf, int n, void* f) {
    if (n <= 0) return *guest_errno() = kEINVAL, nullptr;
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = -1;
    char* to = buf;
    const size_t got = take_until(s, '\n', static_cast<size_t>(n - 1), [&to](const uint8_t* from, size_t count) {
        std::memcpy(to, from, count);
        to += count;
        return true;
    });
    if (got == 0 && n > 1) return nullptr;
    *to = '\0';
    return buf;
}
WINAPK_GUEST_ABI char* g_gets(char* buf) {
    char* line = g_fgets(buf, INT_MAX, g_stdin_var);
    if (line) line[std::strcspn(line, "\n")] = '\0';
    return line;
}
// getline / getdelim: *line grows in the guest's heap.
WINAPK_GUEST_ABI int64_t g_getdelim(char** line, size_t* capacity, int delim, void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (!line || !capacity) return *guest_errno() = kEINVAL, s->error = true, -1;
    if (s->wide == 0) s->wide = -1;
    if (!*line) *capacity = 0;
    size_t used = 0;
    bool failed = false;
    take_until(s, delim, SIZE_MAX, [&](const uint8_t* from, size_t count) {
        if (used + count + 1 > *capacity) {
            WINAPK_LIBC(realloc, void*, void*, size_t);
            const size_t grown = std::max(used + count + 1, std::max<size_t>(*capacity * 2, 128));
            auto* p = static_cast<char*>(realloc(*line, grown));
            if (!p) return failed = s->error = true, false;
            *line = p;
            *capacity = grown;
        }
        std::memcpy(*line + used, from, count);
        used += count;
        return true;
    });
    if (used == 0 || failed) return -1;
    (*line)[used] = '\0';
    return static_cast<int64_t>(used);
}
WINAPK_GUEST_ABI int64_t g_getline(char** line, size_t* capacity, void* f) {
    return g_getdelim(line, capacity, '\n', f);
}
// BSD's: the line where the stream keeps it, not terminated, until the next call on the stream.
WINAPK_GUEST_ABI char* g_fgetln(void* f, size_t* length) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    s->line.clear();
    *length = take_until(s, '\n', SIZE_MAX, [s](const uint8_t* from, size_t count) {
        s->line.append(reinterpret_cast<const char*>(from), count);
        return true;
    });
    return *length ? s->line.data() : nullptr;
}

// ---- wide characters: UTF-8 in the stream, 32 bits in memory -------------------------------------------

// A character's UTF-8 bytes into b (four at most): how many, 0 for a value that is no character.
int utf8_bytes(uint32_t wc, char* b) {
    if (wc < 0x80) return b[0] = static_cast<char>(wc), 1;
    const int n = wc < 0x800 ? 2 : wc < 0x10000 ? 3 : wc < 0x110000 ? 4 : 0;
    for (int k = n - 1; k > 0; --k, wc >>= 6) b[k] = static_cast<char>(0x80 | (wc & 0x3f));
    if (n) b[0] = static_cast<char>((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | wc);
    return n;
}
WINAPK_GUEST_ABI uint32_t g_fgetwc(void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = 1;
    return stream_get_wide(s);
}
WINAPK_GUEST_ABI uint32_t g_ungetwc(uint32_t wc, void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = 1;
    return stream_unget_wide(s, wc) ? wc : kWEOF;
}
WINAPK_GUEST_ABI uint32_t g_fputwc(uint32_t wc, void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = 1;
    char b[4];
    const auto n = static_cast<size_t>(utf8_bytes(wc, b));
    if (n == 0) return *guest_errno() = kEILSEQ, s->error = true, kWEOF;
    return put(s, reinterpret_cast<const uint8_t*>(b), n) == n ? wc : kWEOF;
}
WINAPK_GUEST_ABI uint32_t g_getwchar() { return g_fgetwc(g_stdin_var); }
WINAPK_GUEST_ABI uint32_t g_putwchar(uint32_t wc) { return g_fputwc(wc, g_stdout_var); }
// The line with its newline, as fgets; null at the end of the file with nothing read, or for bad UTF-8.
WINAPK_GUEST_ABI uint32_t* g_fgetws(uint32_t* buf, int n, void* f) {
    if (n <= 0) return *guest_errno() = kEINVAL, nullptr;
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = 1;
    uint32_t* to = buf;
    while (--n) {
        const uint32_t wc = stream_get_wide(s);
        if (wc == kWEOF) {
            if (to == buf || !s->eof) return nullptr;
            break;
        }
        *to++ = wc;
        if (wc == '\n') break;
    }
    *to = 0;
    return buf;
}
WINAPK_GUEST_ABI int g_fputws(const uint32_t* text, void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    for (; *text; ++text) {
        if (g_fputwc(*text, f) == kWEOF) return -1;
    }
    return 0;
}
WINAPK_GUEST_ABI int g_fwide(void* f, int mode) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0 && mode != 0) s->wide = mode > 0 ? 1 : -1;
    return s->wide;
}

// ---- where, what and how ------------------------------------------------------------------------------

int flush_all() {
    int result = 0;
    each_stream([&result](Stream* s) {
        StreamLock hold(s);
        if (!flush(s)) result = EOF;
    });
    return result;
}
WINAPK_GUEST_ABI int g_fflush(void* f) {
    if (!f) return flush_all();
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (!s->can_write) return *guest_errno() = kEBADF, EOF;
    return flush(s) ? 0 : EOF;
}
WINAPK_GUEST_ABI int g_fseek(void* f, int64_t offset, int whence) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    return seek_to(s, offset, whence);
}
WINAPK_GUEST_ABI int64_t g_ftell(void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    return tell(s);
}
WINAPK_GUEST_ABI void g_rewind(void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    seek_to(s, 0, SEEK_SET);
    s->eof = s->error = false;
}
// Bionic's fpos_t is the stream's offset (an off64_t on LP64).
WINAPK_GUEST_ABI int g_fgetpos(void* f, int64_t* pos) { return (*pos = g_ftell(f)) < 0 ? -1 : 0; }
WINAPK_GUEST_ABI int g_fsetpos(void* f, const int64_t* pos) { return g_fseek(f, *pos, SEEK_SET); }
WINAPK_GUEST_ABI int g_feof(void* f) { return stream_of(f)->eof; }
WINAPK_GUEST_ABI int g_ferror(void* f) { return stream_of(f)->error; }
WINAPK_GUEST_ABI void g_clearerr(void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    s->eof = s->error = false;
}
WINAPK_GUEST_ABI int g_fileno(void* f) {
    const Stream* s = stream_of(f);
    return s->fd < 0 ? *guest_errno() = kEBADF, -1 : s->fd;
}
WINAPK_GUEST_ABI int g_setvbuf(void* f, char* buf, int mode, size_t n) {
    if (mode < 0 || mode > 2) return EOF;
    Stream* s = stream_of(f);
    StreamLock hold(s);
    flush(s);
    s->back.clear();
    s->eof = false;
    drop_buffer(s);
    s->buffering = mode == 2 ? Stream::kNone : mode == 1 ? Stream::kLine : Stream::kFull;
    if (mode == 2 || !buf || n == 0) {
        if (mode != 2 && n > 0 && !buf) {
            s->base = static_cast<uint8_t*>(std::malloc(n));
            if (s->base) s->size = n, s->own_buffer = true, s->at = s->base;
        }
        return 0;
    }
    s->base = s->at = reinterpret_cast<uint8_t*>(buf);
    s->size = n;
    return 0;
}
WINAPK_GUEST_ABI void g_setbuf(void* f, char* buf) { g_setvbuf(f, buf, buf ? 0 : 2, 1024); }  // BUFSIZ
WINAPK_GUEST_ABI void g_setbuffer(void* f, char* buf, int size) {
    g_setvbuf(f, buf, buf ? 0 : 2, static_cast<size_t>(size));
}
WINAPK_GUEST_ABI int g_setlinebuf(void* f) { return g_setvbuf(f, nullptr, 1, 0); }

WINAPK_GUEST_ABI void g_flockfile(void* f) { EnterCriticalSection(&stream_of(f)->lock); }
WINAPK_GUEST_ABI void g_funlockfile(void* f) { LeaveCriticalSection(&stream_of(f)->lock); }
WINAPK_GUEST_ABI int g_ftrylockfile(void* f) { return TryEnterCriticalSection(&stream_of(f)->lock) ? 0 : -1; }

WINAPK_GUEST_ABI void g_perror(const char* text) {
    const std::string line =
        (text && *text ? std::string(text) + ": " : std::string()) + errno_text(*guest_errno()) + "\n";
    file_write(g_stderr_var, line.data(), line.size());
}

// ---- <stdio_ext.h> --------------------------------------------------------------------------------------

WINAPK_GUEST_ABI size_t g_fbufsize(void* f) { return stream_of(f)->size; }
WINAPK_GUEST_ABI int g_freadable(void* f) { return stream_of(f)->can_read; }
WINAPK_GUEST_ABI int g_fwritable(void* f) { return stream_of(f)->can_write; }
WINAPK_GUEST_ABI int g_freading(void* f) { return stream_of(f)->reading; }
WINAPK_GUEST_ABI int g_fwriting(void* f) { return stream_of(f)->writing; }
WINAPK_GUEST_ABI int g_flbf(void* f) { return stream_of(f)->buffering == Stream::kLine; }
WINAPK_GUEST_ABI size_t g_fpending(void* f) { return pending(stream_of(f)); }
WINAPK_GUEST_ABI size_t g_freadahead(void* f) { return stream_of(f)->ahead + stream_of(f)->back.size(); }
WINAPK_GUEST_ABI void g_flushlbf() { flush_all(); }
WINAPK_GUEST_ABI void g_fseterr(void* f) { stream_of(f)->error = true; }
WINAPK_GUEST_ABI int g_fpurge(void* f) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    s->back.clear();
    s->ahead = 0;
    s->at = s->base;
    return 0;
}
WINAPK_GUEST_ABI int g_fsetlocking(void* f, int type) {
    Stream* s = stream_of(f);
    const int before = s->caller_locks ? 2 : 1;     // FSETLOCKING_BYCALLER, FSETLOCKING_INTERNAL
    if (type != 0) s->caller_locks = type == 2;  // FSETLOCKING_QUERY
    return before;
}

// ---- FORTIFY ---------------------------------------------------------------------------------------------

WINAPK_GUEST_ABI char* g_fgets_chk(char* buf, int n, void* f, size_t size) {
    if (n < 0 || static_cast<size_t>(n) > size) fortify("fgets: prevented buffer overflow");
    return g_fgets(buf, n, f);
}
bool fits_fortify(size_t size, size_t count, size_t room) { return count == 0 || size <= room / count; }
WINAPK_GUEST_ABI size_t g_fread_chk(void* buf, size_t size, size_t count, void* f, size_t room) {
    if (!fits_fortify(size, count, room)) fortify("fread: prevented buffer overflow");
    return g_fread(buf, size, count, f);
}
WINAPK_GUEST_ABI size_t g_fwrite_chk(const void* buf, size_t size, size_t count, void* f, size_t room) {
    if (!fits_fortify(size, count, room)) fortify("fwrite: prevented buffer over-read");
    return g_fwrite(buf, size, count, f);
}

// ---- <mntent.h> -------------------------------------------------------------------------------------------

// The mount table's entries (Bionic's libc/bionic/mntent.cpp): setmntent is fopen, endmntent
// fclose and always 1, and an entry is a line "fsname dir type opts freq passno" cut up where it
// lies in the buffer. Bionic's LP64 struct mntent.
struct GuestMntent {
    char* mnt_fsname;
    char* mnt_dir;
    char* mnt_type;
    char* mnt_opts;
    int mnt_freq;
    int mnt_passno;
};
WINAPK_GUEST_ABI GuestMntent* g_getmntent_r(void* f, GuestMntent* e, char* buf, int buf_len) {
    std::memset(e, 0, sizeof(*e));
    while (g_fgets(buf, buf_len, f) != nullptr) {
        int fsname0, fsname1, dir0, dir1, type0, type1, opts0, opts1;
        if (std::sscanf(buf, " %n%*s%n %n%*s%n %n%*s%n %n%*s%n %d %d", &fsname0, &fsname1, &dir0, &dir1, &type0,
                        &type1, &opts0, &opts1, &e->mnt_freq, &e->mnt_passno) == 2) {
            e->mnt_fsname = &buf[fsname0];
            buf[fsname1] = '\0';
            e->mnt_dir = &buf[dir0];
            buf[dir1] = '\0';
            e->mnt_type = &buf[type0];
            buf[type1] = '\0';
            e->mnt_opts = &buf[opts0];
            buf[opts1] = '\0';
            return e;
        }
    }
    return nullptr;
}
WINAPK_GUEST_ABI GuestMntent* g_getmntent(void* f) {
    thread_local GuestMntent entry;
    thread_local char strings[1024];  // BUFSIZ on Android
    return g_getmntent_r(f, &entry, strings, sizeof strings);
}
WINAPK_GUEST_ABI int g_endmntent(void* f) {
    if (f) g_fclose(f);
    return 1;
}
WINAPK_GUEST_ABI char* g_hasmntopt(const GuestMntent* mnt, const char* opt) {
    char* token = mnt->mnt_opts;
    char* const end = mnt->mnt_opts + std::strlen(mnt->mnt_opts);
    const size_t opt_len = std::strlen(opt);
    while (token) {
        char* const token_end = token + opt_len;
        if (token_end > end) break;
        if (std::memcmp(token, opt, opt_len) == 0 &&
            (*token_end == '\0' || *token_end == ',' || *token_end == '=')) {
            return token;
        }
        token = std::strchr(token, ',');
        if (token) token++;
    }
    return nullptr;
}

const ShimSymbol kSymbols[] = {
    {"__sF", g_sF},
    {"stdin", &g_stdin_var},
    {"stdout", &g_stdout_var},
    {"stderr", &g_stderr_var},
    WINAPK_SHIM("funopen", g_funopen),
    WINAPK_SHIM("funopen64", g_funopen),  // the seek callback, which is not called, is all that differs
    WINAPK_SHIM("fmemopen", g_fmemopen),
    WINAPK_SHIM("open_memstream", g_open_memstream<char>),
    WINAPK_SHIM("fopen", g_fopen),
    WINAPK_SHIM("fopen64", g_fopen),
    WINAPK_SHIM("fdopen", g_fdopen),
    WINAPK_SHIM("freopen", g_freopen),
    WINAPK_SHIM("fclose", g_fclose),
    WINAPK_SHIM("pclose", g_fclose),
    WINAPK_SHIM("popen", g_popen),
    WINAPK_SHIM("system", g_system),
    WINAPK_SHIM("fread", g_fread),
    WINAPK_SHIM("fwrite", g_fwrite),
    WINAPK_SHIM("fputs", g_fputs),
    WINAPK_SHIM("fputc", g_fputc),
    WINAPK_SHIM("putc", g_fputc),
    WINAPK_SHIM("putchar", g_putchar),
    WINAPK_SHIM("fgets", g_fgets),
    WINAPK_SHIM("setmntent", g_fopen),
    WINAPK_SHIM("getmntent", g_getmntent),
    WINAPK_SHIM("getmntent_r", g_getmntent_r),
    WINAPK_SHIM("endmntent", g_endmntent),
    WINAPK_SHIM("hasmntopt", g_hasmntopt),
    WINAPK_SHIM("__fgets_chk", g_fgets_chk),
    WINAPK_SHIM("__fread_chk", g_fread_chk),
    WINAPK_SHIM("__fwrite_chk", g_fwrite_chk),
    WINAPK_SHIM("fgetc", g_fgetc),
    WINAPK_SHIM("getc", g_fgetc),
    WINAPK_SHIM("ungetc", g_ungetc),
    WINAPK_SHIM("fgetwc", g_fgetwc),
    WINAPK_SHIM("getwc", g_fgetwc),
    WINAPK_SHIM("ungetwc", g_ungetwc),
    WINAPK_SHIM("fputwc", g_fputwc),
    WINAPK_SHIM("getwchar", g_getwchar),
    WINAPK_SHIM("putwchar", g_putwchar),
    WINAPK_SHIM("fgetws", g_fgetws),
    WINAPK_SHIM("putwc", g_fputwc),
    WINAPK_SHIM("fputws", g_fputws),
    WINAPK_SHIM("fgetpos", g_fgetpos),
    WINAPK_SHIM("fgetpos64", g_fgetpos),
    WINAPK_SHIM("fsetpos", g_fsetpos),
    WINAPK_SHIM("fsetpos64", g_fsetpos),
    WINAPK_SHIM("freopen64", g_freopen),
    WINAPK_SHIM("flockfile", g_flockfile),
    WINAPK_SHIM("ftrylockfile", g_ftrylockfile),
    WINAPK_SHIM("gets", g_gets),
    WINAPK_SHIM("funlockfile", g_funlockfile),
    WINAPK_SHIM("fflush", g_fflush),
    WINAPK_SHIM("fseek", g_fseek),
    WINAPK_SHIM("fseeko", g_fseek),
    WINAPK_SHIM("fseeko64", g_fseek),
    WINAPK_SHIM("ftell", g_ftell),
    WINAPK_SHIM("ftello", g_ftell),
    WINAPK_SHIM("ftello64", g_ftell),
    WINAPK_SHIM("rewind", g_rewind),
    WINAPK_SHIM("feof", g_feof),
    WINAPK_SHIM("ferror", g_ferror),
    WINAPK_SHIM("clearerr", g_clearerr),
    WINAPK_SHIM("fileno", g_fileno),
    WINAPK_SHIM("setvbuf", g_setvbuf),
    WINAPK_SHIM("setbuf", g_setbuf),
    WINAPK_SHIM("setbuffer", g_setbuffer),
    WINAPK_SHIM("setlinebuf", g_setlinebuf),
    WINAPK_SHIM("tmpfile", g_tmpfile),
    WINAPK_SHIM("tmpfile64", g_tmpfile),
    WINAPK_SHIM("getc_unlocked", g_fgetc),
    WINAPK_SHIM("fgetc_unlocked", g_fgetc),
    WINAPK_SHIM("getchar", g_getchar),
    WINAPK_SHIM("getchar_unlocked", g_getchar),
    WINAPK_SHIM("putc_unlocked", g_fputc),
    WINAPK_SHIM("fputc_unlocked", g_fputc),
    WINAPK_SHIM("putchar_unlocked", g_putchar),
    WINAPK_SHIM("fread_unlocked", g_fread),
    WINAPK_SHIM("fwrite_unlocked", g_fwrite),
    WINAPK_SHIM("fputs_unlocked", g_fputs),
    WINAPK_SHIM("fgets_unlocked", g_fgets),
    WINAPK_SHIM("feof_unlocked", g_feof),
    WINAPK_SHIM("ferror_unlocked", g_ferror),
    WINAPK_SHIM("clearerr_unlocked", g_clearerr),
    WINAPK_SHIM("fflush_unlocked", g_fflush),
    WINAPK_SHIM("fileno_unlocked", g_fileno),
    WINAPK_SHIM("perror", g_perror),
    WINAPK_SHIM("getdelim", g_getdelim),
    WINAPK_SHIM("getline", g_getline),
    WINAPK_SHIM("__fbufsize", g_fbufsize),
    WINAPK_SHIM("__freadable", g_freadable),
    WINAPK_SHIM("__fwritable", g_fwritable),
    WINAPK_SHIM("__freading", g_freading),
    WINAPK_SHIM("__fwriting", g_fwriting),
    WINAPK_SHIM("__flbf", g_flbf),
    WINAPK_SHIM("__fpending", g_fpending),
    WINAPK_SHIM("__freadahead", g_freadahead),
    WINAPK_SHIM("_flushlbf", g_flushlbf),
    WINAPK_SHIM("__fseterr", g_fseterr),
    WINAPK_SHIM("__fpurge", g_fpurge),
    WINAPK_SHIM("fpurge", g_fpurge),
    WINAPK_SHIM("__fsetlocking", g_fsetlocking),
    WINAPK_SHIM("fgetln", g_fgetln),
    WINAPK_SHIM("fwide", g_fwide),
    WINAPK_SHIM("open_wmemstream", g_open_memstream<char32_t>),
};

}  // namespace

// ---- for the rest of the shim -------------------------------------------------------------------------------

Stream::Stream() { InitializeCriticalSection(&lock); }
Stream::~Stream() {
    if (own_buffer) std::free(base);
    DeleteCriticalSection(&lock);
}

Stream* stream_of(void* f) {
    const auto* p = static_cast<const char*>(f);
    if (p >= g_sF && p < g_sF + sizeof(g_sF)) return std_stream(static_cast<int>((p - g_sF) / 152));
    if (!f) fortify("a null FILE*");  // as Bionic's CHECK_FP
    return static_cast<Stream*>(f);
}

bool stream_refill(Stream* s) {
    s->ahead = 0;
    if (!s->reading) {
        if (!s->can_read) return *guest_errno() = kEBADF, s->error = true, false;
        if (s->writing && !flush(s)) return false;
        s->writing = false;
        s->reading = true;
    }
    make_buffer(s);
    // Before a read that may wait for a person: the prompt they are shown.
    if (s->buffering != Stream::kFull) {
        each_stream([s](Stream* other) {
            if (other == s || other->buffering != Stream::kLine || !other->writing) return;
            StreamLock hold(other);
            flush(other);
        });
    }
    s->at = s->base;
    const int got = s->read(s->cookie, reinterpret_cast<char*>(s->base), static_cast<int>(s->size));
    if (got <= 0) return (got == 0 ? s->eof : s->error) = true, false;
    s->ahead = static_cast<size_t>(got);
    return true;
}

int stream_unget(Stream* s, int c) {
    if (c == EOF) return EOF;
    if (!s->reading) {
        if (!s->can_read) return EOF;
        if (s->writing && !flush(s)) return EOF;
        s->writing = false;
        s->reading = true;
    }
    s->eof = false;
    s->back.push_back(static_cast<uint8_t>(c));
    return static_cast<uint8_t>(c);
}

uint32_t stream_get_wide(Stream* s) {
    const int c = stream_get(s);
    if (c < 0) return kWEOF;
    const int n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xe ? 3 : (c >> 3) == 0x1e ? 4 : 0;
    const auto bad = [s] { return *guest_errno() = kEILSEQ, s->error = true, kWEOF; };
    if (n == 0) return bad();
    uint32_t wc = n == 1 ? static_cast<uint32_t>(c) : static_cast<uint32_t>(c) & (0xffu >> (n + 1));
    for (int k = 1; k < n; ++k) {
        const int next = stream_get(s);
        if (next < 0 || (next & 0xc0) != 0x80) return bad();
        wc = wc << 6 | static_cast<uint32_t>(next & 0x3f);
    }
    return wc;
}
bool stream_unget_wide(Stream* s, uint32_t wc) {
    if (wc == kWEOF) return false;
    char b[4];
    const int n = utf8_bytes(wc, b);
    if (n == 0) return *guest_errno() = kEILSEQ, false;
    for (int k = n - 1; k >= 0; --k) {
        if (stream_unget(s, static_cast<uint8_t>(b[k])) == EOF) return false;
    }
    return true;
}
void stream_over(Stream* s, const char* text, size_t n) {
    s->open = s->can_read = s->reading = s->caller_locks = true;  // no other thread has it
    s->base = s->at = reinterpret_cast<uint8_t*>(const_cast<char*>(text));
    s->ahead = n;
    s->read = [](void*, char*, int) WINAPK_GUEST_ABI -> int { return 0; };
}

size_t file_write(void* f, const char* data, size_t n) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = -1;
    // A stream that cannot be written says so for no bytes too, as vfprintf's cantwrite does.
    if (n == 0) return begin_write(s) ? 0 : SIZE_MAX;
    return put(s, reinterpret_cast<const uint8_t*>(data), n);
}
void* guest_stdin() { return g_stdin_var; }
void* guest_stdout() { return g_stdout_var; }
void* guest_stderr() { return g_stderr_var; }

// exit()'s: with no locks, as a thread that will never run again may hold one.
void flush_streams_at_exit() {
    each_stream([](Stream* s) { flush(s); });
}

ShimTable streams_symbols() { return WINAPK_SHIM_TABLE(kSymbols); }

}  // namespace winapk::bionic
