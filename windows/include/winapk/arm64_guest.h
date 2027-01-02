// arm64_guest.h -- running Android arm64-v8a code inside the Windows x64 host.
// The engines are in arm64_cpu.h, arm64_jit.h and arm64_aot.h; this is the
// bridge around them.
//
// Where guest code enters the system (PORTING.md, D8) nothing changes for the
// rest of the runtime: ElfImage loads an arm64 library like an x86_64 one,
// GuestLinker links it, and every call between the two worlds keeps the System
// V convention the x86_64 path already uses. The bridge converts at the edge:
//
//   * guest -> host: an arm64 library's imports are bound to the same System V
//     host functions an x86_64 library gets (the Bionic shim, libdl, GL, ...).
//     When the interpreter branches to an address that is not arm64 code, it
//     calls that address as a System V function: x0-x5 go to rdi..r9, x6, x7
//     and the guest's stack arguments to the host stack, v0-v7 to xmm0-xmm7
//     (with al = 8 for variadic callees); rax/rdx/xmm0 come back as x0/x1/v0.
//     That covers every function whose arguments are scalars or pointers,
//     variadic ones included. The one argument type the two conventions lay
//     out differently is va_list: functions that take one (vsnprintf, the JNI
//     ...V forms) are registered with register_va_list_function and get the
//     guest's AAPCS64 va_list rewritten as a System V one.
//
//   * host -> guest: arm64 code is mapped without execute permission, so a
//     host call into it (a callback the guest registered: qsort comparators,
//     pthread_create start routines, JNI natives, JNI_OnLoad, atexit
//     handlers, ...) raises an execute fault. A vectored exception handler
//     turns that fault into a call through the interpreter, with the System V
//     arguments moved into AAPCS64 registers. No callback needs to be known in
//     advance. host_callable() gives the same entry without the fault, for hot
//     paths such as native-method thunks.
//
// Each host thread that runs guest code gets its own CPU state, a guest stack
// (4 MiB, or what pthread_create asked for when that is more, up to 64 MiB:
// set_stack_request) and bionic's TLS slot array (TPIDR_EL0, with the thread's
// record in slot 1, bionic_thread_self, and the stack guard in slot 5),
// created on first use and freed when the thread exits.
// Guest code runs on that stack, not the host thread's, so the shim's
// pthread_getattr_np answers it to guest callers (current_guest_stack): Dart,
// ART and V8 check their sp against the bounds it gives. Guest -> host -> guest
// nesting (a qsort comparator inside qsort inside guest code) continues on the
// same guest stack.
//
// setjmp and longjmp are the exception to "every import is a host function":
// they save and restore guest registers, so the bridge implements them itself
// (guest_intrinsic). So is strtold, whose binary128 result fills q0, and the
// TLSDESC resolver ElfImage points R_AARCH64_TLSDESC descriptors at (ELF TLS
// in apps built for API 29+), which may change only x0.
//
// Not supported yet: arguments or results passed by value as structs larger
// than 16 bytes or as floating-point aggregates (the conventions disagree;
// libc and JNI have none) and raw system calls (SVC).

#pragma once

#include <cstddef>
#include <cstdint>

namespace winapk::arm64 {

// Installs the interpreter hooks and the exception handler. Called by the
// loader before the first arm64 image runs; safe to call more than once.
void init();

// The executable segments of a loaded arm64 image. The interpreter runs only
// inside registered ranges; everything else is a host call.
void register_code(const void* start, size_t size);
void unregister_code(const void* start);
bool is_guest_code(const void* p);

// Calls the guest function at `fn` on the calling thread with up to eight
// integer or pointer arguments, and returns x0.
uint64_t call(const void* fn, const uint64_t* args = nullptr, size_t nargs = 0);

// A System V entry point for the guest function at `fn` (cached per address),
// or `fn` itself if it is not arm64 code.
void* host_callable(void* fn);

// Whether calling `fn` runs guest code: a guest function, or its host_callable
// entry, which is what a function pointer guest code passed arrives as.
bool enters_guest_code(const void* fn);

// The stack size the calling thread's creator asked for (pthread_attr's), for
// the guest stack it gets when it first enters guest code. Call it before
// that; later calls change nothing. `stack` is the guest stack itself when
// the creator made it (make_stack, with the same size); the thread frees it.
void set_stack_request(size_t bytes, void* stack = nullptr);

// A guest stack for a thread about to be created whose creator asked for
// `bytes`, or null when there is no memory for one: a pthread_create that can
// then fail with EAGAIN, as the thread itself can only abort. free_stack is
// for a thread that was not created after all.
void* make_stack(size_t bytes);
void free_stack(void* stack);

// The calling thread's guest stack, [*lo, *hi) without its guard, when guest
// code is running on the thread (the caller is guest code or a host function
// it called); false otherwise, and for x86_64 guest code, which runs on the
// host thread's own stack.
bool current_guest_stack(uint64_t* lo, uint64_t* hi);

// The return address (x30) the calling thread's arm64 guest code had when it
// last called a host function: who called the shim function that asks. 0
// when no arm64 code ran on the thread.
uint64_t guest_return_address();

// ---- signals (bionic/signal.cpp) ----

// The arm64 registers of the calling thread as the host function it called last returns to them:
// what a signal handler run from that function is told was interrupted. False when no arm64 code
// runs on the thread.
struct Registers {
    uint64_t x[31], sp, pc;
    uint32_t nzcv, fpsr, fpcr;
    alignas(16) uint8_t v[32][16];
};
bool interrupted_registers(Registers* r);
uint64_t guest_pc();  // where its engine is

// What of the calling thread's arm64 code a fault at the host address `rip` belongs to:
//   kNone        no arm64 code runs on the thread;
//   kAccess      a load or store the JIT makes through a callback. access_failed_entry(rip) is where
//                the thread goes on to give it up; the JIT then stops at that instruction and calls
//                signal_deliver_access_fault with every register right;
//   kTranslated  code translated at install time, whose registers are in the host's: `r` has the
//                function's address and the registers of its last call;
//   kGuest       an instruction the interpreter runs, or a host function the guest called.
// `r` is filled for the last two.
enum class FaultPlace { kNone, kAccess, kTranslated, kGuest };
FaultPlace fault_place(uint64_t rip, Registers* r);
uint64_t access_failed_entry(uint64_t rip);

// Calls the arm64 handler `fn`, on the stack [stack_lo, stack_hi) or, when that is empty, below what
// it interrupted (`skip` bytes further down). False when it did not return: it left by longjmp, to `left`.
bool call_handler(const void* fn, const uint64_t args[3], uint64_t stack_lo, uint64_t stack_hi, uint64_t skip,
                  Registers* left);

// Has the arm64 code of the calling thread go on at `r`, giving up the host functions and translated
// code between it and the caller. Returns the host address the thread is to go on at for that (from an
// exception handler), or 0 when the code that was interrupted cannot be left; go_on() goes there.
uint64_t prepare_to_go_on(const Registers& r);
[[noreturn]] void go_on();
// For a caller that runs the arm64 code itself, with nothing to give up: sets the registers. False when
// `r` belongs to an outer call of arm64 code, for go_on().
bool go_on_here(const Registers& r);

// The guest function whose translated code (kTranslated) a fault is in: whether `pc` is in it too.
bool in_translated_function(uint64_t rip, uint64_t pc);

// `host_fn` takes a va_list as argument number `index` (0-based); calls from
// guest code get it converted from AAPCS64 to System V.
void register_va_list_function(const void* host_fn, unsigned index);

// The engine that runs guest code. kAot, the default: the code translated at
// install time (arm64_aot.h) where a library has it, and for the rest the JIT
// (dynarmic, arm64_jit.h) when the build has it, else the interpreter.
// Tests choose another with set_engine, which returns false
// if the JIT is not built in. Threads pick the engine up the next time they
// enter guest code; code the JIT has already translated stays as it is.
enum class Engine { kInterpreter, kJit, kAot };
bool set_engine(Engine e);
Engine engine();

// Where guest time goes: totals for every thread that ran guest code, alive or
// exited. The counts are always kept; the times only while profiling is on
// (set_profiling, or WINAPK_ARM64_STATS=1, which also prints these totals and
// the busiest threads to stderr when the process exits).
struct Stats {
    uint64_t guest_entries = 0;  // host -> guest calls (call(), callbacks, JNI natives)
    uint64_t host_calls = 0;     // guest -> host calls
    uint64_t jit_exits = 0;      // returns from JIT code to its run loop
    uint64_t interp_insns = 0;   // instructions the JIT handed to the interpreter
    uint64_t aot_entries = 0;    // guest calls that started in translated code
    uint64_t aot_bails = 0;      // ... and went on in the JIT or the interpreter
    uint64_t run_ns = 0;         // time in outermost guest calls, host calls included
    uint64_t host_ns = 0;        // time in host functions, guest callbacks they make excluded
};
Stats stats();
void set_profiling(bool on);
// Prints the report now when WINAPK_ARM64_STATS is set: for an exit that
// skips atexit (TerminateProcess, as the runtime's exitProcess ends).
void print_stats_if_enabled();

// What an arm64 library's import of `name` binds to when no host function
// can stand in for it, because it works on the caller's registers (setjmp,
// longjmp and their variants; <fenv.h>'s functions, on its FPCR and FPSR);
// nullptr for every other name. The loader asks
// this before the linker's resolver.
void* guest_intrinsic(const char* name);

// What an arm64 library's import of `name` binds to instead of the Bionic
// shim's function, when arm64 lays out one of its structs differently from
// x86_64 (struct stat, struct epoll_event; arm64_abi.cpp); nullptr for every
// other name. Asked after guest_intrinsic.
void* abi_override(const char* name);

// The CPU features arm64 code is told of (getauxval's AT_HWCAP and AT_HWCAP2,
// /proc/self/auxv, an IFUNC resolver's argument): floating point and Advanced
// SIMD (HWCAP_FP, HWCAP_ASIMD), the base every arm64 Android device has, as a
// phone with no optional feature reports it. The interpreter, which the JIT
// and the translation fall back on, has no AES, PMULL or SHA instructions, so
// those bits must stay clear. CRC32 and the LSE atomics it does execute, but
// they are not claimed either: code that chooses by them (libgcc's and
// compiler-rt's outline atomics, zlib's and Chromium's CRC paths) then takes
// their plain ARMv8.0 path.
constexpr uint64_t kHwcap = (uint64_t{1} << 0) | (uint64_t{1} << 1);
constexpr uint64_t kHwcap2 = 0;

// The core arm64 code is told it runs on: what a read of MIDR_EL1 gives (Linux
// emulates it for user space) and what /proc/cpuinfo says of it. A Cortex-A72
// r0p0, an ARMv8.0 core, because libraries go by the core as well as by the
// features: on an ARMv8.2 one (a Cortex-A55, -A75...) PyTorch's cpuinfo, which
// XNNPACK is built on, takes FP16, SQRDMLAH and SDOT to be there whatever the
// Features line says (src/arm/linux/aarch64-isa.c), and the interpreter has none
// of them.
constexpr uint32_t kMidr = 0x410fd080;

// A raw Linux system call (SVC #0) from arm64 code: number `nr` (x8),
// arguments x0-x5. False if it is not one the shim can answer; otherwise
// *result is what the kernel would return (-errno on failure).
bool linux_syscall(uint64_t nr, const uint64_t args[6], uint64_t* result);

}  // namespace winapk::arm64
