// linux_syscalls_test.cpp -- winapk-linux-syscalls-test: the table of the Linux system calls Win.apk answers
// (include/winapk/linux_syscalls.h), which makes no Windows call.
//
//   winapk-linux-syscalls-test [<x86_64's unistd_64.h> <asm-generic's unistd.h>]
//
// The table itself: no number or name twice, every call found by either number, the calls with code of
// their own marked so, and the calls arm64 code was once refused (GitHub #509) answered for it. With the
// kernel's two headers (on Linux /usr/include/x86_64-linux-gnu/asm/unistd_64.h and
// /usr/include/asm-generic/unistd.h), every number against the kernel's: a call has the number its name
// has there, and no arm64 number only where arm64 has no such call.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "winapk/linux_syscalls.h"

namespace {

using namespace winapk::syscalls;

int g_failures = 0;

void check(const std::string& what, bool ok, const std::string& detail = "") {
    if (ok) return;  // a line per failure: the table has some 170 rows
    std::printf("  [FAIL] %s%s%s\n", what.c_str(), detail.empty() ? "" : ": ", detail.c_str());
    ++g_failures;
}

void section(const char* what, int before) {
    std::printf("  [%s] %s\n", g_failures == before ? "PASS" : "FAIL", what);
}

void test_table() {
    const int before = g_failures;
    std::set<int> x86, arm64;
    std::set<std::string> names;
    int last = -1;
    for (const Call& c : kCalls) {
        const std::string name = c.name;
        check(name + " is in the table once", names.insert(name).second);
        check(name + " has a number", c.x86 != kNoNumber || c.arm64 != kNoNumber);
        if (c.x86 != kNoNumber) {
            check(name + "'s x86_64 number is no other call's", x86.insert(c.x86).second, std::to_string(c.x86));
            check(name + " is in x86_64's order", c.x86 > last, std::to_string(c.x86));
            last = c.x86;
            check(name + " is found by its x86_64 number", by_x86(static_cast<uint64_t>(c.x86)) == &c);
        }
        if (c.arm64 != kNoNumber) {
            check(name + "'s arm64 number is no other call's", arm64.insert(c.arm64).second, std::to_string(c.arm64));
            check(name + " is found by its arm64 number", by_arm64(static_cast<uint64_t>(c.arm64)) == &c);
        }
        // What answer() needs of a row.
        if (c.via == Via::kShim) check(name + ": the shim's syscall() goes by x86_64's number", c.x86 != kNoNumber);
        if (c.via == Via::kKernel) check(name + ": the kernel's interface has its code", c.code != Code::kNone);
        if (arm64_own(c.code)) check(name + ": arm64's own answer has a number", c.arm64 != kNoNumber);
        check(name + "'s function has a name", function_name(c) && *function_name(c));
    }
    section("the table: each call once, by either number", before);
}

struct Known {
    const char* name;
    int x86, arm64;
};

void test_numbers() {
    const int before = g_failures;
    // A few by heart, from the two lists (syscall_64.tbl, asm-generic/unistd.h).
    const Known kKnown[] = {
        {"read", 0, 63},       {"openat", 257, 56},     {"mmap", 9, 222},         {"futex", 202, 98},
        {"gettid", 186, 178},  {"exit_group", 231, 94}, {"newfstatat", 262, 79},  {"eventfd2", 290, 19},
        {"epoll_pwait", 281, 22}, {"getrandom", 318, 278}, {"rt_sigaction", 13, 134}, {"prlimit64", 302, 261},
        {"open", 2, kNoNumber}, {"stat", 4, kNoNumber},  {"poll", 7, kNoNumber},   {"pipe", 22, kNoNumber},
        {"fork", 57, kNoNumber}, {"eventfd", 284, kNoNumber}, {"epoll_wait", 232, kNoNumber},
        {"inotify_init", 253, kNoNumber}, {"inotify_add_watch", 254, 27}, {"inotify_rm_watch", 255, 28},
    };
    for (const Known& k : kKnown) {
        const Call* c = by_x86(static_cast<uint64_t>(k.x86));
        check(std::string(k.name) + " by x86_64's number", c && std::strcmp(c->name, k.name) == 0);
        check(std::string(k.name) + "'s arm64 number", c && c->arm64 == k.arm64);
    }
    check("a number no call has (x86_64)", by_x86(9999) == nullptr && by_x86(12) == nullptr);  // 12: brk
    check("a number no call has (arm64)", by_arm64(9999) == nullptr);
    check("-1 is no call's number", by_x86(~uint64_t{0}) == nullptr && by_arm64(~uint64_t{0}) == nullptr);
    check("a number past 16 bits is not its low half's call",
          by_x86(0x10000) == nullptr && by_arm64(0x1003f) == nullptr);
    section("numbers known by heart, and unknown ones", before);
}

// The calls x86_64 code was answered and arm64 code was not (GitHub #509), by arm64's numbers: each is
// the shim's function of the same name now, as for x86_64.
void test_arm64_catches_up() {
    const int before = g_failures;
    const Known kOnce[] = {
        {"symlinkat", 266, 36},   {"linkat", 265, 37},      {"statfs", 137, 43},       {"fstatfs", 138, 44},
        {"truncate", 76, 45},     {"fallocate", 285, 47},   {"chdir", 80, 49},         {"fchmod", 91, 52},
        {"fchmodat", 268, 53},    {"fchownat", 260, 54},    {"fchown", 93, 55},        {"sendfile", 40, 71},
        {"ppoll", 271, 73},       {"utimensat", 280, 88},   {"sched_setaffinity", 203, 122}, {"times", 100, 153},
        {"setpgid", 109, 154},    {"setsid", 112, 157},     {"setrlimit", 160, 164},   {"umask", 95, 166},
        {"socketpair", 53, 199},  {"bind", 49, 200},        {"listen", 50, 201},       {"accept", 43, 202},
        {"getsockname", 51, 204}, {"getpeername", 52, 205}, {"sendto", 44, 206},       {"recvfrom", 45, 207},
        {"setsockopt", 54, 208},  {"getsockopt", 55, 209},  {"shutdown", 48, 210},     {"sendmsg", 46, 211},
        {"recvmsg", 47, 212},     {"execve", 59, 221},      {"accept4", 288, 242},     {"recvmmsg", 299, 243},
        {"wait4", 61, 260},       {"sendmmsg", 307, 269},
    };
    for (const Known& k : kOnce) {
        const Call* c = by_arm64(static_cast<uint64_t>(k.arm64));
        check(std::string(k.name) + " by arm64's number", c && std::strcmp(c->name, k.name) == 0 && c->x86 == k.x86);
        check(std::string(k.name) + " is answered for arm64 as for x86_64", c && !arm64_own(c->code));
    }
    // And the ones arm64 has its own structures or values for stay its own.
    for (int nr : {56 /* openat */, 79, 80 /* newfstatat, fstat */, 21, 22 /* epoll */, 222, 226, 215, 216, 160}) {
        const Call* c = by_arm64(static_cast<uint64_t>(nr));
        check("arm64's own answer for " + std::to_string(nr), c && arm64_own(c->code));
    }
    // Every call that has both numbers is one row: what answers it for one answers it for the other.
    for (const Call& c : kCalls) {
        if (c.x86 == kNoNumber || c.arm64 == kNoNumber) continue;
        check(std::string(c.name) + ": one row by both numbers",
              by_x86(static_cast<uint64_t>(c.x86)) == by_arm64(static_cast<uint64_t>(c.arm64)));
    }
    section("a call answered for x86_64 is answered for arm64", before);
}

// `#define __NR_<name> <number>` lines, and asm-generic's `#define __NR_<name> __NR3264_<name>`: the first
// definition of a name counts (the 64-bit one there).
std::map<std::string, std::string> defines(const char* path) {
    std::map<std::string, std::string> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        std::string define, name, value;
        if (!(words >> define >> name >> value) || define != "#define" || name.rfind("__NR", 0) != 0) continue;
        out.emplace(name, value);
    }
    return out;
}

// -1: the header has no such call.
int number_of(const std::map<std::string, std::string>& d, const std::string& call) {
    auto it = d.find("__NR_" + call);
    for (int hops = 0; it != d.end() && hops < 4; ++hops) {
        char* end = nullptr;
        const long n = std::strtol(it->second.c_str(), &end, 10);
        if (end != it->second.c_str() && *end == 0) return static_cast<int>(n);
        it = d.find(it->second);
    }
    return -1;
}

void test_against_kernel(const char* x86_header, const char* generic_header) {
    const int before = g_failures;
    const auto x86 = defines(x86_header), generic = defines(generic_header);
    check("x86_64's header read", number_of(x86, "read") == 0 && number_of(x86, "futex") == 202, x86_header);
    check("asm-generic's header read", number_of(generic, "read") == 63 && number_of(generic, "fstat") == 80,
          generic_header);
    for (const Call& c : kCalls) {
        const int nx = number_of(x86, c.name), na = number_of(generic, c.name);
        check(std::string(c.name) + "'s x86_64 number is the kernel's", c.x86 == nx,
              std::to_string(c.x86) + " against " + std::to_string(nx));
        check(std::string(c.name) + "'s arm64 number is the kernel's", c.arm64 == na,
              std::to_string(c.arm64) + " against " + std::to_string(na));
    }
    section("every number against the kernel's headers", before);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 1 && argc != 3) {
        std::fprintf(stderr, "usage: winapk-linux-syscalls-test [<x86_64's unistd_64.h> <asm-generic's unistd.h>]\n");
        return 2;
    }
    test_table();
    test_numbers();
    test_arm64_catches_up();
    if (argc == 3) test_against_kernel(argv[1], argv[2]);
    std::printf("%d failed\n", g_failures);
    return g_failures ? 1 : 0;
}
