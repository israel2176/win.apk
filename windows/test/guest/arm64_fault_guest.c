// arm64_fault_guest.c -- faults in arm64 code and the handlers an app has for them (GitHub #391,
// winapk-arm64-test): a crash reporter's, one that jumps out with siglongjmp, and a managed runtime's,
// which reads the registers and sets where the code goes on. Built by build_guest.sh with no libc headers.

#define EXPORT __attribute__((visibility("default")))
typedef unsigned long u64;
typedef unsigned int u32;

struct sigaction { int flags; void* handler; u64 mask; void* restorer; };
struct ucontext {
    u64 flags;
    void* link;
    struct { void* sp; int flags; u64 size; } stack;
    u64 sigmask;
    char padding[120];
    __attribute__((aligned(16))) u64 fault_address;
    u64 regs[31], sp, pc, pstate;
    __attribute__((aligned(16))) u32 records[1024];
};
struct siginfo { int signo, err, code, pad; void* addr; };
int sigaction(int, const struct sigaction*, struct sigaction*);
int sigprocmask(int, const u64*, u64*);
int raise(int);
void* mmap(void*, u64, int, int, int, long);
int mprotect(void*, u64, int);
int munmap(void*, u64);
int sigaltstack(const void*, void*);
void* memcpy(void*, const void*, u64);
void* memset(void*, int, u64);
void qsort(void*, u64, u64, int (*)(const void*, const void*));
int sigsetjmp(u64*, int) __attribute__((returns_twice));
void siglongjmp(u64*, int) __attribute__((noreturn));

enum { kIll = 4, kTrap = 5, kAbrt = 6, kSegv = 11 };
enum { kSiginfo = 4, kOnstack = 0x08000000 };

static u64 g_env[32];
static volatile int g_code, g_runs, g_blocked, g_write;
static volatile u64 g_addr, g_pc, g_x19, g_x20, g_x21, g_handler_sp;

static u64 esr_of(const struct ucontext* uc) {
    for (const u32* r = uc->records; r[0]; r += r[1] / 4) {
        if (r[0] == 0x45535201) return *(const u64*)(r + 2);
    }
    return 0;
}

static void jump_out(int sig, struct siginfo* info, struct ucontext* uc) {
    ++g_runs;
    g_code = info->code;
    g_addr = (u64)info->addr;
    g_write = (esr_of(uc) >> 6) & 1;
    g_handler_sp = (u64)__builtin_frame_address(0);
    siglongjmp(g_env, sig);
}

static void install(int sig, void* handler, int flags) {
    struct sigaction act = {kSiginfo | flags, handler, 0, 0};
    sigaction(sig, &act, 0);
}

static __attribute__((noinline)) int read_at(volatile int* p) { return *p; }
static __attribute__((noinline)) void write_at(volatile int* p) { *p = 1; }

static int segv_blocked(void) {
    u64 now = 0;
    sigprocmask(0, 0, &now);
    return (now >> (kSegv - 1)) & 1;
}

// siglongjmp out of the handler, twice: the second needs the mask back. A bit for each step.
EXPORT int fault_siglongjmp(void) {
    volatile int ok = 0;
    g_runs = 0;
    install(kSegv, (void*)jump_out, 0);
    if (sigsetjmp(g_env, 1) == 0) {
        read_at((int*)16);
    } else {
        ok |= (g_code == 1 && g_addr == 16 && !g_write) << 0;
    }
    ok |= !segv_blocked() << 1;
    if (sigsetjmp(g_env, 1) == 0) {
        write_at((int*)32);
    } else {
        ok |= (g_runs == 2 && g_addr == 32 && g_write) << 2;
    }
    // In a host function the code called.
    char to[8];
    if (sigsetjmp(g_env, 1) == 0) {
        memcpy(to, (void*)48, 8);
    } else {
        ok |= (g_runs == 3 && g_addr >= 48 && g_addr < 56) << 3;
    }
    // A call through a null pointer.
    int (*volatile none)(void) = 0;
    if (sigsetjmp(g_env, 1) == 0) {
        none();
    } else {
        ok |= (g_runs == 4 && g_addr == 0) << 4;
    }
    // raise(), whose handler abort()'s wrappers leave the same way.
    install(kAbrt, (void*)jump_out, 0);
    if (sigsetjmp(g_env, 1) == 0) {
        raise(kAbrt);
    } else {
        ok |= (g_runs == 5) << 5;
    }
    struct sigaction dfl = {0, 0, 0, 0};
    sigaction(kSegv, &dfl, 0);
    sigaction(kAbrt, &dfl, 0);
    return ok;
}

// What is no SIGILL on a device: longjmp on a jmp_buf no setjmp filled is Bionic's abort ("setjmp checksum
// mismatch"), SIGABRT; a call through a null pointer is SIGSEGV alone. A bit for each, and for the SIGILL
// handler never having run.
static volatile int g_ill_runs;
static void count_ill(int sig, struct siginfo* info, struct ucontext* uc) {
    (void)sig;
    (void)info;
    (void)uc;
    ++g_ill_runs;
}
EXPORT int fault_not_sigill(void) {
    volatile int ok = 0;
    static u64 unfilled[32];
    g_runs = 0;
    g_ill_runs = 0;
    install(kIll, (void*)count_ill, 0);
    install(kAbrt, (void*)jump_out, 0);
    install(kSegv, (void*)jump_out, 0);
    int sig = sigsetjmp(g_env, 1);
    if (sig == 0) {
        siglongjmp(unfilled, 1);
    } else {
        ok |= (g_runs == 1 && sig == kAbrt) << 0;
    }
    int (*volatile none)(void) = 0;
    sig = sigsetjmp(g_env, 1);
    if (sig == 0) {
        none();
    } else {
        ok |= (g_runs == 2 && sig == kSegv && g_code == 1 && g_addr == 0) << 1;
    }
    ok |= (g_ill_runs == 0) << 2;
    struct sigaction dfl = {0, 0, 0, 0};
    sigaction(kIll, &dfl, 0);
    sigaction(kAbrt, &dfl, 0);
    sigaction(kSegv, &dfl, 0);
    return ok;
}

// The fault is in a callback of a host function, the jmp_buf from before it: qsort is given up.
static int compare_faults(const void* a, const void* b) {
    (void)a;
    (void)b;
    return read_at((int*)64);
}
EXPORT int fault_in_callback(void) {
    volatile int ok = 0;
    int v[3] = {3, 1, 2};
    g_runs = 0;
    install(kSegv, (void*)jump_out, 0);
    for (int i = 0; i < 3; ++i) {
        if (sigsetjmp(g_env, 1) == 0) {
            qsort(v, 3, sizeof(int), compare_faults);
        } else {
            ok += g_runs == i + 1 && g_addr == 64;
        }
    }
    struct sigaction dfl = {0, 0, 0, 0};
    sigaction(kSegv, &dfl, 0);
    return ok;
}

// A handler that makes the page writable and returns: the access is made again.
static char* g_page;
static void unprotect(int sig, struct siginfo* info, struct ucontext* uc) {
    (void)sig;
    (void)uc;
    ++g_runs;
    g_code = info->code;
    mprotect(g_page, 4096, 3);
}
EXPORT int fault_mprotect(void) {
    g_runs = 0;
    g_page = mmap(0, 4096, 1, 0x22, -1, 0);
    install(kSegv, (void*)unprotect, 0);
    write_at((int*)(g_page + 8));
    const int ok = g_runs == 1 && g_code == 2 && *(int*)(g_page + 8) == 1;
    munmap(g_page, 4096);
    struct sigaction dfl = {0, 0, 0, 0};
    sigaction(kSegv, &dfl, 0);
    return ok;
}

// Deep recursion past the end of the stack: only a handler on the alternate stack can run.
static __attribute__((noinline)) int recurse(int n) {
    volatile char frame[4096];
    frame[0] = (char)n;
    return recurse(n + 1) + frame[0];
}
EXPORT int fault_stack_overflow(void) {
    static char alt[32768] __attribute__((aligned(16)));
    struct { void* sp; int flags; u64 size; } ss = {alt, 0, sizeof(alt)}, old;
    sigaltstack(&ss, &old);
    g_runs = 0;
    install(kSegv, (void*)jump_out, kOnstack);
    volatile int ok = 0;
    if (sigsetjmp(g_env, 1) == 0) {
        recurse(0);
    } else {
        ok = g_runs == 1 && g_handler_sp > (u64)alt && g_handler_sp < (u64)alt + sizeof(alt);
    }
    sigaltstack(&old, 0);
    struct sigaction dfl = {0, 0, 0, 0};
    sigaction(kSegv, &dfl, 0);
    return ok;
}

// A managed runtime's null check: the handler finds the instruction by its pc, reads registers the code
// set just before (and sets again after, in the same block) and has it go on after the load with a
// value. Not for translated code, whose registers no handler gets (arm64_guest.h, FaultPlace).
extern const char fault_probe_load[], fault_probe_brk[], fault_probe_udf[];
u64 fault_probe(u64 seed);
__asm__(
    ".text\n.p2align 2\n.globl fault_probe\n.hidden fault_probe\n.type fault_probe,%function\nfault_probe:\n"
    "  stp x29, x30, [sp, #-48]!\n"
    "  stp x19, x20, [sp, #16]\n"
    "  str x21, [sp, #32]\n"
    "  add x19, x0, #1\n"
    "  add x20, x0, #2\n"
    "  mov x21, xzr\n"
    "  cmp x0, x0\n"
    ".globl fault_probe_load\n.hidden fault_probe_load\nfault_probe_load:\n"
    "  ldr x21, [x21, #24]\n"
    "  cset x9, eq\n"
    "  mov x0, x21\n"
    "  mov x19, #0\n"
    "  mov x20, #0\n"
    ".globl fault_probe_brk\n.hidden fault_probe_brk\nfault_probe_brk:\n"
    "  brk #7\n"
    "  add x0, x0, x19\n"
    ".globl fault_probe_udf\n.hidden fault_probe_udf\nfault_probe_udf:\n"
    "  udf #0\n"
    "  add x0, x0, x20\n"
    "  add x0, x0, x9\n"
    "  ldr x21, [sp, #32]\n"
    "  ldp x19, x20, [sp, #16]\n"
    "  ldp x29, x30, [sp], #48\n"
    "  ret\n"
    ".size fault_probe, .-fault_probe\n");
static volatile int g_seen;
static void runtime_handler(int sig, struct siginfo* info, struct ucontext* uc) {
    if (sig == kSegv && uc->pc == (u64)fault_probe_load) {
        g_seen |= (uc->regs[19] == 1001 && uc->regs[20] == 1002 && uc->regs[21] == 0) << 0;
        g_seen |= ((u64)info->addr == 24 && uc->fault_address == 24 && (esr_of(uc) >> 26) == 0x24) << 1;
        g_seen |= ((uc->pstate >> 30) & 1) << 2;  // Z
        uc->regs[21] = 5000;
    } else if (sig == kTrap && uc->pc == (u64)fault_probe_brk) {
        g_seen |= (info->code == 1 && uc->regs[0] == 5000) << 3;
        uc->regs[19] = 200;
    } else if (sig == kIll && uc->pc == (u64)fault_probe_udf) {
        g_seen |= (info->code == 1 && (u64)info->addr == uc->pc) << 4;
        uc->regs[20] = 30;
    }
    uc->pc += 4;
}
EXPORT int fault_registers(void) {
    static const int kSignals[] = {kSegv, kTrap, kIll};
    for (int i = 0; i < 3; ++i) install(kSignals[i], (void*)runtime_handler, 0);
    int ok = 1;
    for (int i = 0; i < 50; ++i) {  // the first is in the JIT's fast code, the rest in what it compiled after
        g_seen = 0;
        ok &= fault_probe(1000) == 5000 + 200 + 30 + 1 && g_seen == 31;
    }
    struct sigaction dfl = {0, 0, 0, 0};
    for (int i = 0; i < 3; ++i) sigaction(kSignals[i], &dfl, 0);
    return ok;
}
