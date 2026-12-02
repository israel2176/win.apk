# 32-bit ARM (armeabi-v7a): a spike with Mac.apk's ARM32 lifter

Win.apk does not run apps whose native code is built only for `armeabi-v7a`
([APPS.md](../APPS.md), second under "Needs improvement"). Upstream (Mac.apk)
has an ARM32 translator. This spike asked one question: can its ARM32 lifter,
whose output is LLVM IR rather than machine code, be the front end of a
translation for x86_64, as `winapk-aot` is for arm64?

Research only: nothing here is in the runtime. The code is
`windows/test/arm32_spike/` (`run.sh` repeats every number below on Linux;
`REAL=1` adds the F-Droid libraries).

## What was run

- Mac.apk at `020afb75` (December 1, 2026), AGPLv3 as Win.apk is:
  `runtime/translator/src/arm32_lifter.cpp` (14,342 lines) and
  `elf_reader.cpp` (2,063 lines), with Capstone 5.0.3. Nothing else of
  upstream's translator was taken.
- A test library (`testlib.c`) built for `armv7a-linux-androideabi21`, NEON,
  `softfp` as the NDK builds armeabi-v7a, once as ARM and once as Thumb-2,
  linked against a stub `libc.so` so its imports go through a real PLT:
  integer arithmetic, loops and branches, memory loads, a 64-bit product, a
  float and a double (softfp: in core registers), NEON, a call into libc
  through the PLT, an unsigned division (`__aeabi_uidiv`).
- `lift_driver` lifts every exported function to IR; `mkmod.py` declares what
  the IR calls; clang compiles it for x86_64; `harness.cpp` maps the
  library's segments into an arena, answers the PLT calls on the host and
  checks each function's result.
- Then four real libraries from two F-Droid apps of the sweep's corpus:
  `name.boyle.chris.sgtpuzzles` 149 (`libpuzzles.so`, 935 KB) and
  `org.petero.droidfish` 100 (`librtb.so`, `libgtb.so`, `libnativeutil.so`),
  lifted and compiled, not run.

## Results

### The test library: 11 of 11 functions right, ARM and Thumb

| Function | What it tests | ARM | Thumb |
|---|---|---|---|
| `add2`, `collatz_steps`, `isqrt_u` | arithmetic, loops, conditions, shifts | pass | pass |
| `sum_array` | loads through a guest pointer | pass | pass |
| `call_libc` | a call through the PLT (`strlen`), the pointer translated on the host | pass | pass |
| `udiv_test` | `__aeabi_uidiv` through the PLT | pass | pass |
| `calls_helper` | a static helper (inlined by clang) | pass | pass |
| `neon_dot4` | NEON `vld1q`, `vmulq`, `vadd`, `vpadd` | pass | pass |
| `fmadd` | softfp float in and out | pass | pass |
| `mul64`, `dpoly` | a 64-bit integer and a double returned in r0:r1 | low word only | low word only |

The lifter needed one change to build on Linux: `#include <atomic>`, which
macOS's libc++ brings in by itself (passed with `-include`; the file is not
edited).

### Real libraries: everything exported lifts and compiles

| Library | Exported functions lifted | Fail in strict mode | Lift | clang `-O2 -mllvm -fast-isel` for x86_64 | x86_64 `.text` |
|---|---|---|---|---|---|
| `libnativeutil.so` (22 KB) | 30 | 0 | 0.01 s | 0.1 s | 11 KB |
| `libgtb.so` (127 KB) | 153 | 1 | 0.08 s | 2.4 s | 153 KB |
| `libpuzzles.so` (935 KB) | 350 | 1 | 0.10 s | 3.2 s | 278 KB |
| `librtb.so` (530 KB) | 695 | 13 | 0.34 s | 3.6 s | 291 KB |

(One Linux container; the compile times are clang 18's.)

The strict-mode failures are one instruction the lifter does not have
(`usat16`, in `__cxa_end_cleanup`) and functions that never return
(`__cxa_throw`, `abort`-like helpers: "no return instruction reached"), which
are not errors. In lenient mode an unknown instruction becomes a comment and
the function compiles.

The IR needs only four functions of the runtime: `__macapk_get_guest_base`,
`__macapk_indirect_call` (a call through a register: function pointers,
vtables), `__macapk_svc` (a raw `SVC`) and `__macapk_trace_bl` (a trace hook,
empty). Every other call is to a `__macapk_target_<address>`: a PLT import or
a function of the library that was not lifted.

## What the spike found

1. **The lifter is close to self-contained.** It depends on Capstone and its
   own ELF32 reader only, emits IR as text with no LLVM library, and its IR
   carries no macOS or arm64 assumption: the same IR compiled for x86_64
   unchanged (clang only notes the triple it overrides).
2. **Its memory model is an arena.** A guest address is a 32-bit offset from
   `__macapk_get_guest_base()`. The guest's memory need not be below 4 GB in
   the Windows process: one 4 GB reservation anywhere (the harness reserves it
   with `mmap`; on Windows `VirtualAlloc` `MEM_RESERVE`). The price is that
   every pointer crossing into the host (libc, JNI, GLES) is an offset to
   translate, and every structure that holds pointers is a 32-bit structure.
3. **A function returns r0 only.** The contract is `(r0, r1, r2, r3, sp) ->
   r0`. A function returning a `long long` or, under softfp, a `double`
   computes r1 and drops it, so a lifted function calling another lifted one
   gets the wrong high word. Upstream handles this only for imports it marks
   (`register_softfloat_double_import_plt`, for libm). This must change before
   anything runs: return r0 and r1 (an `i64` or a pair), or keep the register
   file in a context as `winapk-aot`'s C does.
4. **Only exported functions are lifted by the lifter alone.** Release
   libraries are stripped: `libpuzzles.so` and `librtb.so` have no `.symtab`,
   and their static functions are reached only through calls the lifter
   records (`external_targets`, `lift_synthetic`). Finding them is upstream's
   `main.cpp` (10,012 lines, mixed with the Mach-O and `arm32rc` paths), not
   the lifter.
5. **Upstream no longer compiles this IR.** The lifter's header says so: since
   upstream's v1.0.802 the ARM32 code is emitted as arm64 directly by
   `arm32rc/` and IR is produced only for `--keep-ir`. Fixes made in
   `arm32rc`'s translators since then may be missing from the lifter.
6. **Lenient mode can lift data.** In `librtb.so` the IR has `mrc2` and
   `svc` instructions that are a literal pool or a jump table decoded as code
   (an `SVC #58` followed by `movs r0, r0`). Harmless if never reached, but it
   shows that a function's extent is a guess where the symbol has no size.
7. **No fallback.** `winapk-aot` never has to be complete: a translated arm64
   function hands the rest to the JIT or the interpreter (`kAotBail`). An
   ARM32 translation has neither: code the lifter did not reach, or code the
   app generates at run time, has nowhere to run.

## What was not measured

- Real library code running: the four libraries were lifted and compiled, not
  loaded and called (that needs the PLT bound to the shim, item 1 below).
- Speed against the same code built for x86_64.
- The build on Windows (clang under MSYS2); nothing in the lifter looked
  Linux- or macOS-only beyond the include.
- How many apps people want are armeabi-v7a only. The sweep's corpus
  (`windows/test/compat/apps.txt`) pins x86_64 or arm64 builds on purpose,
  so it cannot say; the three apps above ship all four ABIs.

## What a working ARM32 path would still need

In the order the work would go, with the size as far as the spike can tell:

1. **The ILP32 bridge to the shim (largest).** Each Bionic function an
   ARM32 library imports, answered with its arguments' pointers translated
   and its structures in their 32-bit layout (`stat`, `pthread_*`,
   `FILE`, `sockaddr`, `struct tm`, `z_stream`, `va_list`...). Upstream's
   `bionic_shim_arm32*.cpp` (1,914 lines) is written against upstream's shim,
   which Win.apk does not have, and its own audit counts about 500 functions
   still missing. Win.apk's shim has about 900.
2. **JNI, GLES/EGL, OpenSL ES, Vulkan and the NDK libraries for ILP32:**
   `JNIEnv` as a table of 32-bit pointers, `jobject` handles that fit 32
   bits, softfp floats in core registers.
3. **The linker for ELF32:** `R_ARM_*` relocations (upstream's reader does
   them), the arena's mapping, ELF TLS through `TPIDRURO`, `.ARM.exidx`
   unwinding for C++ exceptions, `/proc/self/maps`, `/proc/cpuinfo` and
   `auxv` as an ARMv7 device shows them.
4. **The return contract (finding 3) and function discovery (finding 4).**
5. **A fallback for what is not translated:** an ARM32 interpreter for
   `__macapk_indirect_call` to an address with no translation, and for
   generated code. Without it, one missed function ends the app.
6. **Raw system calls** by ARM EABI's numbers (`__macapk_svc`), as
   `arm64_abi.cpp`'s `linux_syscall` answers arm64's.
7. **Install and run:** the library translated at install, as
   `winapk-aot` does for arm64 (the IR through the bundled clang into a DLL),
   the ABI chosen when an app has only `armeabi-v7a`, and the install no
   longer refused (`INSTALL_FAILED_NO_MATCHING_ABIS`).

## Recommendation

The lifter is worth taking: it decodes real ARM and Thumb-2 code with almost
no gaps, its IR is target-neutral, and it fits the arm64 path's shape
(translate at install, compile with the bundled clang). It is a front end, not
an ARM32 runtime: items 1 to 3 above are most of the work, and they are
Win.apk's to write. Before committing to it, the next step is small: bind one
real library's imports to a handful of host functions and run one of its
exported functions (`libnativeutil.so`), with the return contract fixed. That
would measure item 1's cost per function and the speed.

## Issue, ready to open

> **32-bit ARM apps (armeabi-v7a): translate at install with Mac.apk's ARM32
> lifter**
>
> Apps whose native code is built only for `armeabi-v7a` are refused at
> install. A spike (`docs/research/arm32.md`, `windows/test/arm32_spike/`)
> lifted a test library (ARM and Thumb-2, NEON, softfp) with upstream's
> `arm32_lifter.cpp`, compiled the IR for x86_64 and got 11 of 11 functions
> right in their low word; four real F-Droid libraries (up to 935 KB, 695
> functions) lifted and compiled in seconds. Missing before any app runs: the
> ILP32 bridge to the shim, ILP32 JNI and graphics thunks, an ELF32 linker
> path, r1 in the return contract, function discovery, and an ARM32
> interpreter as the fallback. First step: run one real library function
> end to end with its imports bound.
