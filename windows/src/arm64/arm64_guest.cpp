// arm64_guest.cpp -- the bridge between the arm64 interpreter and the Windows
// x64 host. See arm64_guest.h.

#include "winapk/arm64_guest.h"

#include "winapk/abi_thunk.h"
#include "winapk/arm64_aot.h"
#include "winapk/arm64_cpu.h"
#include "winapk/elf_tls.h"
#include "winapk/guest_abi.h"
#include "winapk/linker.h"
#include "winapk/mini_bionic.h"
#include "winapk/protector_compat.h"

#include "../bionic/bionic_internal.h"
#include "arm64_jit.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <windows.h>

namespace {

// ---- the two machine-code edges ---------------------------------------------
//
// winapk_arm64_call_sysv(fn, frame): calls the System V function `fn` with the
// registers and stack words in `frame`, and stores rax, rdx, xmm0 and xmm1
// back into it. It is itself System V, so the C++ caller (Microsoft x64)
// saves rsi, rdi and xmm6-xmm15 around it, as for any WINAPK_GUEST_ABI call.
//
// winapk_arm64_sysv_entry: a System V function body with the guest pc in r10.
// It spills the argument registers into a CallbackFrame and hands it to
// winapk_arm64_dispatch, which runs the guest and fills in the results.

struct SysvCallFrame {
    uint64_t gpr[6];         // rdi rsi rdx rcx r8 r9
    uint64_t fpr[8];         // xmm0..xmm7, low 64 bits
    const uint64_t* stack;   // words for the callee's stack arguments
    uint64_t nstack;
    uint64_t rax, rdx, xmm0, xmm1;
};
static_assert(offsetof(SysvCallFrame, fpr) == 48 && offsetof(SysvCallFrame, stack) == 112 &&
                  offsetof(SysvCallFrame, nstack) == 120 && offsetof(SysvCallFrame, rax) == 128 &&
                  offsetof(SysvCallFrame, rdx) == 136 && offsetof(SysvCallFrame, xmm0) == 144 &&
                  offsetof(SysvCallFrame, xmm1) == 152,
              "layout used by the assembly below");

struct CallbackFrame {
    uint64_t gpr[6];
    uint64_t fpr[8];
    const uint64_t* stack_args;  // the caller's stack arguments (just above the return address)
    uint64_t rax, rdx, xmm0;
};
static_assert(offsetof(CallbackFrame, stack_args) == 112 && offsetof(CallbackFrame, rax) == 120 &&
                  offsetof(CallbackFrame, rdx) == 128 && offsetof(CallbackFrame, xmm0) == 136 &&
                  sizeof(CallbackFrame) <= 160,
              "layout used by the assembly below");

}  // namespace

extern "C" WINAPK_GUEST_ABI void winapk_arm64_call_sysv(const void* fn, SysvCallFrame* frame);
extern "C" WINAPK_GUEST_ABI void winapk_arm64_sysv_entry();
extern "C" WINAPK_GUEST_ABI void winapk_arm64_dispatch(uint64_t pc, CallbackFrame* frame);

asm(R"(
    .text
    .p2align 4
    .globl winapk_arm64_call_sysv
winapk_arm64_call_sysv:
    pushq %rbp
    movq %rsp, %rbp
    pushq %rbx
    pushq %r12
    movq %rsi, %r12
    movq %rdi, %r11
    movq 120(%r12), %rcx
    movq %rcx, %rax
    shlq $3, %rax
    subq %rax, %rsp
    andq $-16, %rsp
    movq 112(%r12), %rsi
    xorl %ebx, %ebx
1:
    cmpq %rcx, %rbx
    jae 2f
    movq (%rsi,%rbx,8), %rax
    movq %rax, (%rsp,%rbx,8)
    incq %rbx
    jmp 1b
2:
    movq 0(%r12), %rdi
    movq 8(%r12), %rsi
    movq 16(%r12), %rdx
    movq 24(%r12), %rcx
    movq 32(%r12), %r8
    movq 40(%r12), %r9
    movq 48(%r12), %xmm0
    movq 56(%r12), %xmm1
    movq 64(%r12), %xmm2
    movq 72(%r12), %xmm3
    movq 80(%r12), %xmm4
    movq 88(%r12), %xmm5
    movq 96(%r12), %xmm6
    movq 104(%r12), %xmm7
    movl $8, %eax
    callq *%r11
    movq %rax, 128(%r12)
    movq %rdx, 136(%r12)
    movq %xmm0, 144(%r12)
    movq %xmm1, 152(%r12)
    leaq -16(%rbp), %rsp
    popq %r12
    popq %rbx
    popq %rbp
    retq

    .p2align 4
    .globl winapk_arm64_sysv_entry
winapk_arm64_sysv_entry:
    pushq %rbp
    movq %rsp, %rbp
    subq $160, %rsp
    movq %rdi, 0(%rsp)
    movq %rsi, 8(%rsp)
    movq %rdx, 16(%rsp)
    movq %rcx, 24(%rsp)
    movq %r8, 32(%rsp)
    movq %r9, 40(%rsp)
    movq %xmm0, 48(%rsp)
    movq %xmm1, 56(%rsp)
    movq %xmm2, 64(%rsp)
    movq %xmm3, 72(%rsp)
    movq %xmm4, 80(%rsp)
    movq %xmm5, 88(%rsp)
    movq %xmm6, 96(%rsp)
    movq %xmm7, 104(%rsp)
    leaq 16(%rbp), %rax
    movq %rax, 112(%rsp)
    movq %r10, %rdi
    movq %rsp, %rsi
    callq winapk_arm64_dispatch
    movq 120(%rsp), %rax
    movq 128(%rsp), %rdx
    movq 136(%rsp), %xmm0
    leave
    retq
)");

namespace winapk::arm64 {

namespace {

// A guest stack's size, unless the thread asked for more (set_stack_request:
// pthread_create's stack size), up to kMaxGuestStack.
constexpr size_t kGuestStack = 4 * 1024 * 1024;
constexpr size_t kMaxGuestStack = 64 * 1024 * 1024;
// Reserved but never committed below each guest stack, so an overflow faults
// at once instead of writing into whatever is mapped next to it.
constexpr size_t kStackGuard = 64 * 1024;
// Never handed to guest code at the top of a guest stack: the host-call path
// copies a fixed number of words above sp, and a va_list conversion reads its
// overflow area, without knowing where the arguments end.
constexpr size_t kStackSlack = 1024;
// Guest stack words passed on to a host function after x6 and x7 (AAPCS64
// stack arguments become System V stack arguments in the same order).
constexpr size_t kGuestStackWords = 14;
// Caller stack words a callback passes on to the guest after x6 and x7: how
// many it was given is not known, so enough for a JNI native with many
// arguments. Flutter's FlutterJNI.nativeSetViewportMetrics has 29 (21 on the
// stack); with 8 its three int[] came from past them, and GetArrayLength
// crashed in the JVM after the first frame (City Car). Fewer when the host
// thread's stack ends sooner (dispatch).
constexpr size_t kCallbackStackWords = 64;
// Host stack translated code leaves free at the end of a thread's stack
// (Cpu::stack_floor): for the host functions it calls, the JVM (its guard
// zones, and Java code a JNI call runs) included. At least this much, an
// eighth of a larger stack (2 MB of a Java thread's 16), at most half.
constexpr uint64_t kAotStackReserve = 256 * 1024;

// run() stops when the guest returns here. It is never guest code and never
// called: only its address matters.
const uint8_t g_return_marker = 0;
uint64_t return_address() { return reinterpret_cast<uint64_t>(&g_return_marker); }

// ---- registered code ranges ---------------------------------------------------

struct Range {
    uint64_t lo, hi;
};
SRWLOCK g_ranges_lock = SRWLOCK_INIT;
std::vector<Range> g_ranges;

bool code_range(uint64_t pc, uint64_t* lo, uint64_t* hi) {
    AcquireSRWLockShared(&g_ranges_lock);
    bool found = false;
    for (const Range& r : g_ranges) {
        if (pc >= r.lo && pc < r.hi) {
            *lo = r.lo;
            *hi = r.hi;
            found = true;
            break;
        }
    }
    ReleaseSRWLockShared(&g_ranges_lock);
    return found;
}

// ---- stats --------------------------------------------------------------------

std::atomic<bool> g_profiling{false};

uint64_t now_ns() {
    static const int64_t freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<uint64_t>(t.QuadPart / freq * 1000000000 + t.QuadPart % freq * 1000000000 / freq);
}

// Totals of the threads that have exited, and the threads alive (their counts
// are read without a lock: totals for a report, not exact to the call).
std::mutex g_stats_lock;
Stats g_exited;
struct ThreadState;
std::vector<ThreadState*> g_live;

void add(Stats& to, const Stats& s) {
    to.guest_entries += s.guest_entries;
    to.host_calls += s.host_calls;
    to.jit_exits += s.jit_exits;
    to.interp_insns += s.interp_insns;
    to.aot_entries += s.aot_entries;
    to.aot_bails += s.aot_bails;
    to.run_ns += s.run_ns;
    to.host_ns += s.host_ns;
}

// ---- per-thread guest state -----------------------------------------------------

// The stack size the thread's creator asked for (set_stack_request), read
// when the thread first enters guest code.
thread_local size_t t_stack_request = 0;
thread_local uint8_t* t_made_stack = nullptr;  // the stack its creator made (make_stack), until then

size_t guest_stack_size(size_t request) {
    return std::max(kGuestStack, std::min(kMaxGuestStack, (request + 0xffff) & ~size_t{0xffff}));
}

// The guard, then guest_stack_size(request) bytes of stack; null when there is no memory for it.
uint8_t* new_guest_stack(size_t request) {
    const size_t size = guest_stack_size(request);
    auto* stack = static_cast<uint8_t*>(VirtualAlloc(nullptr, kStackGuard + size, MEM_RESERVE, PAGE_NOACCESS));
    if (stack && !VirtualAlloc(stack + kStackGuard, size, MEM_COMMIT, PAGE_READWRITE)) {
        VirtualFree(stack, 0, MEM_RELEASE);
        stack = nullptr;
    }
    return stack;
}

struct ThreadState {
    Cpu cpu;
    uint8_t* stack = nullptr;  // the guard, then stack_size bytes of stack
    size_t stack_size = 0;
    uint64_t stack_top = 0;
    int depth = 0;  // nested runs on this thread
    uint64_t entry_sp = 0;          // the guest sp the innermost one began at
    struct Landing* landing = nullptr;         // where interrupted code can be given up, innermost first
    struct HandlerCall* handler = nullptr;     // the signal handlers running
    Landing* target = nullptr;      // prepare_to_go_on's
    Registers next;                 // and what goes on there
    // JIT engines, created on first use; they read cpu.tpidr in place. The
    // JIT makes host calls from inside its generated code, so a guest
    // callback under one (a qsort comparator) cannot run on that engine and
    // takes the next: one per nesting level in use.
    std::vector<std::unique_ptr<JitEngine>> jits;
    size_t jits_running = 0;
    bool jit_failed = false;  // no exclusive-monitor slot left: interpret
    // bionic's TLS slots for arm64 start at index -1 (TLS_SLOT_BIONIC_TLS);
    // TPIDR_EL0 points at slot 0, the thread's record is slot 1
    // (TLS_SLOT_THREAD_ID, bionic_thread_self), the stack guard is slot 5.
    uint64_t tls[24] = {};
    // This thread's counts and times (the JIT keeps its own), and the time
    // spent in guest callbacks under the host call now running, which that
    // call's host time leaves out.
    Stats stats;
    uint64_t callback_ns = 0;

    Stats totals() const {
        Stats s = stats;
        for (const auto& jit : jits) {
            s.jit_exits += jit->exits;
            s.interp_insns += jit->interp_insns;
        }
        return s;
    }

    ThreadState() {
        stack_size = guest_stack_size(t_stack_request);
        stack = t_made_stack ? std::exchange(t_made_stack, nullptr) : new_guest_stack(t_stack_request);
        if (!stack) {
            std::fprintf(stderr, "[win.apk] arm64: cannot allocate a guest stack\n");
            std::abort();
        }
        stack_top = (reinterpret_cast<uint64_t>(stack) + kStackGuard + stack_size - kStackSlack) & ~uint64_t{15};
        cpu.tpidr = reinterpret_cast<uint64_t>(&tls[1]);
        // Translated code stops taking host stack this far above its end
        // (Cpu::stack_floor), and leaves the rest to the host functions it
        // calls (the JVM's own guard zones among them).
        ULONG_PTR low = 0, high = 0;
        GetCurrentThreadStackLimits(&low, &high);
        if (high > low) {
            const uint64_t size = high - low;
            cpu.stack_floor = low + std::min<uint64_t>(size / 2, std::max<uint64_t>(kAotStackReserve, size / 8));
        }
        tls[1 + 1] = reinterpret_cast<uint64_t>(bionic_thread_self());
        tls[1 + 5] = 0x5eed5eedc0ffee00ull ^ (reinterpret_cast<uint64_t>(this) << 8);
        thread_id = GetCurrentThreadId();
        std::lock_guard<std::mutex> hold(g_stats_lock);
        g_live.push_back(this);
    }
    DWORD thread_id = 0;
    ~ThreadState() {
        {
            std::lock_guard<std::mutex> hold(g_stats_lock);
            add(g_exited, totals());
            g_live.erase(std::remove(g_live.begin(), g_live.end(), this), g_live.end());
        }
        jits.clear();
        if (stack) VirtualFree(stack, 0, MEM_RELEASE);
    }
};

thread_local std::unique_ptr<ThreadState> t_state;

std::atomic<Engine> g_engine{Engine::kAot};

// ---- leaving interrupted code ---------------------------------------------------
//
// An app's signal handler may have the thread go on somewhere else than where a
// fault, or a raise(), interrupted it: it changes its ucontext_t, or leaves by
// longjmp. The host frames in between (translated code, the host function that
// faulted) are then given up: the thread goes back to a Landing, which stands
// where the bridge entered them, with the guest's new registers in ts.next. The
// JIT's generated code is never left that way (it stops by itself, at a fault),
// but a host call it makes is.

// setjmp for that, with the registers Windows' x64 calls keep and no unwinding: the C runtime's longjmp
// unwinds the frames, which here are translated code's and an exception handler's, and the compilers'
// __builtin_setjmp does not agree with GCC's frames on Windows.
struct JumpBuffer {
    uint64_t gpr[10];  // rbx, rbp, rdi, rsi, r12-r15, rsp, the return address
    uint64_t mxcsr, x87;
    alignas(16) uint8_t xmm[10][16];
};
extern "C" int winapk_arm64_setjmp(JumpBuffer* to) __attribute__((returns_twice));
extern "C" [[noreturn]] void winapk_arm64_longjmp(const JumpBuffer* to);

asm(R"(
    .text
    .p2align 4
    .globl winapk_arm64_setjmp
winapk_arm64_setjmp:
    movq %rbx, 0(%rcx)
    movq %rbp, 8(%rcx)
    movq %rdi, 16(%rcx)
    movq %rsi, 24(%rcx)
    movq %r12, 32(%rcx)
    movq %r13, 40(%rcx)
    movq %r14, 48(%rcx)
    movq %r15, 56(%rcx)
    leaq 8(%rsp), %rax
    movq %rax, 64(%rcx)
    movq (%rsp), %rax
    movq %rax, 72(%rcx)
    stmxcsr 80(%rcx)
    fnstcw 88(%rcx)
    movaps %xmm6, 96(%rcx)
    movaps %xmm7, 112(%rcx)
    movaps %xmm8, 128(%rcx)
    movaps %xmm9, 144(%rcx)
    movaps %xmm10, 160(%rcx)
    movaps %xmm11, 176(%rcx)
    movaps %xmm12, 192(%rcx)
    movaps %xmm13, 208(%rcx)
    movaps %xmm14, 224(%rcx)
    movaps %xmm15, 240(%rcx)
    xorl %eax, %eax
    retq
    .globl winapk_arm64_longjmp
winapk_arm64_longjmp:
    movq 0(%rcx), %rbx
    movq 8(%rcx), %rbp
    movq 16(%rcx), %rdi
    movq 24(%rcx), %rsi
    movq 32(%rcx), %r12
    movq 40(%rcx), %r13
    movq 48(%rcx), %r14
    movq 56(%rcx), %r15
    movq 64(%rcx), %rsp
    ldmxcsr 80(%rcx)
    fninit
    fldcw 88(%rcx)
    movaps 96(%rcx), %xmm6
    movaps 112(%rcx), %xmm7
    movaps 128(%rcx), %xmm8
    movaps 144(%rcx), %xmm9
    movaps 160(%rcx), %xmm10
    movaps 176(%rcx), %xmm11
    movaps 192(%rcx), %xmm12
    movaps 208(%rcx), %xmm13
    movaps 224(%rcx), %xmm14
    movaps 240(%rcx), %xmm15
    movl $1, %eax
    jmpq *72(%rcx)
)");

struct Landing {
    JumpBuffer jump;
    Landing* outer;
    int depth;
    size_t jits_running;
    uint64_t entry_sp;
};

void copy_registers(Registers* r, const Cpu& c) {
    static_assert(sizeof c.v == sizeof r->v, "32 vector registers");
    std::memcpy(r->x, c.x, sizeof r->x);
    r->sp = c.sp;
    r->pc = c.pc;
    r->nzcv = c.nzcv;
    r->fpsr = c.fpsr;
    r->fpcr = c.fpcr;
    std::memcpy(r->v, c.v, sizeof r->v);
}
void set_registers(Cpu& c, const Registers& r) {
    std::memcpy(c.x, r.x, sizeof r.x);
    c.sp = r.sp;
    c.pc = r.pc;
    c.nzcv = r.nzcv;
    c.fpsr = r.fpsr;
    c.fpcr = r.fpcr;
    std::memcpy(c.v, r.v, sizeof r.v);
    c.excl_valid = false;
}

void open_landing(ThreadState& ts, Landing& l) {
    l.outer = ts.landing;
    l.depth = ts.depth;
    l.jits_running = ts.jits_running;
    l.entry_sp = ts.entry_sp;
    ts.landing = &l;
}
void close_landing(ThreadState& ts, const Landing& l) { ts.landing = l.outer; }

// The nested runs above `depth` were left: their engines are not in use any more. One that was making a
// host call from inside its generated code cannot be entered again, and is dropped.
void give_up_runs(ThreadState& ts, int depth, size_t jits_running, uint64_t entry_sp) {
    for (size_t i = jits_running; i < ts.jits_running; ++i) {
        if (ts.jits[i]->running) {
            ts.stats.jit_exits += ts.jits[i]->exits;
            ts.stats.interp_insns += ts.jits[i]->interp_insns;
            ts.jits.resize(i);
            break;
        }
    }
    ts.depth = depth;
    ts.jits_running = jits_running;
    ts.entry_sp = entry_sp;
}

// The thread arrived at `l`, which is closed: ts.cpu is what goes on.
void landed(ThreadState& ts, const Landing& l) {
    close_landing(ts, l);
    give_up_runs(ts, l.depth, l.jits_running, l.entry_sp);
    set_registers(ts.cpu, ts.next);
    if (ts.jits_running) ts.jits[ts.jits_running - 1]->take_all = true;
}

// A signal handler of arm64 code that runs (call_handler).
struct HandlerCall {
    JumpBuffer jump;
    HandlerCall* outer;
    uint64_t lo, hi;  // the guest stack it has
    // What it interrupted.
    int depth;
    size_t jits_running;
    uint64_t entry_sp, sp;
    Landing* landing;
    Registers* left;  // where its longjmp went, for the caller
};

// After a longjmp: when it went to a frame outside the signal handler that runs, the handler is over, and
// call_handler returns with the registers.
__attribute__((noinline)) void leave_handler(const Cpu& c) {
    ThreadState& ts = *t_state;
    if (&c != &ts.cpu || !ts.handler || (c.sp > ts.handler->lo && c.sp < ts.handler->hi)) return;
    copy_registers(&ts.next, c);
    winapk_arm64_longjmp(&ts.handler->jump);
}

uint32_t run_translated(ThreadState& ts, AotFn fn) {
    Landing l;
    open_landing(ts, l);
    if (winapk_arm64_setjmp(&l.jump)) {
        ThreadState& self = *t_state;
        landed(self, *self.target);
        return kAotBail;
    }
    const uint32_t end = aot_run(fn, &ts.cpu);
    close_landing(ts, l);
    return end;
}

void interpret() {
    Landing l;
    if (winapk_arm64_setjmp(&l.jump)) landed(*t_state, *t_state->target);
    open_landing(*t_state, l);
    run(t_state->cpu);
    close_landing(*t_state, l);
}

// Runs ts.cpu from its pc until it returns to its stop_pc.
void execute(ThreadState& ts) {
    const Engine engine = g_engine.load(std::memory_order_relaxed);
    if (engine == Engine::kAot) {
        if (AotFn fn = aot_lookup(ts.cpu.pc)) {
            ++ts.stats.aot_entries;
            // Done is a return; only one to stop_pc ends the call. A guest
            // function that returns somewhere else (an exception's landing
            // pad, a longjmp) goes on from there.
            if (run_translated(ts, fn) == kAotDone && ts.cpu.pc == ts.cpu.stop_pc) return;
            ++ts.stats.aot_bails;  // on from ts.cpu.pc
        }
    }
    if (engine != Engine::kInterpreter && jit_built()) {
        if (ts.jits_running == ts.jits.size() && !ts.jit_failed) {
            std::unique_ptr<JitEngine> jit = make_jit_engine(ts.cpu, ts.jits.empty());
            if (jit) ts.jits.push_back(std::move(jit));
            else ts.jit_failed = true;
        }
        if (ts.jits_running < ts.jits.size()) {
            JitEngine& jit = *ts.jits[ts.jits_running];
            ++ts.jits_running;
            jit.depth = ts.depth;
            jit.running = true;
            jit.run(ts.cpu);
            jit.running = false;
            --ts.jits_running;
            return;
        }
    }
    interpret();
}

ThreadState& thread_state() {
    if (!t_state) t_state.reset(new ThreadState());
    return *t_state;
}

// ---- describing guest addresses in messages --------------------------------------

std::string where(uint64_t pc) {
    char buf[512];
    GuestLinker* linker = GuestLinker::process();
    GuestLinker::AddrInfo info;
    if (linker && linker->describe(reinterpret_cast<const void*>(pc), &info)) {
        const uint64_t off = pc - reinterpret_cast<uint64_t>(info.base);
        if (info.symbol) {
            std::snprintf(buf, sizeof buf, "%s+0x%llx (%s+0x%llx)", info.file, static_cast<unsigned long long>(off),
                          info.symbol,
                          static_cast<unsigned long long>(pc - reinterpret_cast<uint64_t>(info.symbol_addr)));
        } else {
            std::snprintf(buf, sizeof buf, "%s+0x%llx", info.file, static_cast<unsigned long long>(off));
        }
    } else {
        std::snprintf(buf, sizeof buf, "0x%llx", static_cast<unsigned long long>(pc));
    }
    return buf;
}

// The end of the app at a fault no handler of its took: the crash, with where the code was.
[[noreturn]] void stopped(Cpu& c, uint32_t insn, const char* what) {
    std::fprintf(stderr, "[win.apk] arm64 guest stopped: %s, instruction 0x%08x at %s (lr %s)\n", what, insn,
                 where(c.pc).c_str(), where(c.x[30]).c_str());
    std::fflush(stderr);
    std::abort();
}

// An instruction that traps: SIGTRAP for a BRK, SIGILL for one that is undefined, to the app's handler.
void fault(Cpu& c, uint32_t insn, const char* what) {
    if (t_state && &c == &t_state->cpu) {
        const bool brk = (insn & 0xffe0001f) == 0xd4200000;
        bionic::signal_deliver_arm64_trap(brk, c.pc);
    }
    stopped(c, insn, what);
}

void svc(Cpu& c, uint32_t) {
    // An app self-protection SDK that terminates the process from its own code (a raw exit_group /
    // exit SVC inside its library, bypassing libc) is defused here: the app is running normally and
    // only the protector's enforcement thread wants it dead, so that thread is parked and the process
    // lives. A normal exit goes through libc (a host call), not this path. See protector_compat.h.
    // Only once the app has a window and not on its main thread (protector_park_allowed); otherwise the
    // exit goes through, so no process is ever left without a window to close.
    if ((c.x[8] == 93 || c.x[8] == 94) && is_protector_self_terminate(c.pc)) {
        const uint32_t self = GetCurrentThreadId();
        if (protector_park_allowed(self)) {
            std::fprintf(stderr, "[win.apk] app self-protection called exit(%lld) from its own code; "
                                 "parking that thread, the app keeps running (protector_compat)\n",
                         static_cast<long long>(c.x[0]));
            std::fflush(stderr);
            for (;;) SleepEx(INFINITE, TRUE);  // never returns into the protector
        }
        std::fprintf(stderr, "[win.apk] app self-protection called exit(%lld) from its own code %s; "
                             "letting it exit (protector_compat)\n",
                     static_cast<long long>(c.x[0]),
                     self == protector_compat_detail::g_main_thread.load() ? "on the main thread"
                                                                           : "before the first frame");
        std::fflush(stderr);
    }
    uint64_t result;
    if (linux_syscall(c.x[8], c.x, &result)) {  // arm64_abi.cpp
        c.x[0] = result;
        return;
    }
    // As a kernel without the call would: ENOSYS, which code that probes for
    // newer calls handles. Reported once per call number.
    static std::mutex lock;
    static std::set<uint64_t> reported;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (reported.insert(c.x[8]).second) {
            std::fprintf(stderr,
                         "[win.apk] arm64 guest made a raw Linux system call %llu at %s; not supported, "
                         "returning ENOSYS\n",
                         static_cast<unsigned long long>(c.x[8]), where(c.pc - 4).c_str());
            std::fflush(stderr);
        }
    }
    c.x[0] = static_cast<uint64_t>(-38);  // -ENOSYS
}

// ---- va_list ------------------------------------------------------------------

// AAPCS64's va_list (Arm's "Procedure Call Standard", appendix B).
struct AapcsVaList {
    const uint8_t* stack;   // next stack argument
    const uint8_t* gr_top;  // end of the general register save area
    const uint8_t* vr_top;  // end of the FP/SIMD register save area
    int32_t gr_offs;        // negative offset from gr_top of the next GP register (0: none left)
    int32_t vr_offs;        // the same for the FP/SIMD registers, 16 bytes each
};

// Stack words a converted va_list carries: JNI's limit of 255 method arguments,
// all of them on the stack. WhatsApp's simplejni passes 79 to
// CallStaticLongMethodV; with 32 here, arguments past the 37th were read from
// past the copy and the JVM died on a garbage reference (#412).
constexpr size_t kOverflowWords = 256;
// When the va_list's stack area is not on this thread's guest stack, the copy
// cannot be bounded by its top: the old fixed amount.
constexpr size_t kOverflowWordsUnbounded = 32;

// A System V va_list holding the same remaining arguments, with the storage
// it points into.
struct SysvVaStorage {
    SysVVaList va;
    alignas(16) uint8_t reg_save[176];
    uint64_t overflow[2 + kOverflowWords];
};

// How many words of the guest's stack arguments to copy from `stack`: up to
// the top of this thread's guest stack (its slack included, which is mapped),
// at most kOverflowWords. The argument count is not known here, so this reads
// what may follow the arguments, never past the stack's end.
size_t overflow_words(const uint8_t* stack) {
    const ThreadState* ts = t_state.get();
    const auto p = reinterpret_cast<uint64_t>(stack);
    if (ts && ts->stack && p >= reinterpret_cast<uint64_t>(ts->stack) + kStackGuard &&
        p < ts->stack_top + kStackSlack) {
        return std::min<size_t>(kOverflowWords, (ts->stack_top + kStackSlack - p) / 8);
    }
    return kOverflowWordsUnbounded;
}

void convert_va_list(const AapcsVaList* a, SysvVaStorage* s) {
    std::memset(&s->va, 0, sizeof(s->va));
    std::memset(s->reg_save, 0, sizeof(s->reg_save));
    const int gp_left = a->gr_offs < 0 ? -a->gr_offs / 8 : 0;   // at most 8
    const int fp_left = a->vr_offs < 0 ? -a->vr_offs / 16 : 0;  // at most 8
    const int gp_in_regs = std::min(gp_left, 6);
    const uint8_t* gp = a->gr_top + a->gr_offs;
    s->va.gp_offset = static_cast<uint32_t>(48 - 8 * gp_in_regs);
    std::memcpy(s->reg_save + s->va.gp_offset, gp, 8 * static_cast<size_t>(gp_in_regs));
    s->va.fp_offset = static_cast<uint32_t>(176 - 16 * fp_left);
    std::memcpy(s->reg_save + s->va.fp_offset, a->vr_top + a->vr_offs, 16 * static_cast<size_t>(fp_left));
    // Arguments System V would have read from registers but AAPCS64 had room
    // for (the 7th and 8th GP ones) come first in the overflow area.
    const int extra = gp_left - gp_in_regs;
    std::memcpy(s->overflow, gp + 8 * gp_in_regs, 8 * static_cast<size_t>(extra));
    const size_t words = a->stack ? overflow_words(a->stack) : 0;
    if (words) std::memcpy(s->overflow + extra, a->stack, 8 * words);
    std::memset(s->overflow + extra + words, 0, 8 * (kOverflowWords - words));
    s->va.overflow_arg_area = reinterpret_cast<uint8_t*>(s->overflow);
    s->va.reg_save_area = s->reg_save;
}

// Host functions whose arguments the bridge rewrites: a va_list to convert,
// or guest function pointers to hand over as host_callable() entries, so the
// host calls them without an execute fault (an exception costs microseconds;
// qsort calls its comparator a million times).
struct HostFunction {
    int va_list = -1;           // argument index, or -1
    uint8_t guest_fn_args = 0;  // bit i: argument i is a guest function pointer
};

SRWLOCK g_host_functions_lock = SRWLOCK_INIT;
std::unordered_map<uint64_t, HostFunction> g_host_functions;

HostFunction host_function(uint64_t fn) {
    AcquireSRWLockShared(&g_host_functions_lock);
    auto it = g_host_functions.find(fn);
    const HostFunction r = it == g_host_functions.end() ? HostFunction{} : it->second;
    ReleaseSRWLockShared(&g_host_functions_lock);
    return r;
}

// ---- functions that act on the guest's own registers ----------------------------------
//
// setjmp and longjmp save and restore the caller's registers, so the host's
// cannot stand in for them: an arm64 library's imports of these names are
// bound to marker addresses (guest_intrinsic) that host_call handles here.
// The jmp_buf layout is private to the pair; bionic's arm64 jmp_buf has room
// for 32 words and this uses 24: x19..x30, sp, d8..d15, a check word, and the
// signal mask with whether it was saved.
// strtold is here too, for its result: a binary128 in all of q0. And mallinfo, for
// its: a struct of ten size_t that AAPCS64 returns through the indirect result
// register x8, where the x86_64 shim takes a hidden first argument (rdi, which
// the bridge fills from x0).

// The TLSDESC resolver is one too: AArch64's TLSDESC call may change only x0
// (and lr, flags), where a host call also writes x1 and v0.

// And <fenv.h> (#334): the floating-point environment arm64 code computes under
// is its own FPCR and FPSR, not the host's x87 and MXCSR the shim's functions
// read, and bionic's arm64 fenv_t is 8 bytes, {FPCR, FPSR}, where the shim's
// x86_64 one is 32: fegetenv wrote 24 bytes past the caller's. These do what
// bionic's libm/arm64/fenv.c does, with arm64's values: FE_INVALID 0x01 ...
// FE_INEXACT 0x10 are FPSR's cumulative bits, the rounding modes 0..3 are
// FPCR.RMode (bits 22-23); no exception traps.

enum Intrinsic {
    kSetjmp, kSetjmpNoMask, kSigsetjmp, kLongjmp, kStrtold, kTlsDesc, kMallinfo,
    kFeClearExcept, kFeGetExceptFlag, kFeSetExceptFlag, kFeRaiseExcept, kFeTestExcept, kFeGetRound, kFeSetRound,
    kFeGetEnv, kFeSetEnv, kFeHoldExcept, kFeUpdateEnv, kFeEnableExcept, kFeDisableExcept, kFeGetExcept,
    kIntrinsicCount
};
const uint8_t g_intrinsics[kIntrinsicCount] = {};
constexpr uint64_t kJmpBufMagic = 0x77696e61706b6a62ull;  // "winapkjb"

constexpr uint32_t kFeAllExcept = 0x1f;
constexpr int kRModeShift = 22;
constexpr uint32_t kRModeMask = 3u << kRModeShift;
struct A64Fenv {  // bionic's arm64 fenv_t
    uint32_t control, status;
};

// One <fenv.h> function on the caller's FPCR and FPSR; its result in x0.
int64_t run_fenv(Cpu& c, Intrinsic kind) {
    const int excepts = static_cast<int>(c.x[0]) & static_cast<int>(kFeAllExcept);
    auto* env = reinterpret_cast<A64Fenv*>(c.x[0]);
    switch (kind) {
        case kFeClearExcept: c.fpsr &= ~static_cast<uint32_t>(excepts); return 0;
        case kFeRaiseExcept: c.fpsr |= static_cast<uint32_t>(excepts); return 0;
        case kFeTestExcept: return static_cast<int64_t>(c.fpsr & static_cast<uint32_t>(excepts));
        case kFeGetExceptFlag: {  // (fexcept_t* flagp, int excepts): fexcept_t is 32 bits
            const uint32_t e = static_cast<uint32_t>(c.x[1]) & kFeAllExcept;
            *reinterpret_cast<uint32_t*>(c.x[0]) = c.fpsr & e;
            return 0;
        }
        case kFeSetExceptFlag: {  // (const fexcept_t* flagp, int excepts)
            const uint32_t e = static_cast<uint32_t>(c.x[1]) & kFeAllExcept;
            c.fpsr = (c.fpsr & ~e) | (*reinterpret_cast<const uint32_t*>(c.x[0]) & e);
            return 0;
        }
        case kFeGetRound: return static_cast<int64_t>((c.fpcr & kRModeMask) >> kRModeShift);
        case kFeSetRound: {
            const uint32_t round = static_cast<uint32_t>(c.x[0]);
            if (round > 3) return -1;
            c.fpcr = (c.fpcr & ~kRModeMask) | (round << kRModeShift);
            return 0;
        }
        case kFeGetEnv: *env = {c.fpcr, c.fpsr}; return 0;
        case kFeSetEnv: c.fpcr = env->control; c.fpsr = env->status; return 0;
        case kFeHoldExcept:
            *env = {c.fpcr, c.fpsr};
            c.fpsr &= ~kFeAllExcept;
            return 0;
        case kFeUpdateEnv: {
            const uint32_t raised = c.fpsr & kFeAllExcept;
            c.fpcr = env->control;
            c.fpsr = env->status | raised;
            return 0;
        }
        case kFeEnableExcept: return -1;  // arm64 Android has no trapping exceptions
        case kFeDisableExcept: case kFeGetExcept: default: return 0;
    }
}

void host_call(Cpu& c, uint64_t target);

bool run_intrinsic(Cpu& c, uint64_t target) {
    const uint64_t base = reinterpret_cast<uint64_t>(g_intrinsics);
    if (target < base || target >= base + kIntrinsicCount) return false;
    const auto kind = static_cast<Intrinsic>(target - base);
    if (kind >= kFeClearExcept) {
        c.x[0] = static_cast<uint64_t>(run_fenv(c, kind));
        c.pc = c.x[30];
        return true;
    }
    uint64_t* buf = reinterpret_cast<uint64_t*>(c.x[0]);
    switch (kind) {
        case kTlsDesc: {
            // x0 = the descriptor ElfImage filled: {this resolver, &(module,
            // offset)}. The answer is the variable's address minus TPIDR_EL0,
            // which the caller adds back (mrs xN, tpidr_el0; add x0, xN, x0).
            const auto* arg = reinterpret_cast<const TlsIndex*>(buf[1]);
            c.x[0] = reinterpret_cast<uint64_t>(tls_get_addr(arg)) - c.tpidr;
            c.pc = c.x[30];
            break;
        }
        case kStrtold: {
            // strtold returns its binary128 in all of q0; the bridge's call
            // carries back only the low half of xmm0. The shim's strtold
            // (bionic/string.cpp) returns the whole value in xmm0.
            typedef long long Quad __attribute__((vector_size(16)));
            using Fn = Quad(__attribute__((sysv_abi))*)(const char*, char**);
            static const auto fn = reinterpret_cast<Fn>(mini_bionic_resolve("strtold"));
            const Quad q = fn(reinterpret_cast<const char*>(c.x[0]), reinterpret_cast<char**>(c.x[1]));
            c.v[0] = VReg{};
            c.v[0].d[0] = static_cast<uint64_t>(q[0]);
            c.v[0].d[1] = static_cast<uint64_t>(q[1]);
            c.pc = c.x[30];
            break;
        }
        case kMallinfo: {
            // Called as a plain function, the shim wrote its 80 bytes wherever the
            // caller's x0 happened to point: Chrome's memory metrics (it asks every
            // few seconds) corrupted the browser's heap, the JVM's among it, and the
            // app ended at a random place a minute in.
            struct Mallinfo {
                uint64_t field[10];
            };
            using Fn = Mallinfo(__attribute__((sysv_abi))*)();
            static const auto fn = reinterpret_cast<Fn>(mini_bionic_resolve("mallinfo"));
            const Mallinfo m = fn ? fn() : Mallinfo{};
            if (c.x[8]) std::memcpy(reinterpret_cast<void*>(c.x[8]), &m, sizeof(m));
            c.pc = c.x[30];
            break;
        }
        case kSetjmp:  // sigsetjmp(env, 1) in Bionic, and _setjmp sigsetjmp(env, 0)
        case kSetjmpNoMask:
        case kSigsetjmp:
            buf[22] = kind == kSetjmp || (kind == kSigsetjmp && uint32_t(c.x[1]));
            buf[23] = buf[22] ? bionic::signal_mask_of_current_thread() : 0;
            std::memcpy(buf, &c.x[19], 12 * sizeof(uint64_t));
            buf[12] = c.sp;
            for (int i = 0; i < 8; ++i) buf[13 + i] = c.v[8 + i].d[0];
            buf[21] = kJmpBufMagic ^ c.sp;
            c.x[0] = 0;
            c.pc = c.x[30];
            break;
        default: {  // longjmp, _longjmp, siglongjmp
            if (buf[21] != (kJmpBufMagic ^ buf[12])) {
                // Bionic's longjmp checks the jmp_buf's checksum and ends in async_safe_fatal with this message:
                // the log's line, the abort message, then abort's SIGABRT, which the app's handler may leave
                // by a siglongjmp of its own, and no SIGILL.
                bionic::log_line(7, "libc", "setjmp checksum mismatch");
                bionic::set_abort_message("setjmp checksum mismatch");
                host_call(c, reinterpret_cast<uint64_t>(mini_bionic_resolve("abort")));
                return true;
            }
            const uint64_t value = uint32_t(c.x[1]);
            std::memcpy(&c.x[19], buf, 12 * sizeof(uint64_t));
            c.sp = buf[12];
            for (int i = 0; i < 8; ++i) {
                c.v[8 + i] = VReg{};
                c.v[8 + i].d[0] = buf[13 + i];
            }
            c.x[0] = value ? value : 1;
            c.pc = c.x[30];
            if (buf[22]) bionic::signal_set_mask_of_current_thread(buf[23]);
            leave_handler(c);
            break;
        }
    }
    return true;
}

// ---- guest -> host ----------------------------------------------------------------

// WINAPK_ARM64_STACKWATCH=1: which host functions write into the guest's
// stack above its sp, and how far. A host function that writes more of a
// struct than bionic's layout has (the guest passed a stack object) corrupts
// the caller's frame: saved registers, the stack protector's canary. Each
// target is reported when its furthest write grows, as an offset into
// winapk-runtime.exe (llvm-symbolizer names it).
bool stack_watch() {
    static const bool on = GetEnvironmentVariableA("WINAPK_ARM64_STACKWATCH", nullptr, 0) > 0;
    return on;
}

template <typename Call> void watch_stack_around(const Cpu& c, uint64_t target, Call call) {
    constexpr size_t kWindow = 4096;
    const ThreadState& ts = *t_state;
    const uint64_t top = ts.stack_top + kStackSlack;
    if (c.sp >= top || c.sp < reinterpret_cast<uint64_t>(ts.stack)) {  // a nested run's stack: not watched
        call();
        return;
    }
    const size_t n = std::min<uint64_t>(kWindow, top - c.sp);
    std::vector<uint8_t> before(reinterpret_cast<const uint8_t*>(c.sp), reinterpret_cast<const uint8_t*>(c.sp) + n);
    call();
    const auto* now = reinterpret_cast<const uint8_t*>(c.sp);
    size_t hi = 0;
    for (size_t i = 0; i < n; ++i) {
        if (now[i] != before[i]) hi = i + 1;
    }
    if (!hi) return;
    static std::mutex lock;
    static std::unordered_map<uint64_t, size_t> furthest;
    std::lock_guard<std::mutex> hold(lock);
    size_t& f = furthest[target];
    if (hi <= f) return;
    f = hi;
    const uint64_t base = reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr));
    std::fprintf(stderr, "[win.apk] stackwatch: host function exe+0x%llx wrote up to sp+%zu (called from %s)\n",
                 static_cast<unsigned long long>(target - base), hi, where(c.x[30]).c_str());
    std::fflush(stderr);
}

void host_call(Cpu& c, uint64_t target) {
    if (target == 0) {
        // SIGSEGV at address 0 (SEGV_MAPERR), to a handler that may have the guest go on elsewhere. With no
        // handler, or one that returned to the same call, it is the crash a device's SIGSEGV ends in, and
        // never a SIGILL: a device runs the handler again and again there, which nothing is to be had from.
        if (bionic::signal_deliver_access_fault(0, 8)) return;
        stopped(c, 0, "SIGSEGV at address 0, a call through a null function pointer");
    }
    if (run_intrinsic(c, target)) return;
    SysvCallFrame f;
    uint64_t gpr[8];
    std::memcpy(gpr, c.x, sizeof gpr);
    SysvVaStorage va;
    const HostFunction info = host_function(target);
    if (info.va_list >= 0 && info.va_list < 8) {
        convert_va_list(reinterpret_cast<const AapcsVaList*>(gpr[info.va_list]), &va);
        gpr[info.va_list] = reinterpret_cast<uint64_t>(&va.va);
    }
    for (int i = 0; info.guest_fn_args >> i; ++i) {
        if ((info.guest_fn_args >> i) & 1) {
            gpr[i] = reinterpret_cast<uint64_t>(host_callable(reinterpret_cast<void*>(gpr[i])));
        }
    }
    std::memcpy(f.gpr, gpr, sizeof f.gpr);
    for (int i = 0; i < 8; ++i) f.fpr[i] = c.v[i].d[0];
    uint64_t stack[2 + kGuestStackWords];
    stack[0] = gpr[6];
    stack[1] = gpr[7];
    std::memcpy(stack + 2, reinterpret_cast<const void*>(c.sp), sizeof(uint64_t) * kGuestStackWords);
    f.stack = stack;
    f.nstack = 2 + kGuestStackWords;
    const uint64_t lr = c.x[30];
    ThreadState& ts = *t_state;  // host_call runs only under run_guest
    ++ts.stats.host_calls;
    Landing l;
    open_landing(ts, l);
    if (winapk_arm64_setjmp(&l.jump)) {  // a signal handler gave the call up
        landed(*t_state, *t_state->target);
        return;
    }
    if (g_profiling.load(std::memory_order_relaxed)) {
        const uint64_t callbacks0 = ts.callback_ns;
        const uint64_t t0 = now_ns();
        winapk_arm64_call_sysv(reinterpret_cast<const void*>(target), &f);
        ts.stats.host_ns += now_ns() - t0 - (ts.callback_ns - callbacks0);
    } else if (stack_watch()) {
        watch_stack_around(c, target, [&] { winapk_arm64_call_sysv(reinterpret_cast<const void*>(target), &f); });
    } else {
        winapk_arm64_call_sysv(reinterpret_cast<const void*>(target), &f);
    }
    close_landing(ts, l);
    c.x[0] = f.rax;
    c.x[1] = f.rdx;
    c.v[0] = VReg{};
    c.v[0].d[0] = f.xmm0;
    c.v[1] = VReg{};
    c.v[1].d[0] = f.xmm1;
    c.pc = lr;
}

// ---- host -> guest ----------------------------------------------------------------

void run_guest(ThreadState& ts, uint64_t pc, const uint64_t gpr[8], const uint64_t fpr[8], const uint64_t* stack_args,
               size_t nstack, uint64_t* x0, uint64_t* x1, uint64_t* d0) {
    Cpu& c = ts.cpu;
    const bool nested = ts.depth > 0;
    std::optional<Cpu> saved;
    if (nested) saved.emplace(c);
    uint64_t sp = nested ? c.sp : ts.stack_top;
    if (nstack) {
        sp = (sp - 8 * nstack) & ~uint64_t{15};
        std::memcpy(reinterpret_cast<void*>(sp), stack_args, 8 * nstack);
    }
    c.sp = sp;
    const uint64_t outer_entry_sp = std::exchange(ts.entry_sp, sp);
    std::memcpy(c.x, gpr, 8 * sizeof(uint64_t));
    for (int i = 0; i < 8; ++i) {
        c.v[i] = VReg{};
        c.v[i].d[0] = fpr ? fpr[i] : 0;
    }
    c.x[30] = c.stop_pc = return_address();
    c.pc = pc;
    c.excl_valid = false;
    ++ts.stats.guest_entries;
    ++ts.depth;
    if (g_profiling.load(std::memory_order_relaxed)) {
        // A callback's time counts against the host call it runs under, so
        // that call's host time leaves it out; the callbacks below this one
        // are inside it already.
        const uint64_t callbacks0 = ts.callback_ns;
        const uint64_t t0 = now_ns();
        execute(ts);
        const uint64_t dt = now_ns() - t0;
        ts.callback_ns = callbacks0 + dt;
        if (!nested) ts.stats.run_ns += dt;
    } else {
        execute(ts);
    }
    --ts.depth;
    ts.entry_sp = outer_entry_sp;
    *x0 = c.x[0];
    if (x1) *x1 = c.x[1];
    if (d0) *d0 = c.v[0].d[0];
    if (saved) c = *saved;
}

PVOID g_veh = nullptr;

// A host call into arm64 code faults on the first instruction fetch, because
// guest text is never mapped executable. Resume in the System V entry stub
// instead, with the target in r10: the call's return address is already on
// the stack and its arguments are still in registers.
LONG CALLBACK execute_fault_handler(EXCEPTION_POINTERS* ep) {
    const EXCEPTION_RECORD* r = ep->ExceptionRecord;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    if (r->ExceptionInformation[0] != 8 /* EXCEPTION_EXECUTE_FAULT */) {
        // WINAPK_ARM64_FAULTS=1, with the interpreter (whose pc is exact):
        // name the guest instruction behind a bad load or store before the
        // process goes down. Off by default: the JVM and the JIT's fastmem
        // take access violations on purpose.
        static const bool trace = GetEnvironmentVariableA("WINAPK_ARM64_FAULTS", nullptr, 0) > 0;
        // ... and any bad access from the runtime's own code (not the JVM's
        // or the JIT's, which take them on purpose), with where it happened.
        const uint64_t base = reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr));
        const uint64_t rip = ep->ContextRecord->Rip;
        if (trace && rip - base < 0x1000000) {
            std::fprintf(stderr, "[win.apk] access violation: %s 0x%llx at exe+0x%llx (caller exe+0x%llx)%s%s\n",
                         r->ExceptionInformation[0] ? "write to" : "read of",
                         static_cast<unsigned long long>(r->ExceptionInformation[1]),
                         static_cast<unsigned long long>(rip - base),
                         static_cast<unsigned long long>(*reinterpret_cast<const uint64_t*>(ep->ContextRecord->Rsp) - base),
                         t_state ? "; guest lr " : "", t_state ? where(t_state->cpu.x[30]).c_str() : "");
            std::fflush(stderr);
        }
        if (trace && t_state && t_state->depth > 0 && g_engine.load() == Engine::kInterpreter) {
            const Cpu& c = t_state->cpu;
            std::fprintf(stderr, "[win.apk] arm64 guest memory fault: %s 0x%llx at %s (lr %s)\n",
                         r->ExceptionInformation[0] ? "write to" : "read of",
                         static_cast<unsigned long long>(r->ExceptionInformation[1]), where(c.pc).c_str(),
                         where(c.x[30]).c_str());
            for (int i = 0; i < 31; ++i) {
                std::fprintf(stderr, "  x%-2d %016llx%s", i, static_cast<unsigned long long>(c.x[i]), i % 4 == 3 ? "\n" : "");
            }
            std::fprintf(stderr, "  sp  %016llx\n", static_cast<unsigned long long>(c.sp));
            std::fflush(stderr);
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    CONTEXT* ctx = ep->ContextRecord;
    if (!is_guest_code(reinterpret_cast<const void*>(ctx->Rip))) {
        // WINAPK_ARM64_FAULTS=1: a jump into memory that is not code at all,
        // and the guest call it came from (the last guest -> host call's lr).
        static const bool trace = GetEnvironmentVariableA("WINAPK_ARM64_FAULTS", nullptr, 0) > 0;
        if (trace) {
            const uint64_t base = reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr));
            const uint64_t ret = *reinterpret_cast<const uint64_t*>(ctx->Rsp);  // the caller, for a call
            std::fprintf(stderr,
                         "[win.apk] execute fault at 0x%llx (exe+0x%llx), called from 0x%llx (exe+0x%llx); guest lr %s\n",
                         static_cast<unsigned long long>(ctx->Rip), static_cast<unsigned long long>(ctx->Rip - base),
                         static_cast<unsigned long long>(ret), static_cast<unsigned long long>(ret - base),
                         t_state ? where(t_state->cpu.x[30]).c_str() : "(no guest state on this thread)");
            std::fflush(stderr);
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    ctx->R10 = ctx->Rip;
    ctx->Rip = reinterpret_cast<DWORD64>(&winapk_arm64_sysv_entry);
    return EXCEPTION_CONTINUE_EXECUTION;
}

// The functions of the Bionic shim that take a va_list or a guest callback.
void register_shim_functions() {
    static const struct {
        const char* name;
        unsigned index;
    } kVaList[] = {
        {"vsnprintf", 3}, {"vsprintf", 2}, {"vasprintf", 2}, {"vfprintf", 2}, {"vprintf", 1},
        {"vswprintf", 3}, {"vfwprintf", 2}, {"vwprintf", 1}, {"vdprintf", 2}, {"__vsprintf_chk", 4}, {"__vsnprintf_chk", 5}, {"__android_log_vprint", 3},
        {"vsscanf", 2}, {"vfscanf", 2}, {"vscanf", 1}, {"vsyslog", 2},
        {"vwarn", 1}, {"vwarnx", 1}, {"verr", 2}, {"verrx", 2},
    };
    // The rewrite goes by address, so a shim function that also stands for
    // a name outside the list (a shared no-op) would have every call under
    // that name rewritten too: say so and leave it alone. vsyslog on the
    // shared no-op turned openlog(ident, 0, 0) into a read of 0x18.
    auto shared = [](const char* name, void* p, auto&& listed) {
        for (const std::string& other : mini_bionic_names_of(p)) {
            if (!listed(other.c_str())) {
                std::fprintf(stderr, "[win.apk] arm64: the shim function for %s also serves %s; its arguments are "
                             "not rewritten\n", name, other.c_str());
                return true;
            }
        }
        return false;
    };
    for (const auto& f : kVaList) {
        void* p = mini_bionic_resolve(f.name);
        if (!p) continue;
        const bool alone = !shared(f.name, p, [&](const char* other) {
            for (const auto& g : kVaList) {
                if (g.index == f.index && std::strcmp(g.name, other) == 0) return true;
            }
            return false;
        });
        if (alone) register_va_list_function(p, f.index);
    }
    // And those that take a guest callback, with its argument index.
    static const struct {
        const char* name;
        unsigned index;
    } kCallbacks[] = {
        {"qsort", 3}, {"bsearch", 4}, {"pthread_create", 2}, {"pthread_once", 1}, {"pthread_key_create", 1},
        {"__cxa_atexit", 0}, {"at_quick_exit", 0}, {"__system_property_read_callback", 1}, {"ALooper_addFd", 4},
        {"__pthread_cleanup_push", 1}, {"scandir", 2}, {"scandir", 3}, {"scandir64", 2}, {"scandir64", 3},
        {"scandirat", 3}, {"scandirat", 4}, {"scandirat64", 3}, {"scandirat64", 4},
    };
    for (const auto& f : kCallbacks) {
        void* p = mini_bionic_resolve(f.name);
        if (!p) continue;
        const bool is_shared = shared(f.name, p, [&](const char* other) {
            for (const auto& g : kCallbacks) {
                if (g.index == f.index && std::strcmp(g.name, other) == 0) return true;
            }
            return false;
        });
        if (is_shared) continue;
        AcquireSRWLockExclusive(&g_host_functions_lock);
        g_host_functions[reinterpret_cast<uint64_t>(p)].guest_fn_args |= static_cast<uint8_t>(1u << f.index);
        ReleaseSRWLockExclusive(&g_host_functions_lock);
    }
}

// A host call that reads or writes more of the guest's registers than the
// argument and result ones: setjmp and longjmp, <fenv.h>'s on FPCR and FPSR
// (and the null-pointer fault, which reports them). The JIT stops for these
// and makes every other host call from inside its generated code
// (Hooks::full_state_call).
bool full_state_call(uint64_t target) {
    const uint64_t base = reinterpret_cast<uint64_t>(g_intrinsics);
    return target == 0 || (target >= base && target < base + kIntrinsicCount);
}

// Hooks::plain_host.
bool plain_host(uint64_t target) {
    uint64_t lo, hi;
    // The bridge's return address is where a guest call ends, not a function.
    if (target == return_address() || full_state_call(target) || code_range(target, &lo, &hi)) return false;
    const HostFunction info = host_function(target);
    return info.va_list < 0 && info.guest_fn_args == 0;
}

// Hooks::code_written: every thread's JIT drops what it compiled there, and a
// translation of that library is retired (arm64_aot.h).
void code_written(uint64_t addr) {
    jit_code_written(addr);
    aot_code_written(addr);
}

// Hooks::aot_entry: translated code, while the engine uses it.
AotFn aot_entry(uint64_t pc) {
    return g_engine.load(std::memory_order_relaxed) == Engine::kAot ? aot_lookup(pc) : nullptr;
}

// WINAPK_ARM64_STATS=1: the totals at exit, for finding where an app's time
// goes. Threads still running then are not counted.
void print_stats() {
    const Stats s = stats();
    {
        // The threads still running, busiest first: a thread that stays in
        // guest code (a JS engine, a game loop) is where an app's time goes.
        std::lock_guard<std::mutex> hold(g_stats_lock);
        std::vector<std::pair<Stats, DWORD>> live;
        for (ThreadState* t : g_live) live.emplace_back(t->totals(), t->thread_id);
        std::sort(live.begin(), live.end(), [](const auto& a, const auto& b) { return a.first.run_ns > b.first.run_ns; });
        for (size_t i = 0; i < live.size() && i < 8; ++i) {
            const Stats& t = live[i].first;
            std::fprintf(stderr,
                         "[win.apk] arm64 stats, thread %lu: %.1f ms in guest calls, %.1f ms of it in host functions; "
                         "%llu guest entries, %llu host calls, %llu JIT exits, %llu interpreted instructions\n",
                         live[i].second, static_cast<double>(t.run_ns) / 1e6, static_cast<double>(t.host_ns) / 1e6,
                         static_cast<unsigned long long>(t.guest_entries), static_cast<unsigned long long>(t.host_calls),
                         static_cast<unsigned long long>(t.jit_exits), static_cast<unsigned long long>(t.interp_insns));
        }
    }
    const double run_ms = static_cast<double>(s.run_ns) / 1e6, host_ms = static_cast<double>(s.host_ns) / 1e6;
    std::fprintf(stderr,
                 "[win.apk] arm64 stats (%s): %.1f ms in guest calls, of which %.1f ms in host functions and %.1f ms "
                 "in arm64 code; %llu guest entries (%llu into AOT code, %llu of them went on in the JIT), "
                 "%llu host calls, %llu JIT exits, %llu interpreted instructions\n",
                 engine() == Engine::kAot ? "AOT" : engine() == Engine::kJit ? "JIT" : "interpreter", run_ms, host_ms,
                 run_ms - host_ms, static_cast<unsigned long long>(s.guest_entries),
                 static_cast<unsigned long long>(s.aot_entries), static_cast<unsigned long long>(s.aot_bails),
                 static_cast<unsigned long long>(s.host_calls), static_cast<unsigned long long>(s.jit_exits),
                 static_cast<unsigned long long>(s.interp_insns));
    std::fflush(stderr);
}

}  // namespace

}  // namespace winapk::arm64

extern "C" WINAPK_GUEST_ABI void winapk_arm64_dispatch(uint64_t pc, CallbackFrame* frame) {
    using namespace winapk::arm64;
    ThreadState& ts = thread_state();
    uint64_t gpr[8];
    std::memcpy(gpr, frame->gpr, sizeof frame->gpr);
    gpr[6] = frame->stack_args[0];
    gpr[7] = frame->stack_args[1];
    const uint64_t* words = frame->stack_args + 2;
    const ULONG_PTR at = reinterpret_cast<ULONG_PTR>(words);
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    const size_t left = high > at ? (high - at) / 8 : 0;
    run_guest(ts, pc, gpr, frame->fpr, words, std::min(kCallbackStackWords, left), &frame->rax, &frame->rdx,
              &frame->xmm0);
}

namespace winapk::arm64 {

void init() {
    static const bool done = [] {
        Hooks h;
        h.code_range = code_range;
        h.host_call = host_call;
        h.full_state_call = full_state_call;
        h.aot_entry = aot_entry;
        h.plain_host = plain_host;
        h.code_written = code_written;
        h.svc = svc;
        h.fault = fault;
        set_hooks(h);
        g_veh = AddVectoredExceptionHandler(1, execute_fault_handler);
        register_shim_functions();
        if (GetEnvironmentVariableA("WINAPK_ARM64_STATS", nullptr, 0) > 0) {
            set_profiling(true);
            std::atexit(print_stats);
        }
        return true;
    }();
    (void)done;
}

void register_code(const void* start, size_t size) {
    init();
    const uint64_t lo = reinterpret_cast<uint64_t>(start);
    AcquireSRWLockExclusive(&g_ranges_lock);
    g_ranges.push_back({lo, lo + size});
    ReleaseSRWLockExclusive(&g_ranges_lock);
}

void unregister_code(const void* start) {
    const uint64_t lo = reinterpret_cast<uint64_t>(start);
    AcquireSRWLockExclusive(&g_ranges_lock);
    g_ranges.erase(std::remove_if(g_ranges.begin(), g_ranges.end(), [&](const Range& r) { return r.lo == lo; }),
                   g_ranges.end());
    ReleaseSRWLockExclusive(&g_ranges_lock);
}

bool is_guest_code(const void* p) {
    uint64_t lo, hi;
    return code_range(reinterpret_cast<uint64_t>(p), &lo, &hi);
}

void* guest_intrinsic(const char* name) {
    static const struct {
        const char* name;
        Intrinsic kind;
    } kNames[] = {
        {"setjmp", kSetjmp}, {"_setjmp", kSetjmpNoMask}, {"sigsetjmp", kSigsetjmp},
        {"longjmp", kLongjmp}, {"_longjmp", kLongjmp}, {"siglongjmp", kLongjmp},
        {"strtold", kStrtold}, {"strtold_l", kStrtold},
        {"mallinfo", kMallinfo},
        {"feclearexcept", kFeClearExcept}, {"fegetexceptflag", kFeGetExceptFlag},
        {"fesetexceptflag", kFeSetExceptFlag}, {"feraiseexcept", kFeRaiseExcept}, {"fetestexcept", kFeTestExcept},
        {"fegetround", kFeGetRound}, {"fesetround", kFeSetRound}, {"fegetenv", kFeGetEnv}, {"fesetenv", kFeSetEnv},
        {"feholdexcept", kFeHoldExcept}, {"feupdateenv", kFeUpdateEnv}, {"feenableexcept", kFeEnableExcept},
        {"fedisableexcept", kFeDisableExcept}, {"fegetexcept", kFeGetExcept},
        {"__winapk_tlsdesc", kTlsDesc},  // ElfImage's R_AARCH64_TLSDESC, never an import
    };
    for (const auto& n : kNames) {
        if (std::strcmp(n.name, name) == 0) return const_cast<uint8_t*>(&g_intrinsics[n.kind]);
    }
    return nullptr;
}

bool set_engine(Engine e) {
    if (e == Engine::kJit && !jit_built()) return false;
    g_engine.store(e);
    return true;
}

Engine engine() { return g_engine.load(); }

Stats stats() {
    std::lock_guard<std::mutex> hold(g_stats_lock);
    Stats s = g_exited;
    for (ThreadState* t : g_live) add(s, t->totals());
    return s;
}

void print_stats_if_enabled() {
    if (GetEnvironmentVariableA("WINAPK_ARM64_STATS", nullptr, 0) > 0) print_stats();
}

void set_profiling(bool on) { g_profiling.store(on); }

uint64_t call(const void* fn, const uint64_t* args, size_t nargs) {
    init();
    uint64_t gpr[8] = {};
    if (nargs > 8) nargs = 8;
    if (nargs) std::memcpy(gpr, args, 8 * nargs);
    uint64_t x0 = 0;
    run_guest(thread_state(), reinterpret_cast<uint64_t>(fn), gpr, nullptr, nullptr, 0, &x0, nullptr, nullptr);
    return x0;
}

void set_stack_request(size_t bytes, void* stack) {
    t_stack_request = bytes;
    t_made_stack = static_cast<uint8_t*>(stack);
}
void* make_stack(size_t bytes) { return new_guest_stack(bytes); }
void free_stack(void* stack) { VirtualFree(stack, 0, MEM_RELEASE); }

bool current_guest_stack(uint64_t* lo, uint64_t* hi) {
    // depth > 0: a guest run is under way on this thread, so the caller is
    // guest code (or a host function it called), whose sp is on this stack.
    if (!t_state || t_state->depth == 0) return false;
    *lo = reinterpret_cast<uint64_t>(t_state->stack) + kStackGuard;
    *hi = *lo + t_state->stack_size;
    return true;
}

uint64_t guest_return_address() { return t_state && t_state->depth > 0 ? t_state->cpu.x[30] : 0; }

namespace {
// ts.cpu with every register, when the JIT makes a host call for it.
void whole_registers(ThreadState& ts, Registers* r) {
    if (ts.jits_running && ts.jits[ts.jits_running - 1]->depth == ts.depth) ts.jits[ts.jits_running - 1]->sync(ts.cpu);
    copy_registers(r, ts.cpu);
}
}  // namespace

bool interrupted_registers(Registers* r) {
    if (!t_state || t_state->depth == 0) return false;
    whole_registers(*t_state, r);
    r->pc = r->x[30];
    return true;
}

uint64_t guest_pc() { return t_state ? t_state->cpu.pc : 0; }

FaultPlace fault_place(uint64_t rip, Registers* r) {
    if (!t_state || t_state->depth == 0) return FaultPlace::kNone;
    if (jit_access_failed(rip)) return FaultPlace::kAccess;
    uint64_t lo, hi;
    const bool translated = aot_function_at(rip, &lo, &hi);
    whole_registers(*t_state, r);
    if (translated) r->pc = lo;
    return translated ? FaultPlace::kTranslated : FaultPlace::kGuest;
}
uint64_t access_failed_entry(uint64_t rip) { return jit_access_failed(rip); }

bool in_translated_function(uint64_t rip, uint64_t pc) {
    uint64_t lo, hi;
    return aot_function_at(rip, &lo, &hi) && pc >= lo && pc < hi;
}

bool call_handler(const void* fn, const uint64_t args[3], uint64_t stack_lo, uint64_t stack_hi, uint64_t skip,
                  Registers* left) {
    ThreadState& ts = thread_state();
    HandlerCall h;
    h.outer = ts.handler;
    h.depth = ts.depth;
    h.jits_running = ts.jits_running;
    h.entry_sp = ts.entry_sp;
    h.landing = ts.landing;
    h.sp = ts.cpu.sp;
    h.left = left;
    const uint64_t bottom = reinterpret_cast<uint64_t>(ts.stack) + kStackGuard;
    if (stack_hi) {
        h.lo = stack_lo;
        h.hi = stack_hi;
    } else {
        const uint64_t sp = ts.depth ? ts.cpu.sp : ts.stack_top;
        h.lo = bottom;
        h.hi = sp >= bottom + 2 * skip || sp < bottom ? sp - skip : sp;
    }
    if (ts.depth) ts.cpu.sp = h.hi & ~uint64_t{15};
    ts.handler = &h;
    uint64_t gpr[8] = {args[0], args[1], args[2]};
    if (winapk_arm64_setjmp(&h.jump)) {
        ThreadState& self = *t_state;
        const HandlerCall& was = *self.handler;
        self.landing = was.landing;
        give_up_runs(self, was.depth, was.jits_running, was.entry_sp);
        self.cpu.sp = was.sp;
        self.handler = was.outer;
        *was.left = self.next;
        return false;
    }
    uint64_t x0;
    run_guest(ts, reinterpret_cast<uint64_t>(fn), gpr, nullptr, nullptr, 0, &x0, nullptr, nullptr);
    ts.cpu.sp = h.sp;
    ts.handler = h.outer;
    return true;
}

uint64_t prepare_to_go_on(const Registers& r) {
    ThreadState& ts = *t_state;
    const auto on_stack = [&](uint64_t sp) {
        return sp > reinterpret_cast<uint64_t>(ts.stack) && sp <= ts.stack_top + kStackSlack;
    };
    // A frame above the innermost run's belongs to an outer one: a jmp_buf from before the host function
    // that called the guest back.
    const auto above = [&](uint64_t entry_sp) { return on_stack(r.sp) && on_stack(entry_sp) && r.sp > entry_sp; };
    Landing* l = ts.landing;
    if (above(ts.entry_sp)) {
        while (l && (l->depth == ts.depth || above(l->entry_sp))) l = l->outer;
    } else if (l && l->depth != ts.depth) {
        l = nullptr;  // the JIT's code runs, which stops by itself
    }
    if (!l) return 0;
    ts.target = l;
    ts.next = r;
    return reinterpret_cast<uint64_t>(&go_on);
}

bool go_on_here(const Registers& r) {
    ThreadState& ts = *t_state;
    if (prepare_to_go_on(r) && ts.target->depth != ts.depth) return false;
    set_registers(ts.cpu, r);
    return true;
}

void go_on() {
    winapk_arm64_longjmp(&t_state->target->jump);
}

void engine_step(Cpu& c) {
    Landing l;
    open_landing(*t_state, l);
    if (winapk_arm64_setjmp(&l.jump)) {
        landed(*t_state, *t_state->target);
        return;
    }
    step(c);
    close_landing(*t_state, l);
}

uint32_t engine_translated(AotFn fn, Cpu&) { return run_translated(*t_state, fn); }

void engine_access_fault(Cpu&) { bionic::signal_deliver_access_fault(); }

namespace {
std::mutex g_entries_lock;
std::unordered_map<void*, void*> g_entries;   // guest function -> its host_callable entry
std::unordered_set<const void*> g_entry_set;  // those entries
}  // namespace

void* host_callable(void* fn) {
    if (!is_guest_code(fn)) return fn;
    std::lock_guard<std::mutex> hold(g_entries_lock);
    auto it = g_entries.find(fn);
    if (it != g_entries.end()) return it->second;
    void* entry = make_r10_jump(reinterpret_cast<void*>(&winapk_arm64_sysv_entry), reinterpret_cast<uint64_t>(fn));
    if (!entry) return fn;  // the fault path still works
    g_entries.emplace(fn, entry);
    g_entry_set.insert(entry);
    return entry;
}

bool enters_guest_code(const void* fn) {
    if (is_guest_code(fn)) return true;
    std::lock_guard<std::mutex> hold(g_entries_lock);
    return g_entry_set.count(fn) != 0;
}

void register_va_list_function(const void* host_fn, unsigned index) {
    AcquireSRWLockExclusive(&g_host_functions_lock);
    g_host_functions[reinterpret_cast<uint64_t>(host_fn)].va_list = static_cast<int>(index);
    ReleaseSRWLockExclusive(&g_host_functions_lock);
}

}  // namespace winapk::arm64
