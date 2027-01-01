// linux_syscalls.h -- which Linux system call a raw call is, and what answers it.
//
// Guest code may enter the kernel itself instead of through libc: x86_64 code
// with SYSCALL (x86_syscall.h), arm64 code with SVC (src/arm64/arm64_abi.cpp),
// and both through libc's syscall(). The two name a call by different numbers:
// x86_64 by arch/x86/entry/syscalls/syscall_64.tbl, arm64 by the generic list,
// include/uapi/asm-generic/unistd.h. This is the one table of the calls Win.apk
// answers, each with both numbers and what answers it, so that a call answered
// for one is answered for the other; which numbers a call has is the kernel's
// (arm64 has no open, stat, poll, pipe, fork...: its libc makes them from
// openat, newfstatat, ppoll, pipe2, clone).
//
// What answers a call is the Bionic shim, whose functions take x86_64's
// structures. Where arm64's differ (struct stat, the packing of struct
// epoll_event, open's flag values, uname's machine), or the arm64 bridge must
// hear of the call (memory that becomes code), arm64_abi.cpp has its own
// answer: arm64_own. A call is given its arm64 number here only once its
// arguments have been checked to be laid out on arm64 as on x86_64.
//
// No Windows call and no shim here but in the two functions at the end:
// winapk-linux-syscalls-test checks the table on any machine, against the
// kernel's own headers when it is given them.

#pragma once

#include <cstddef>
#include <cstdint>

namespace winapk::syscalls {

enum class Via : uint8_t {
    kLibc,      // the shim's libc function, which takes the call's arguments and returns an int
    kLibcWide,  // the same, returning a long (ssize_t, off_t, a pointer)
    kShim,      // the shim's syscall() answers it itself, under x86_64's number (src/bionic/misc.cpp)
    kKernel,    // the kernel's interface differs from libc's: answer() has the difference
};

// The calls that have code of their own, in answer() or in arm64_abi.cpp.
enum class Code : uint8_t {
    kNone,
    kExit,
    kExitGroup,
    kGetcwd,
    kGetpriority,
    kClockNanosleep,
    kEventfd,
    kGetcpu,
    kFaccessat,
    kFchmodat,
    kOpenat,
    kFstat,
    kFstatat,
    kEpollCtl,
    kEpollPwait,
    kMmap,
    kMprotect,
    kMunmap,
    kMremap,
    kUname,
};

constexpr int16_t kNoNumber = -1;  // the architecture has no such call

struct Call {
    const char* name;  // the kernel's name for the call
    int16_t x86;       // its number on x86_64
    int16_t arm64;     // its number on arm64
    Via via;
    Code code = Code::kNone;
    const char* fn = nullptr;  // the shim's function where its name is not the call's
};

// Whether arm64_abi.cpp answers the call itself, for arm64 code.
constexpr bool arm64_own(Code code) {
    switch (code) {
        case Code::kOpenat:      // open's flags: O_DIRECTORY, O_NOFOLLOW, O_DIRECT, O_LARGEFILE; /proc/self/auxv
        case Code::kFstat:       // arm64's struct stat
        case Code::kFstatat:
        case Code::kEpollCtl:    // arm64's struct epoll_event is not packed
        case Code::kEpollPwait:
        case Code::kMmap:        // executable memory is guest code the bridge must know of; host code is refused
        case Code::kMprotect:
        case Code::kMunmap:
        case Code::kMremap:
        case Code::kUname:       // the machine is "aarch64"
        case Code::kExit:        // ends the process there, as exit_group does (arm64_abi.cpp)
        case Code::kExitGroup:
            return true;
        default:
            return false;
    }
}

// In x86_64's order.
constexpr Call kCalls[] = {
    {"read", 0, 63, Via::kLibcWide},
    {"write", 1, 64, Via::kLibcWide},
    {"open", 2, kNoNumber, Via::kLibc},
    {"close", 3, 57, Via::kLibc},
    {"stat", 4, kNoNumber, Via::kLibc},
    {"fstat", 5, 80, Via::kLibc, Code::kFstat},
    {"lstat", 6, kNoNumber, Via::kLibc},
    {"poll", 7, kNoNumber, Via::kLibc},
    {"lseek", 8, 62, Via::kLibcWide},
    {"mmap", 9, 222, Via::kShim, Code::kMmap},
    {"mprotect", 10, 226, Via::kShim, Code::kMprotect},
    {"munmap", 11, 215, Via::kShim, Code::kMunmap},
    {"rt_sigaction", 13, 134, Via::kShim},
    {"rt_sigprocmask", 14, 135, Via::kShim},
    {"ioctl", 16, 29, Via::kLibc},
    {"pread64", 17, 67, Via::kLibcWide},
    {"pwrite64", 18, 68, Via::kLibcWide},
    {"readv", 19, 65, Via::kLibcWide},
    {"writev", 20, 66, Via::kLibcWide},
    {"access", 21, kNoNumber, Via::kLibc},
    {"pipe", 22, kNoNumber, Via::kLibc},
    {"select", 23, kNoNumber, Via::kLibc},
    {"sched_yield", 24, 124, Via::kShim},
    {"mremap", 25, 216, Via::kLibcWide, Code::kMremap},
    {"msync", 26, 227, Via::kLibc},
    {"mincore", 27, 232, Via::kLibc},
    {"madvise", 28, 233, Via::kShim},
    {"dup", 32, 23, Via::kLibc},
    {"dup2", 33, kNoNumber, Via::kLibc},
    {"pause", 34, kNoNumber, Via::kLibc},
    {"nanosleep", 35, 101, Via::kLibc},
    {"alarm", 37, kNoNumber, Via::kLibc},
    {"getpid", 39, 172, Via::kShim},
    {"sendfile", 40, 71, Via::kLibcWide},
    {"socket", 41, 198, Via::kLibc},
    {"connect", 42, 203, Via::kLibc},
    {"accept", 43, 202, Via::kLibc},
    {"sendto", 44, 206, Via::kLibcWide},
    {"recvfrom", 45, 207, Via::kLibcWide},
    {"sendmsg", 46, 211, Via::kLibcWide},
    {"recvmsg", 47, 212, Via::kLibcWide},
    {"shutdown", 48, 210, Via::kLibc},
    {"bind", 49, 200, Via::kLibc},
    {"listen", 50, 201, Via::kLibc},
    {"getsockname", 51, 204, Via::kLibc},
    {"getpeername", 52, 205, Via::kLibc},
    {"socketpair", 53, 199, Via::kLibc},
    {"setsockopt", 54, 208, Via::kLibc},
    {"getsockopt", 55, 209, Via::kLibc},
    {"fork", 57, kNoNumber, Via::kLibc},
    {"vfork", 58, kNoNumber, Via::kLibc},
    {"execve", 59, 221, Via::kLibc},
    {"exit", 60, 93, Via::kKernel, Code::kExit},
    {"wait4", 61, 260, Via::kLibc},
    {"kill", 62, 129, Via::kLibc},
    {"uname", 63, 160, Via::kLibc, Code::kUname},
    {"fcntl", 72, 25, Via::kLibc},
    {"flock", 73, 32, Via::kLibc},
    {"fsync", 74, 82, Via::kLibc},
    {"fdatasync", 75, 83, Via::kLibc},
    {"truncate", 76, 45, Via::kLibc},
    {"ftruncate", 77, 46, Via::kLibc},
    {"getcwd", 79, 17, Via::kKernel, Code::kGetcwd},
    {"chdir", 80, 49, Via::kLibc},
    {"rename", 82, kNoNumber, Via::kLibc},
    {"mkdir", 83, kNoNumber, Via::kLibc},
    {"rmdir", 84, kNoNumber, Via::kLibc},
    {"creat", 85, kNoNumber, Via::kLibc},
    {"link", 86, kNoNumber, Via::kLibc},
    {"unlink", 87, kNoNumber, Via::kLibc},
    {"symlink", 88, kNoNumber, Via::kLibc},
    {"readlink", 89, kNoNumber, Via::kLibcWide},
    {"chmod", 90, kNoNumber, Via::kLibc},
    {"fchmod", 91, 52, Via::kLibc},
    {"chown", 92, kNoNumber, Via::kLibc},
    {"fchown", 93, 55, Via::kLibc},
    {"lchown", 94, kNoNumber, Via::kLibc},
    {"umask", 95, 166, Via::kLibc},
    {"gettimeofday", 96, 169, Via::kLibc},
    {"getrlimit", 97, 163, Via::kLibc},
    {"getrusage", 98, 165, Via::kLibc},
    {"sysinfo", 99, 179, Via::kLibc},
    {"times", 100, 153, Via::kLibcWide},
    {"ptrace", 101, 117, Via::kLibcWide},
    {"getuid", 102, 174, Via::kLibc},
    {"getgid", 104, 176, Via::kLibc},
    {"geteuid", 107, 175, Via::kLibc},
    {"getegid", 108, 177, Via::kLibc},
    {"setpgid", 109, 154, Via::kLibc},
    {"getppid", 110, 173, Via::kLibc},
    {"setsid", 112, 157, Via::kLibc},
    {"rt_sigqueueinfo", 129, 138, Via::kShim},
    {"sigaltstack", 131, 132, Via::kLibc},
    {"statfs", 137, 43, Via::kLibc},
    {"fstatfs", 138, 44, Via::kLibc},
    {"getpriority", 140, 141, Via::kKernel, Code::kGetpriority},
    {"setpriority", 141, 140, Via::kLibc},
    {"mlock", 149, 228, Via::kLibc},
    {"munlock", 150, 229, Via::kLibc},
    {"mlockall", 151, 230, Via::kLibc},
    {"munlockall", 152, 231, Via::kLibc},
    {"prctl", 157, 167, Via::kLibc},
    {"setrlimit", 160, 164, Via::kLibc},
    {"gettid", 186, 178, Via::kShim},
    {"setxattr", 188, 5, Via::kLibc},
    {"lsetxattr", 189, 6, Via::kLibc},
    {"fsetxattr", 190, 7, Via::kLibc},
    {"getxattr", 191, 8, Via::kLibcWide},
    {"lgetxattr", 192, 9, Via::kLibcWide},
    {"fgetxattr", 193, 10, Via::kLibcWide},
    {"listxattr", 194, 11, Via::kLibcWide},
    {"llistxattr", 195, 12, Via::kLibcWide},
    {"flistxattr", 196, 13, Via::kLibcWide},
    {"removexattr", 197, 14, Via::kLibc},
    {"lremovexattr", 198, 15, Via::kLibc},
    {"fremovexattr", 199, 16, Via::kLibc},
    {"tkill", 200, 130, Via::kShim},
    {"futex", 202, 98, Via::kShim},
    {"sched_setaffinity", 203, 122, Via::kLibc},
    {"sched_getaffinity", 204, 123, Via::kShim},
    {"epoll_create", 213, kNoNumber, Via::kLibc},
    {"set_tid_address", 218, 96, Via::kShim},
    {"clock_gettime", 228, 113, Via::kShim},
    {"clock_getres", 229, 114, Via::kLibc},
    {"clock_nanosleep", 230, 115, Via::kKernel, Code::kClockNanosleep},
    {"exit_group", 231, 94, Via::kKernel, Code::kExitGroup},
    {"epoll_wait", 232, kNoNumber, Via::kLibc},
    {"epoll_ctl", 233, 21, Via::kLibc, Code::kEpollCtl},
    {"tgkill", 234, 131, Via::kShim},
    {"inotify_init", 253, kNoNumber, Via::kLibc},
    {"inotify_add_watch", 254, 27, Via::kLibc},
    {"inotify_rm_watch", 255, 28, Via::kLibc},
    {"openat", 257, 56, Via::kLibc, Code::kOpenat},
    {"mkdirat", 258, 34, Via::kLibc},
    {"fchownat", 260, 54, Via::kLibc},
    {"newfstatat", 262, 79, Via::kLibc, Code::kFstatat, "fstatat"},
    {"unlinkat", 263, 35, Via::kLibc},
    {"renameat", 264, 38, Via::kLibc},
    {"linkat", 265, 37, Via::kLibc},
    {"symlinkat", 266, 36, Via::kLibc},
    {"readlinkat", 267, 78, Via::kLibcWide},
    {"fchmodat", 268, 53, Via::kKernel, Code::kFchmodat},
    {"faccessat", 269, 48, Via::kKernel, Code::kFaccessat},
    {"ppoll", 271, 73, Via::kLibc},
    {"splice", 275, 76, Via::kLibcWide},
    {"tee", 276, 77, Via::kLibcWide},
    {"vmsplice", 278, 75, Via::kLibcWide},
    {"utimensat", 280, 88, Via::kLibc},
    {"epoll_pwait", 281, 22, Via::kLibc, Code::kEpollPwait},
    {"timerfd_create", 283, 85, Via::kLibc},
    {"eventfd", 284, kNoNumber, Via::kKernel, Code::kEventfd},
    {"fallocate", 285, 47, Via::kLibc},
    {"timerfd_settime", 286, 86, Via::kLibc},
    {"timerfd_gettime", 287, 87, Via::kLibc},
    {"accept4", 288, 242, Via::kLibc},
    {"signalfd4", 289, 74, Via::kLibc},
    {"eventfd2", 290, 19, Via::kLibc, Code::kNone, "eventfd"},
    {"epoll_create1", 291, 20, Via::kLibc},
    {"dup3", 292, 24, Via::kLibc},
    {"pipe2", 293, 59, Via::kLibc},
    {"inotify_init1", 294, 26, Via::kLibc},
    {"rt_tgsigqueueinfo", 297, 240, Via::kShim},
    {"recvmmsg", 299, 243, Via::kLibc},
    {"prlimit64", 302, 261, Via::kLibc},
    {"sendmmsg", 307, 269, Via::kLibc},
    {"getcpu", 309, 168, Via::kKernel, Code::kGetcpu},
    {"getrandom", 318, 278, Via::kShim},
    {"memfd_create", 319, 279, Via::kLibc},
    {"membarrier", 324, 283, Via::kShim},
    {"mlock2", 325, 284, Via::kLibc},
    {"copy_file_range", 326, 285, Via::kLibcWide},
};

constexpr const char* function_name(const Call& c) { return c.fn ? c.fn : c.name; }

constexpr const Call* by_x86(uint64_t nr) {
    for (const Call& c : kCalls) {
        if (c.x86 != kNoNumber && static_cast<uint64_t>(c.x86) == nr) return &c;
    }
    return nullptr;
}

constexpr const Call* by_arm64(uint64_t nr) {
    for (const Call& c : kCalls) {
        if (c.arm64 != kNoNumber && static_cast<uint64_t>(c.arm64) == nr) return &c;
    }
    return nullptr;
}

// Whether the shim has what answers the call (src/x86_syscall.cpp).
bool answered(const Call& c);

// The call as x86_64 code makes it, by libc's convention: -1 and the guest's errno on failure, ENOSYS
// for one the shim has nothing for. What the two architectures share; arm64_abi.cpp comes here for
// every call that is not arm64_own.
int64_t answer(const Call& c, const int64_t args[6]);

}  // namespace winapk::syscalls
