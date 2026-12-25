// arm64_jit.h -- the arm64 JIT: dynarmic (0BSD) translating A64 to x86-64,
// behind the same Cpu state and Hooks as the interpreter (arm64_cpu.h).
//
// Built only with -DWINAPK_ARM64_JIT=ON (CMakeLists.txt fetches dynarmic);
// otherwise make_jit_engine() returns nullptr and the interpreter runs
// everything. Even with the JIT, the interpreter stays: dynarmic hands it the
// odd instruction it does not translate (InterpreterFallback), and the
// differential test checks the JIT against it.

#pragma once

#include "winapk/arm64_cpu.h"

#include <memory>

namespace winapk::arm64 {

class JitEngine {
public:
    virtual ~JitEngine() = default;
    // Runs from c.pc until c.pc == c.stop_pc, like run(c): branches out of
    // guest code go to Hooks::host_call, SVC to Hooks::svc.
    virtual void run(Cpu& c) = 0;
    // While the engine makes a host call from inside its generated code, `c` has
    // the argument registers alone: this fills in the rest, and the whole of `c`
    // is taken back after the call.
    virtual void sync(Cpu& c) = 0;

    int depth = 0;         // the nesting level it runs at
    bool running = false;  // in run()
    bool take_all = false; // the host call it makes changed more of `c` than a result

    // For stats() (arm64_guest.h): returns from generated code to run() (host
    // calls, interpreter fallbacks, SVCs and dynarmic's own halts), and the
    // instructions handed to the interpreter.
    uint64_t exits = 0;
    uint64_t interp_insns = 0;
};

// A JIT for one host thread, whose TPIDR_EL0 is c.tpidr (read in place, so
// `c` must outlive the engine). nullptr if the JIT is not built in or all
// exclusive-monitor slots are taken; the caller then interprets.
//
// The engine makes host calls from inside its generated code (see
// Hooks::full_state_call), so guest code the host function calls back into
// must run on another engine: the bridge keeps one per nesting level. The
// first (`outermost`) gets the large code cache; the others run callbacks.
std::unique_ptr<JitEngine> make_jit_engine(Cpu& c, bool outermost = true);

// Executes the instruction at c.pc in the interpreter, for an engine: a fault in it goes to the app's
// signal handler, which may have the guest go on elsewhere (arm64_guest.cpp).
void engine_step(Cpu& c);

// Runs the translated function `fn` for an engine, the same way.
uint32_t engine_translated(AotFn fn, Cpu& c);

// A load or store of the running engine faulted and was given up, c.pc being its instruction: runs the
// app's handler, and leaves in `c` where the guest goes on (arm64_guest.cpp).
void engine_access_fault(Cpu& c);

// Whether this build has the JIT.
bool jit_built();

// When `rip` is in the load or store of a memory callback, which faulted: where the thread goes on to give
// that access up (run() then calls engine_access_fault). 0 for any other address.
uint64_t jit_access_failed(uint64_t rip);

// The guest wrote code at `addr` and said so with IC IVAU, on any thread and
// whichever engine ran it. Arm makes that reach every core; here each thread
// has an engine of its own, with its own compiled code: every engine drops
// what it compiled from that cache line, a running one at its next exit
// (each is asked to halt).
void jit_code_written(uint64_t addr);

}  // namespace winapk::arm64
