// arm64_aot.h -- arm64 code translated ahead of time, at install time.
//
// winapk-aot (tools/arm64_aot_main.cpp) reads an arm64-v8a .so and writes C:
// one C function per guest function, with the guest registers as local
// variables, so the C compiler allocates registers and optimizes across a
// whole function (what a JIT translating block by block, with the registers
// in memory between blocks, cannot do). The installer compiles that C with
// clang (-O2, for the CPU it runs on) into `<lib>.so.aot.dll` next to the
// library. When the loader maps the library it loads the DLL, and the bridge
// runs translated functions natively.
//
// The translation never has to be complete. A translated function returns
// kAotDone when the guest function returns (c->pc is then its return
// address), or kAotBail with the whole guest state in *c and c->pc where
// execution continues: a branch to an address the translator could not
// follow, guest code outside the DLL, longjmp. The JIT then runs from c->pc,
// and everything above it in the guest call (the C frames of translated
// callers return kAotBail too, without touching *c). Instructions the
// translator does not emit natively go through the interpreter one at a time
// (AotRuntime::step), with the registers written back around them.
//
// Calls do not assume the AAPCS64: the caller writes back its registers and
// the flags before a call and reloads all of them after it, as the callee
// does at its return. LLVM's machine outliner makes functions that return
// flags, read the caller's, or restore its callee-saved registers.
//
// Profiles. Compiling a whole large library takes clang most of an hour
// (libwaze.so: 1.5M instructions), most of it for code the app never runs.
// So, as ART does with its profile-guided compiles, nothing waits for the
// translation: the app starts on the JIT, the JIT records which code it
// compiled (aot_profile_hit), and that goes to `<lib>.so.aot.profile`
// (aot_profile_flush): a header line `winapk-aot-profile 1 <text_hash>`,
// then one library vaddr per line, in hex. A background translation
// (winapk-runtime --aot-translate) compiles a small library whole and a large
// one only where its profile says code ran, again as the profile grows. A
// translation finished while the app runs is loaded at once
// (aot_load_pending), for the functions not entered yet.
//
// Code the guest rewrites. An inline hook (Dobby, ShadowHook, a game's
// anti-cheat) overwrites the start of a function in a loaded library, and a
// packer's loader decrypts its library's text in place; on arm64 either then
// runs IC IVAU over what it wrote. A translation is of the file's bytes, so
// from the first IC IVAU in a library's code (aot_code_written) its
// translated functions are looked up no more and hand over to the JIT at
// their entry (AotModule::off), and its stamp says "written": from then on
// the JIT runs that library and the worker leaves it alone, until the
// library changes.
//
// Host stack. A translated guest call is a host call, so translated code
// takes host stack as deep as the guest calls go, several times the guest's
// own frames; the JIT takes none per call. Below Cpu::stack_floor a
// translated function hands over to the JIT before its first instruction.
//
// The CPU. The C is compiled for the CPU it runs on (-march=native), so a
// translation is kept with the signature of that CPU (aot_cpu_signature, in
// the stamp and the shared cache's key): on another CPU (a VM moved to
// another host, a BIOS update that turns AVX-512 off) the loader leaves it
// alone and the worker translates again, where an instruction this CPU
// lacks would have crashed the app at every start.

#pragma once

#include "winapk/arm64_cpu.h"

#include <cpuid.h>

#include <cstddef>
#include <cstdint>

namespace winapk::arm64 {

// Raised when the translation changes: the stamp (runtime_main.cpp) has each
// library translated again. When the translated code changes meaning,
// kAotMinVersion is raised with it, and the loader ignores the older DLLs.
constexpr uint32_t kAotVersion = 7;
// The oldest translation the loader still runs. In 4 a translated call went on
// after the call wherever the callee had returned to; with the functions
// .eh_frame_hdr lists also translated, C++ exceptions went through translated
// code, and translated Jitsi Meet returned to address 0 after its first frame.
// 5 checked the return address after every call. Before 7: RETAA returned to
// 0, FRECPS/FRSQRTS/FMULX gave NaN for 0 times infinity, EXTR #0 took the
// wrong register, a deep recursion overflowed the host's stack, a return
// through BR to the bridge called its return address, and a library that
// patches its code kept running the old; 7 also has a new CPU state
// (stack_floor), module (off, aot_entries) and runtime (branch with a call
// site), and text_hash takes in the segments' addresses. No DLL before 7 is
// run.
constexpr uint32_t kAotMinVersion = 7;
constexpr uint32_t kAotDone = 0;
constexpr uint32_t kAotBail = 1;

// Filled in by the runtime before any translated code runs.
struct AotRuntime {
    // A call or jump to `target` (an address the translation does not know
    // statically: BLR, BR, a branch out of the library). c->x[30] is the
    // guest return address. Returns kAotDone when the call has returned.
    // When `target` is a host function translated code may call directly
    // through call_sysv (no va_list or guest callback among its arguments,
    // not setjmp/longjmp: Hooks::plain_host), it is stored in *site, the
    // call site's cache, if `site` is given.
    uint32_t (*branch)(Cpu* c, uint64_t target, uint64_t* site);
    // Executes the instruction at c->pc through the interpreter.
    void (*step)(Cpu* c);
    // The bridge's System V call (winapk_arm64_call_sysv): the argument
    // registers and stack words in, rax/rdx/xmm0/xmm1 out.
    void(__attribute__((sysv_abi)) * call_sysv)(const void* fn, void* frame);
};

struct AotEntry {
    uint64_t vaddr;  // ELF virtual address of a translated function
    AotFn fn;
};

// The DLL's one export, `winapk_aot_module`.
struct AotModule {
    uint32_t version;
    uint32_t layout[4];    // sizeof(Cpu) prefix the code uses: offsets of sp, nzcv, tpidr, v
    uint64_t text_hash;    // FNV-1a of the library's executable segments (aot_hash_segment)
    uint64_t* base;        // the library's load bias, set by the runtime
    AotRuntime* runtime;   // set by the runtime
    const AotEntry* entries;
    uint64_t count;
    // Set when the library rewrites its own code (aot_code_written): every
    // translated function then hands over to the JIT at its entry, those
    // called directly by other translated functions included.
    uint32_t* off;
};

// FNV-1a 64, as winapk-aot computes text_hash.
inline uint64_t aot_hash(const uint8_t* p, size_t n, uint64_t h = 0xcbf29ce484222325ull) {
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

// text_hash takes in each executable segment's file bytes and its address:
// the same code at another address (the library linked at another base, or
// its text moved by a whole page because the segments before it grew) has
// the same bytes, but a translation's entries and ADRP results are vaddrs.
inline uint64_t aot_hash_segment(uint64_t vaddr, const uint8_t* p, size_t n, uint64_t h) {
    uint8_t at[8];
    for (int i = 0; i < 8; ++i) at[i] = static_cast<uint8_t>(vaddr >> (8 * i));
    return aot_hash(p, n, aot_hash(at, sizeof at, h));
}

// A signature of this CPU's model and of the features clang's -march=native
// looks at (and of what the OS saves of them): a translation compiled on
// another CPU is not loaded, nor taken from the shared cache. (Here, not in
// arm64_aot.cpp: the background worker uses it too.)
inline uint64_t aot_cpu_signature() {
    static const uint64_t signature = [] {
        uint64_t h = 0xcbf29ce484222325ull;
        auto add = [&](uint32_t v) { h = aot_hash(reinterpret_cast<const uint8_t*>(&v), sizeof v, h); };
        unsigned a = 0, b = 0, c = 0, d = 0;
        __cpuid(0, a, b, c, d);
        const unsigned max = a;
        add(b), add(c), add(d);  // the vendor
        __cpuid(1, a, b, c, d);
        add(a), add(c), add(d);  // family, model, stepping; features (not b: it holds the core's APIC id)
        const bool osxsave = (c >> 27) & 1;
        if (max >= 7) {
            __cpuid_count(7, 0, a, b, c, d);
            add(b), add(c), add(d);
            __cpuid_count(7, 1, a, b, c, d);
            add(a);
        }
        __cpuid(0x80000000u, a, b, c, d);
        if (a >= 0x80000001u) {
            __cpuid(0x80000001u, a, b, c, d);
            add(c), add(d);
        }
        if (osxsave) {  // the register state the OS saves: AVX and AVX-512 need it
            uint32_t lo, hi;
            __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
            add(lo), add(hi);
        }
        return h ? h : 1;
    }();
    return signature;
}

// Loads `<so_path>.aot.dll` for an arm64 library mapped at `bias` whose
// executable segments hash to `text_hash`; false if there is none or it
// does not match (built for another version of the library or of Win.apk).
// [code_lo, code_hi) is the library's code, for the profile.
bool aot_load(const char* so_path, uint64_t bias, uint64_t text_hash, uint64_t code_lo, uint64_t code_hi);

// The library whose code is [code_lo, code_hi) is being unmapped (dlclose):
// its translated functions are no longer looked up, and a translation that
// arrives for it later is not loaded. The DLL stays loaded (a thread may
// still be returning through it); a later load of the library looks its
// functions up again at the new address.
void aot_unload(uint64_t code_lo, uint64_t code_hi);

// IC IVAU at `addr`: the guest wrote code there (Hooks::code_written). When
// that is in a library's code, its translation (made from the file's bytes)
// no longer describes it: see "Code the guest rewrites" above.
void aot_code_written(uint64_t addr);

// The JIT compiled guest code at `pc`: recorded for the library's profile.
void aot_profile_hit(uint64_t pc);

// Appends the addresses recorded since the last call to each library's
// profile. Returns how many profiles grew.
size_t aot_profile_flush();

// Loads translations a background translation finished since the libraries
// were mapped (`<lib>.so.aot.dll`, or `.aot.dll.new` while an older one is in
// use). Returns how many it loaded.
size_t aot_load_pending();

// Turns translations off for this process, before any library loads: aot_load
// and aot_load_pending load none, and the JIT runs every arm64 library. Set by
// WINAPK_AOT=0 and by the crash guard (host/aot_guard.h).
void aot_disable();
bool aot_disabled();

// Called once, on the thread that loaded it, after the first translation this
// process loads (the crash guard notes that the run has translated code in it).
// Set before any library loads.
void aot_set_loaded_hook(void (*hook)());

// The translated function at guest address `pc`, if any (and AOT is on).
AotFn aot_lookup(uint64_t pc);

// The guest function [*lo, *hi) whose translated code the host address `rip` is in, if any.
bool aot_function_at(uint64_t rip, uint64_t* lo, uint64_t* hi);

// A fault in translated code that the app's handler took: reported, and the translation marked bad, as one
// that ends the process is. `exception` is Windows' EXCEPTION_POINTERS.
void aot_report_fault(void* exception);

// Runs a translated function on c (c->pc is its entry). kAotDone when the
// guest function returned; kAotBail to continue from c->pc.
uint32_t aot_run(AotFn fn, Cpu* c);

}  // namespace winapk::arm64
