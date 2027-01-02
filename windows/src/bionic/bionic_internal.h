// bionic_internal.h -- shared pieces of the Windows Bionic shim (src/bionic/).
//
// The shim is Android's libc, libm, libdl and liblog for x86_64 guest code, on
// the Windows CRT and Win32. Each module (string.cpp, printf.cpp, ...) exports
// one table of names; mini_bionic_resolve looks a name up in all of them.
// Every function a guest can call is WINAPK_GUEST_ABI (System V), and every
// value that crosses the boundary uses Bionic's layout and Linux's numbers.
// Upstream's runtime/translator/src/bionic_shim.cpp is the behavioural
// reference for each function.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "winapk/guest_abi.h"

struct _EXCEPTION_POINTERS;  // <windows.h>'s EXCEPTION_POINTERS

namespace winapk {
struct SysVVaList;   // abi_thunk.h
struct FdTransfer;   // fd_transfer.h
}  // namespace winapk

extern "C" char* tz_tzname[2];  // tzcode's `tzname` (time_zone.cpp)

namespace winapk::bionic {

// Guest C types whose size differs on Windows: Android's `long` is 64 bits
// (LP64), Windows' is 32 (LLP64). Never write `long` in a guest signature.
using glong = int64_t;
using gulong = uint64_t;
// A guest long double (IEEE binary128) as System V passes it: in one SSE register.
typedef long long GuestQuad __attribute__((vector_size(16)));

struct ShimSymbol {
    const char* name;
    void* addr;
};

struct ShimTable {
    const ShimSymbol* symbols;
    size_t count;
};

#define WINAPK_SHIM(name, fn) {name, reinterpret_cast<void*>(&fn)}
#define WINAPK_SHIM_TABLE(array) ShimTable{array, sizeof(array) / sizeof(array[0])}

// The module tables.
ShimTable string_symbols();   // string.cpp: <string.h>, <stdlib.h> conversions, <ctype.h>, _chk
ShimTable printf_symbols();   // printf.cpp: the printf family and liblog's formatted entry points
ShimTable pthread_symbols();  // pthread.cpp: threads, mutexes, conditions, keys, once
ShimTable streams_symbols();  // streams.cpp: FILE, on the descriptor functions
ShimTable scanf_symbols();    // scanf.cpp
ShimTable execinfo_symbols(); // execinfo.cpp
ShimTable stdio_symbols();    // stdio.cpp: FILE, file descriptors, directories, stat
ShimTable setjmp_symbols();   // setjmp.cpp: setjmp and longjmp for x86_64 guests
ShimTable time_zone_symbols();  // time_zone.cpp: localtime, mktime, strftime, on Bionic's tzcode
ShimTable misc_symbols();     // misc.cpp: time, sysconf, system properties, environment, math
ShimTable timer_symbols();    // timers.cpp: alarm, setitimer, POSIX timers
ShimTable signal_symbols();   // signal.cpp: sigaction, sigaltstack, masks, delivery of faults and self-sent signals
ShimTable fd_symbols();       // fd.cpp: pipe, eventfd, poll, select, epoll
ShimTable socket_symbols();   // socket.cpp: BSD sockets on Winsock, getaddrinfo, inet_*
ShimTable resolver_symbols();  // resolver.cpp: <resolv.h>, <arpa/nameser.h>, android_res_*
ShimTable looper_symbols();   // looper.cpp: the NDK's ALooper
ShimTable process_symbols();  // process.cpp: posix_spawn, the exec family, waitpid on child processes
ShimTable locale_symbols();   // locale.cpp: <locale.h>, UTF-8 conversion, <wctype.h>, more <wchar.h>
ShimTable inotify_symbols();  // inotify.cpp: watching directories and files for changes
ShimTable derived_symbols();  // derived.cpp: the calls Bionic makes out of other calls (warn, sighold, lockf, ...)
ShimTable zlib_symbols();     // zlib.cpp: libz.so, on the host's zlib
void* icu_resolve(const char* name);  // icu.cpp: libicuuc.so and libicui18n.so, on Windows' icu.dll, loaded when asked

// ---- errno ------------------------------------------------------------------

// The guest's errno (`*__errno()`), per thread, in Linux numbering.
int* guest_errno();

// time_zone.cpp. Bionic's struct tm: the C library's 9 ints, then two members of its own.
struct GuestTm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    int64_t tm_gmtoff;
    const char* tm_zone;
};
WINAPK_GUEST_ABI GuestTm* g_localtime_r(const int64_t* t, GuestTm* out);
WINAPK_GUEST_ABI size_t g_strftime(char* s, size_t n, const char* format, const GuestTm* t);
WINAPK_GUEST_ABI void g_tzset();
extern glong g_timezone;  // seconds west of UTC
const std::string& device_time_zone();  // Windows' zone as persist.sys.timezone has it, "Asia/Jerusalem"
std::wstring tzdata_dir();              // the folder of Android's zone file
// misc.cpp: a system property's value, "" when unset.
std::string property_value(const char* name);

// misc.cpp: what android_get_application_target_sdk_version answers from now on.
void set_application_target_sdk(int version);

// resolver.cpp: ns_msg_getflag of an arm64 guest, whose ns_msg comes by pointer; and a test's own name servers
// (sockaddr_storage each) in place of the network's.
int resolver_message_flag(const void* msg, int flag);
void resolver_set_test_servers(const void* sockaddrs, size_t count);

// Sets the guest's errno from a UCRT errno value, translated to Linux's.
void set_errno_from_crt(int crt_errno);
// strtold for guest code (string.cpp): the value as the binary128 Android's long double is.
long double guest_quad_to_ld(GuestQuad q);  // misc.cpp
GuestQuad guest_strtold(const char* s, char** end);
// strtoll and strtoull as the guest has them (C23's "0b", a lone "0x"), for the wide forms.
long long guest_strtoll(const char* s, char** end, int base);
unsigned long long guest_strtoull(const char* s, char** end, int base);
// Sets the guest's errno from a Win32 error code.
void set_errno_from_win32(unsigned long win32_error);
// Linux's number for a UCRT errno value.
int linux_errno(int crt_errno);

// Linux errno values the shim sets directly.
constexpr int kEPERM = 1, kENOENT = 2, kEINTR = 4, kEIO = 5, kEBADF = 9, kEAGAIN = 11, kENOMEM = 12,
              kEACCES = 13, kEFAULT = 14, kEBUSY = 16, kEEXIST = 17, kENOTDIR = 20, kEISDIR = 21,
              kEINVAL = 22, kEMFILE = 24, kENOSPC = 28, kESPIPE = 29, kERANGE = 34, kEDEADLK = 35,
              kENAMETOOLONG = 36, kENOSYS = 38, kENOTEMPTY = 39, kETIMEDOUT = 110, kENOTSUP = 95, kESRCH = 3,
              kECHILD = 10, kEXDEV = 18, kEMLINK = 31, kEOVERFLOW = 75, kEILSEQ = 84;

// ---- guest_heap.cpp: WINAPK_GUEST_HEAP=guard ---------------------------------------

// Guard mode, a diagnostic for heap corruption: every guest block on pages of
// its own, ending at a page that is never committed, so a write past it faults
// where it happens; freed blocks are never reused; free() reports a double
// free or a pointer that is not a block's start, with who allocated and freed.
bool guard_heap_on();
bool guard_heap_owns(const void* p);
void* guard_heap_alloc(size_t n, size_t align, uint64_t by);
void guard_heap_free(void* p, uint64_t by);
void* guard_heap_realloc(void* p, size_t n, uint64_t by);
size_t guard_heap_size(const void* p);  // the block's size; 0 when p is no live block's start
void guard_heap_note_fault(::_EXCEPTION_POINTERS* e);
// The guest code that called the shim function whose return address is `ret`:
// `ret` itself for x86_64 guest code, the arm64 caller's x30 otherwise.
uint64_t guest_caller(void* ret);

// ---- shared between modules ---------------------------------------------------

// signal.cpp: sends `sig` to the thread with Windows id `tid` (0: the calling
// thread) the way tgkill does: delivered now if it is this thread, injected
// into the other one otherwise. Returns 0 or a Linux errno.
// `info`, when given, is what its siginfo_t says beside the signal (a plain kill's otherwise).
struct SignalInfo {
    int32_t code;    // si_code
    int32_t timer;   // the POSIX timer's id (timers.cpp), for kSiTimer
    uint64_t value;  // si_value
};
constexpr int kSiKernel = 0x80, kSiQueue = -1;  // si_code: sent by the kernel; sigqueue()
int signal_send(uint32_t tid, int sig, const SignalInfo* info = nullptr);
// The same to the whole process: to thread `first` unless it blocks the signal, else to one that
// waits for it or does not block it; with none, it stays pending until a thread unblocks it.
int signal_send_process(int sig, const SignalInfo* info, uint32_t first);
// What a signalfd reads (fd.cpp): the signals of `set` pending for the calling thread or the process,
// and the lowest of them taken, as sigwait takes one (0 when there is none). A signal that becomes
// pending calls fd_notify() once a signalfd was made.
struct TakenSignal {
    int sig;
    int32_t code, pid, uid, timer, overrun;
    uint64_t value;
};
uint64_t signals_pending(uint64_t set);
int signal_take(uint64_t set, TakenSignal* out);
void signal_fds_exist();
// timers.cpp: a POSIX timer's signal is being delivered (or was ignored). Returns how many more
// times the timer expired since it was sent.
int timer_signal_taken(int timer);
// fd.cpp: a CLOCK_* clock's time, in nanoseconds.
int64_t clock_now_ns(int clock);
// pthread.cpp: pthread_create, for a guest thread the shim starts itself; always detached. Its Windows
// id in `tid`. Returns 0 or a Linux errno.
int start_guest_thread(void* (WINAPK_GUEST_ABI* start)(void*), void* arg, const void* attr, const char* name,
                       uint32_t* tid);
// The calling thread's blocked set, for sigsetjmp/siglongjmp (setjmp.cpp).
uint64_t signal_mask_of_current_thread();
void signal_set_mask_of_current_thread(uint64_t mask);
// Faults of arm64 code that its engine finds (src/arm64/), for the app's handler of the signal. True when
// the handler had the guest go on elsewhere, which the registers are then set for; false when it is for
// the caller to try again, or no handler takes it.
//   signal_deliver_access_fault: the load or store fault_handler gave up, or, given an address and what
//   the access was (Windows' 0 read, 1 write, 8 execute), that one;
//   signal_deliver_arm64_trap: a BRK (SIGTRAP), or an undefined instruction (SIGILL).
bool signal_deliver_access_fault();
bool signal_deliver_access_fault(uint64_t addr, uint64_t kind);
bool signal_deliver_arm64_trap(bool brk, uint64_t pc);
// The calling thread's own alternate signal stack, as Bionic gives every
// thread one; once per thread, nothing if the guest set its own.
void signal_altstack_for_current_thread();

// A signal sent to a thread that sleeps in the shim (a futex word, a condition variable, a
// semaphore, a descriptor's readiness, a sleep) interrupts the sleep, as Linux interrupts the
// system call: the sender cannot run the handler there (the thread is in Windows' code, where it
// may hold Windows' locks), so it posts the signal to the thread and wakes the wait; the thread
// runs the handler when the wait returns, then the call goes on or fails as Linux's would
// (signal.cpp). While a SignalWaitScope lives, a signal posted to the calling thread wakes the
// wait with WakeByAddressAll(addr), or by calling `wake` when one is given; scopes nest (a handler
// that waits), each putting back the one it replaced.
class SignalWaitScope {
public:
    explicit SignalWaitScope(const void* addr, void (*wake)() = nullptr);
    ~SignalWaitScope();
    SignalWaitScope(const SignalWaitScope&) = delete;
    SignalWaitScope& operator=(const SignalWaitScope&) = delete;
    // A signal is posted already: the caller does not go to sleep.
    bool posted() const;

private:
    void* post_;
    const void* outer_addr_;
    void (*outer_wake_)();
};
// What the signals that interrupted a wait mean for the call (Linux's ERESTARTSYS): none came, or
// each handler that ran had SA_RESTART and the call goes on (a futex wait, sem_wait, a blocking
// read), or one had not and the call fails with EINTR. poll, select, epoll_wait and the sleeps
// fail with EINTR either way; a condition variable's wait returns as a spurious wake.
enum class WaitEnd { kNone, kRestart, kInterrupted };
// Runs the handlers of the signals posted to the calling thread (after a wait, outside its
// SignalWaitScope; also at sched_yield and sigprocmask, where a thread holds nothing of Windows').
WaitEnd signal_take_posted();
// An auto-reset event that a signal posted to the calling thread sets: what a sleep that is not a
// WaitOnAddress (nanosleep's timer) waits on besides its own handle.
void* signal_wait_event();

// pthread.cpp: the Windows thread id behind a guest pthread_t (0 if null).
uint32_t thread_id_of(const void* pthread);

// UTF-8 as Bionic's 32-bit wchar_t text (locale.cpp); false with errno EILSEQ when it is not UTF-8.
bool utf8_to_wide(const std::string& utf8, std::u32string* out);

// strerror's text for a Linux errno value (string.cpp).
const char* errno_text(int linux_errno);

// Write to a guest FILE* (streams.cpp; the bytes written) or to a guest file descriptor (stdio.cpp; -1 with errno
// set on failure).
size_t file_write(void* guest_file, const char* data, size_t n);
int64_t fd_write(int fd, const void* data, size_t n);
// The host path of the file descriptor `fd` has open; false (errno set) for
// a descriptor that is not a file's.
bool host_path_of_fd(int fd, std::wstring* out);
int open_temporary();
// FD_CLOEXEC of a new descriptor (-1, a failed one, passes through) or an old one.
int fd_close_on_exec(int fd, bool on);
bool fd_closes_on_exec(int fd);
// /dev/zero, whose mapping is anonymous memory.
bool fd_is_zero_device(int fd);
// streams.cpp: the guest's own variables, which it may point at a file of its own (stderr = fopen(...)); and what
// exit() writes out of every stream.
void* guest_stdin();
void* guest_stdout();
void* guest_stderr();
void flush_streams_at_exit();

// printf.cpp: what vasprintf makes of a guest format string and va_list.
std::string format_va(const char* fmt, SysVVaList* va);

// paths.cpp: the host path for a guest path (Android's absolute paths are
// mapped under the android root; see paths.cpp).
std::wstring host_path(const char* guest_path);
// The mapping itself, as set_android_root and set_app_data gave it (for a child process, which
// gets the same; process.cpp).
std::wstring android_root();
std::string app_package();
std::wstring app_data_dir();
// The app's uid (set_app_uid): getuid, the owner of its files in stat, signals' sender.
uint32_t app_uid();
// misc.cpp: the guest's `environ` array as it is now.
char** guest_environ();
// process.cpp: kill() of a child this process started: true (and *result) when `pid` is one.
bool child_kill(int pid, int sig, int* result);
// host_path() as a Windows file call takes it: a path that reaches the Win32 limit
// (MAX_PATH) in its long-path form, "\\?\C:\..." (the JDK's pathToNTPath does the
// same for java.io), so an app's deep files open whatever the PC's long-path policy.
// For the file calls only; a path an app is shown comes from host_path().
std::wstring file_path(const char* guest_path);
// Whether host_path() maps `guest_path` as an Android path; a host path it
// leaves as it is.
bool is_android_path(const char* guest_path);
// Android names (UTF-8, '/' between them) as the host stores them, the
// characters Windows forbids in a name as U+F000 + the character, and the
// inverse for one listed name, in place.
std::wstring host_names(const char* android_names, size_t len);
void android_name(wchar_t* host_name);
// The Android path (UTF-8) of a host file under the android root, as the app is
// shown it ("<root>\\data\\app\\...\\base.apk" -> "/data/app/.../base.apk"); empty
// for a file outside it.
std::string android_path_of(const std::wstring& host_file);

// stdio.cpp: /proc/self/maps as native code reads it (the guest libraries, the
// process's program and linker, the app's APKs), for the file Java code opens.
std::string proc_maps_file_text();

// cpuinfo.cpp: when `guest_path` is /proc/cpuinfo or /sys/devices/system/cpu/{possible,
// present,online}, writes this machine's text to `host`, the file host_path() mapped it to,
// once per process (the kernel's files, which Windows has not got).
void refresh_cpu_file(const char* guest_path, const std::wstring& host);
// cpuinfo.cpp: whether this app's primary ABI is arm64-v8a (WINAPK_ARM64_DEVICE, set by the host from
// winapk/primary_abi.h): /proc/cpuinfo is then an arm64 kernel's, as under Android's native bridge, and the
// ABI lists name arm64-v8a alone.
bool arm64_device();

// cacerts.cpp: the host directory that answers Android's system CA store
// (/system/etc/security/cacerts), built from the roots Windows trusts on the
// first call; empty when it is turned off or could not be built.
std::wstring android_cacerts_dir(const std::wstring& android_root);

// ---- descriptors that are not files (fd.cpp) -------------------------------------
// Pipes, eventfds, epoll instances and sockets. Each holds a CRT descriptor
// number of its own (open on NUL), so numbers never collide with files, and
// the descriptor functions in stdio.cpp hand calls on such a number to its
// object. dup shares the object; it is destroyed when its last number closes.
// Results follow the syscalls: >= 0, or -1 with the guest's errno set.
class FdObject {
public:
    virtual ~FdObject() = default;
    virtual int64_t read(void* buf, size_t n);
    virtual int64_t write(const void* buf, size_t n);
    // The subset of `events` (POLLIN 1, POLLOUT 4, ...) that is ready, plus
    // POLLERR 8 / POLLHUP 16 whatever was asked.
    virtual short ready(short events) = 0;
    // st_mode for fstat (S_IFIFO, S_IFSOCK, ...).
    virtual unsigned mode() const { return 0010000; }
    virtual int ioctl(int request, void* arg);
    // What the waits (fd.cpp) sleep on besides fd_notify(). A socket's handle
    // (a SOCKET; kNoSocket when this is not one): Winsock tells nobody when a
    // socket becomes ready, so a wait that includes one sleeps in WSAPoll.
    static constexpr uintptr_t kNoSocket = ~uintptr_t{0};
    virtual uintptr_t poll_socket() const { return kNoSocket; }
    // Milliseconds until time alone makes this readable (an armed timerfd);
    // -1 when it never does.
    virtual int64_t ready_in_ms() { return -1; }
    // Counters for edge-triggered epoll (EPOLLET): they move whenever a new
    // "readable" or "writable" edge may have happened that the level does not
    // show -- more bytes written to a pipe or eventfd that was readable
    // already; for a socket, whose arrivals cannot be seen, a read that took
    // bytes (more may be left) or a send that would have blocked.
    virtual uint32_t in_edges() const { return 0; }
    virtual uint32_t out_edges() const { return 0; }
    // O_NONBLOCK (fcntl F_SETFL, ioctl FIONBIO, the *_NONBLOCK flags).
    virtual void set_nonblocking(bool on) { nonblocking = on; }
    // The object as it leaves for another process (fd_transfer.h): its handle duplicated within this
    // process and its state. Objects that live only in this process's memory (pipes, epoll, timerfds)
    // cannot leave: EBADF, said once in the app's log.
    virtual bool export_to(FdTransfer* out);
    bool nonblocking = false;
};
std::shared_ptr<FdObject> fd_object(int fd);
// A new descriptor number for `object`, or -1 (errno set).
int fd_install(std::shared_ptr<FdObject> object);
// Close/dup for object descriptors; false if `fd` is not one.
bool fd_close(int fd);
int fd_dup(int fd, int to);  // to < 0: lowest free number
// 0, 1, 2: the runtime's own standard streams, which guest calls never close or replace.
bool fd_is_host_std(int fd);
// Something became readable/writable: wakes poll, select and epoll_wait.
void fd_notify();
// A blocking read's wait in another module (inotify.cpp): take fd_generation(), look, then sleep until
// the next fd_notify(). False when a signal interrupted it (errno is EINTR).
uint32_t fd_generation();
bool fd_wait(uint32_t seen);
// A pipe's or a FIFO's reading end, for splice and tee (stdio.cpp): whether `fd` is one, and up to `n`
// bytes copied out of it without taking them, waiting for the first as a read does.
bool fd_is_pipe(int fd);
int64_t fd_pipe_peek(int fd, void* buf, size_t n, bool wait);
// inotify.cpp: whether the app's native code watches files, and that a file it wrote to was closed.
bool inotify_in_use();
void inotify_closed(const std::wstring& host_path);
// poll(2) over guest descriptors, for other modules (looper.cpp).
struct PollFd {
    int fd;
    short events, revents;
};
int fd_poll(PollFd* fds, uint64_t n, int timeout_ms);
// fd_transfer.cpp's halves in the other modules. socket.cpp: a socket or socketpair end that arrived
// from another process as a new descriptor (-1, errno set). stdio.cpp: a memfd / ASharedMemory region's
// state (protection mask, seals, name; empty for any other file), and that state given to a region
// that arrived.
int socket_import(const FdTransfer& t);
// fd.cpp: an eventfd that arrived from another process (its counter's shared section).
int eventfd_import(const FdTransfer& t);
std::string anon_region_state(int fd);
void anon_region_adopt(int fd, const std::string& state);
// A descriptor on the named pipe (mkfifo) whose full lower-case host path is
// `key`, opened with Linux's `flags`; -1 with errno set.
int fifo_open(const std::wstring& key, int flags);

// ---- small helpers ----------------------------------------------------------

// A call the shim cannot do yet fails as Linux reports the failure (errno, the documented result) and
// says so in the app's log the first time: "[win.apk] <call>: <what>". An answer of "done" with nothing
// done is what keeps a caller waiting or looping; the line is what tells a report why the app gave up.
// `said` is the call site's own flag: `static std::atomic<bool> said{false};`.
void say_once(std::atomic<bool>& said, const char* call, const char* what);

// Writes a guest log line the way liblog does: "<prio letter>/<tag>: <text>".
void log_line(int prio, const char* tag, const char* text);
const char* program_name();  // getprogname's

// android_set_abort_message: the first message is kept (as Bionic keeps it for the tombstone), and abort()'s
// line in the app's log carries it: libc++abi's "terminating due to uncaught exception of type ..." is one.
void set_abort_message(const char* message);
const char* abort_message();  // null when none was set

}  // namespace winapk::bionic
