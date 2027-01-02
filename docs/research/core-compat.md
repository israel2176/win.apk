# Core compatibility: what is measured, what is missing, what to adopt

Win.apk's core (the loader, the Bionic shim, the JNI layer, the framework and
its services, graphics) should behave as Android does, on Windows' resources.
This document measures how far that is true today, lists the existing projects
and test suites that could close the gaps or put a number on them, and proposes
an order of work. The launcher, the shell extension, the site and the Settings
pages are out of scope.

Everything below was measured or fetched on 2026-12-02. A number has its
source beside it; where something could not be verified, it says so.

## 1. Measurement

### Sources

| What | Source |
|---|---|
| Stubs apps reach at run time (`host/stub_hits.h`) | The full sweep and the smoke run of `main`, [CI run 46806381832](https://github.com/israel2176/win.apk/actions/runs/46806381832): 92 logs (`compat-sweep` artifact), 10 logs (`smoke`) |
| The shim against Bionic | `libc.map.txt`, `libm.map.txt`, `libdl.map.txt` of `platform/bionic` at `android-14.0.0_r1`: the public symbols x86_64 has (the `LIBC_PRIVATE` and `LIBC_PLATFORM` versions and other architectures' symbols left out), each looked up among the C strings of that run's `winapk-runtime.exe`, as `windows/test/compat/native_gaps.py` does |
| What apps import | `native_gaps.py` over the sweep's 92 APKs (`apps.txt`'s pinned versions, from F-Droid): 65 have native code (63 x86_64, 2 arm64-v8a), 2,450 distinct imports |
| The framework | The class lists of that run's staged jars (`runtime-stage` artifact) |
| Known gaps | `docs/APPS.md`, `windows/PORTING.md` sections 6 and 7, issue [#136](https://github.com/israel2176/win.apk/issues/136) |

### What the run-time evidence says, and its limit

**No stub was reached.** None of the 92 sweep logs and none of the 10 smoke
logs has a `not implemented on Windows yet` line: no missing system function,
no stubbed host native (46 of 1,146 host natives are stubs), no raw system call
answered `-ENOSYS`, no library that failed to load, no `NoSuchMethodError`,
`NoClassDefFoundError` or `UnsatisfiedLinkError`. 89 of 92 drew.

That is a statement about first screens. The sweep stops a few frames after
the first one, so it cannot see what an app calls when it is used. The static
import lists below are the evidence for that part, and they say what an app
*can* call, not what it does. The missing measurement is the point of
section 3.

The three that did not draw:

| App | What the log shows | Layer |
|---|---|---|
| Shader Editor (`de.markusfisch.android.shadereditor`) | Access violation reading `0x308` inside ANGLE (`libGLESv2.dll+0x31ff04`) 3.3 s in, called from `winapk-runtime.exe`; the JVM's fatal error handler ends the process. Drew on 2026-11-27 | graphics (GL bridge) |
| Terminal (`com.termoneplus`) | Runs, its frame has one or two colours. Its library imports `grantpt` (missing) and the shim's `openpty`/`posix_openpt` fail: no pty, so no shell | shim (ptys) |
| MuPDF | Opens the document picker first; nothing answers it headless. Not a gap | - |

### Gap table, by impact

Impact is the number of the 65 apps with native code whose libraries import
the symbol (static), unless it says otherwise. "Fix" is a correction inside
the existing design; "feature" and "structural" start as an issue.

| # | Gap | Evidence | Impact | Layer | Kind |
|---|---|---|---|---|---|
| 1 | No measurement past the first screen: no conformance number for the shim, JNI, the framework or GLES | Zero stub hits in 102 logs while 483 libc symbols are absent; every gap below was found by reading code or by a user's crash | all | all | structural (section 3) |
| 2 | (Since done: `src/bionic/signal.cpp`, `timers.cpp`.) Signals are recorded, never delivered; timers (`alarm`, `setitimer`, `timer_create`) never fire | `sigaction` 11 apps, `signal` 7, `kill` 6, `raise` 5, `alarm` 3, `sigaltstack` 2; PORTING "Loader and shim" | 11+ | shim | feature |
| 3 | `fork`/`vfork`/`clone` fail with ENOSYS; no ptys | `fork` 10 apps, `execvp` 7, `waitpid` 9, `popen` 5, `system` 6; Terminal draws blank; [#117](https://github.com/israel2176/win.apk/issues/117) | 10 | shim | feature |
| 4 | `swprintf` missing: the stub returns 0, which says "wrote nothing" and leaves the buffer as it was | 18 apps (every statically linked libc++: `std::to_wstring`) | 18, rarely called | shim | fix |
| 5 | `symlink` fails with EPERM | 11 apps | 11 | shim | feature |
| 6 | `mremap` of a file mapping fails | 9 apps import `mremap` | 9 | shim | fix or feature, undecided |
| 7 | `getwc`, `ungetwc` missing (and all wide-character stdio: 51 symbols, `fgetwc`, `fputws`, `vswprintf`, `wcsftime`, `wcwidth`...) | `getwc`/`ungetwc` 7 apps (libc++'s `wcin`), `wcwidth` 2, `wcscasecmp`/`wcsncasecmp` 1 | 7, rarely called | shim | fix |
| 8 | `sendmsg`/`recvmsg` ancillary data dropped on a `socket()` socket | 5 and 6 apps; #136 | 6 | shim | fix |
| 9 | (Since done: `src/bionic/inotify.cpp`.) `inotify` fails | `inotify_add_watch` 4 apps | 4 | shim | feature |
| 10 | User, group, service and mount databases: `getpwnam`, `getgrnam`, `getservbyname`, `getprotobyname`, `getmntent_r`... (44 symbols) | `getpwnam` 3 apps, `getservbyname` 2, the rest 1 each (OpenVPN, AdAway, VLC) | 3 | shim | fix (Bionic's answers are fixed tables) |
| 11 | `daemon` missing | 3 apps | 3 | shim | follows #3 |
| 12 | `flockfile`, `funlockfile` missing: the stub returns, so a `FILE` is not locked across calls | 2 apps (VLC, Trime) | 2 | shim | fix |
| 13 | Ids and groups on the stub answer 0, which for `getresuid` is untrue (root, and nothing written) | `setgroups` 2 apps, `initgroups` 1; #136 "0 is untrue but low risk" | 2 | shim | fix |
| 14 | `tmpnam`, `tempnam`, `setlinebuf`, `setlogmask`, `lfind`, `sched_setscheduler`, `res_init`, `close_range` (weak) missing | 1 app each | 1 each | shim | fix |
| 15 | libm: 128 of 286 symbols missing: all complex functions, most `long double` ones, `remquo`, `lgamma_r`, `nexttoward`, `scalb` | Imported by no app of the corpus | 0 here | shim | fix (Bionic's own sources, section 2) |
| 16 | (Since done.) `regcomp`, `iconv`, `glob`, `ftw`/`nftw` fail by design | Imported by no app of the corpus | 0 here | shim | fix (Bionic's own sources) |
| 17 | C11 threads (25 symbols), `pthread_barrier_*`, rwlock and mutex attributes (22), `open_memstream`/`fmemopen`, `hsearch`, `err`/`warn`, `strchrnul`, `rand_r`, `reallocarray`, `ffs`, `statx`, the resolver (80) | Imported by no app of the corpus; the popular-apps pass of 2026-11 (`windows/README.md`) found `<fenv.h>` and wide stdio only | 0 here | shim | fix, as needed |
| 18 | JNI: a guest env is taken from the env it was called through, not the thread; a thread's guest env is not freed at thread exit; an unsupported `JNI_OnLoad` version is unconfirmed | PORTING "Thunks and JNI", "Not yet confirmed". No test compares with ART | unknown | JNI | fix, once measured |
| 19 | Loader: static TLS (`TPOFF64`) refused, `dlclose` never unloads, no interposition of a library's own symbols, one linker namespace | PORTING "Loader and shim"; `dlclose` 16 apps, `dl_iterate_phdr` 27 | unknown | loader | structural |
| 20 | Thunk pool is read-write-execute and has no unwind information | PORTING "Thunks and JNI" | crash reports, antivirus | loader | structural |
| 21 | System services are Win.apk's own Java, not AOSP's | 2,710 top-level classes in `android-framework.jar` are Win.apk's (153 `android.media`, 121 `android.os`, 111 `android.service`, 109 `android.net`, 106 `android.content`, 101 `android.app`); 2,533 are AOSP's (`aosp-app` 396, `aosp-graphics` 832, `aosp-resources` 264, `aosp-views` 1,041). The activity, task, package and window managers are in `windows/java/aosp_app/` and `aosp_views/` | every app, behaviour unmeasured | services, framework | structural |
| 22 | Product gaps already listed in `docs/APPS.md`: DRM, Vorbis/FLAC in `MediaCodec`, 32-bit ARM, sensors, GATT server | `ASensorManager_getInstance` 2 apps, `AMediaCodec_createDecoderByType` 1 | see APPS.md | host | feature |

### The shim in numbers

(As surveyed, before the steps below; what the shim has now is the Symbols number of
section 3, in every pull request's summary.)

| Library | Public x86_64 symbols (AOSP 14) | In the shim | Imported by the corpus | Of those, missing |
|---|---:|---:|---:|---:|
| `libc.so` | 1,424 | 941 (66.1%) | 609 | 33 (94.6% covered) |
| `libm.so` | 286 | 158 (55.2%) | 91 | 0 |
| `libdl.so` | 12 | 8 | 6 | 0 |

The 483 missing libc symbols by family: resolver 80, wide-character stdio and
`wcs*` 51, user/group/host/service databases 44, stdio (memory streams,
`fgetpos`, locking, `__f*`) 38, C11 threads 25, pthread attributes and barriers
22, float classification 17, malloc introspection, hooks and fdsan 17, ids and
process groups 14, System V IPC and named semaphores 12, legacy signals 12,
BSD `err`/`warn` 11, search 10, unwinder 10, `<uchar.h>` 4, others 116.

A name in the shim says nothing about whether it behaves as Bionic's. 19
places say at run time that they do not (`say_once`): the ones in the table
above plus `splice`, `copy_file_range`, `signalfd` (these three since done), `mlockall`, System V
shared memory, `gethostbyaddr_r`. No test compares the other 900.

Besides the corpus, the same table for libraries no system provides: Jitsi
Meet's `libjsc.so` is a split the download lacks (76 symbols), and weak
references to `OPENSSL_memory_*`, `ZSTD_trace_*`, `sdallocx`, `__gcov_*` are
absent on Android too.

## 2. Existing projects

Win.apk's own code is AGPL-3.0 (`LICENSE`), not Apache-2.0. Apache-2.0, MIT,
BSD and ISC code can be taken in with its notice; GPL-3.0 and LGPL-2.1+ code
can be combined with it; GPL-2.0-only code cannot. Every item taken in is a
line in `THIRD_PARTY_NOTICES.txt`.

One fact that decides several choices: Android's x86_64 `long double` is IEEE
binary128 ([ABI guide](https://developer.android.com/ndk/guides/abis)), which
the shim already converts (`src/bionic/misc.cpp`, "libm"). A libc whose x86_64
`long double` is the 80-bit x87 type (musl, glibc) has the wrong `*l`
functions for the guest.

### Recommended

| Project | Licence | What to take | Closes | Why |
|---|---|---|---|---|
| **Bionic's own sources**, `platform/bionic` at `android-14.0.0_r1` | Apache-2.0, BSD, ISC, MIT (a `NOTICE` per directory) | The file of each missing function: `libm/upstream-freebsd/lib/msun/` (complex, `remquo`, `lgamma_r`, `ld128/` for `long double`), `libc/upstream-netbsd/lib/libc/regex/`, `upstream-freebsd/lib/libc/gen/glob.c`, `upstream-openbsd/lib/libc/stdlib/` (`lsearch`), `upstream-freebsd/lib/libc/stdlib/` (`hsearch`), `libc/bionic/` (`iconv.cpp`, `ftw.cpp`, `ffs.cpp`, `strchrnul.cpp`) | 15, 16, 17 | It is Android's behaviour by construction, which is the project's first rule, and the shim already does this (`fts`, `strptime`). Pure math, string, regex, glob and search files need only small private headers. Not a fit where the file reaches into Bionic's `FILE` (`libc/stdio/local.h`: wide stdio, memory streams) or `pthread_internal_t` (C11 threads, barriers): those are written over the shim's own stream and thread, checked against Bionic's tests. The binary128 files need compiler-rt's `__*tf*` routines on the Windows target: not tried |
| **`CtsBionicTestCases`** (Bionic's `tests/`, gtest, one file per header) | Apache-2.0 and BSD (`tests/Android.bp`) | The test program, run by `winapk-runtime --exec` | 1, and a check for 4 to 17 | The only suite that defines "as Bionic". [ATL's bionic_translation](https://gitlab.com/android_translation_layer/bionic_translation) runs the x86_64 binary from Google's CTS zip through its own linker with a list of tests expected to pass (1,369) as a CI gate: the same model as Win.apk's. Obstacles: the runner forks a process per test (`--no_isolate` runs in one process, where a crash ends the run), many tests need `fork`, signals or `/proc`, and the build is Soong only; no NDK build was found, and the prebuilt CTS zip (11.45 GB, [downloads](https://source.android.com/docs/compatibility/cts/downloads)) carries no redistribution terms |
| **`CtsJniTestCases`** (`cts/tests/tests/jni`: `libjnitest`, `JniCTest`, `JniStaticTest`) | Apache-2.0 | The APK, or its sources built with the SDK | 18 | Plain JNI, no ART internals. ART's own `004-JniTest` includes ART headers and cannot be built alone; `139-register-natives` can |
| **Robolectric's `integration_tests/ctesque` and `nativegraphics`** | MIT; the graphics tests are AOSP's, Apache-2.0 | ~45 shared tests (`android.graphics`, `view`, `content`, `app`, `text`, `os`, `database`) that Robolectric runs on a JVM and on an emulator alike; ~300 AOSP graphics tests on a plain JVM | 1, 21 | JUnit on a JVM over the same android-all 14 classes Win.apk ships, so no device, no Tradefed, no adb. They need a runner that boots Win.apk's framework instead of Robolectric's (`--java-test` is the door) and the tests' use of shadows removed: effort not measured |
| **dEQP** ([KhronosGroup/VK-GL-CTS](https://github.com/KhronosGroup/VK-GL-CTS)) | Apache-2.0 | The Android x86_64 build: an APK with a `NativeActivity`, or a plain executable (`-DDEQP_TARGET=android -DDEQP_ANDROID_EXE=ON`); Android's must-pass lists (`android/cts/main/`: GLES2 14,233 cases, GLES3 42,303, EGL 3,702) | 1 for graphics; Shader Editor's kind of crash | The suite Android itself requires of a GL driver, and it exercises Win.apk's GL bridge and ANGLE together. The APK runs its activity in a second process and writes its log to `/sdcard`. Run times known only as Tradefed's hints for a device (GLES2 46 min) |

### For reference, not for code

| Project | Licence | Finding |
|---|---|---|
| Android CTS's Java modules (`CtsGraphicsTestCases`, `CtsViewTestCases`, `CtsWidgetTestCases`, `CtsContentTestCases`, `CtsAppTestCases`) | Apache-2.0 | Instrumentation APKs run by Tradefed over adb with `AndroidJUnitRunner`. Graphics and View need only their own APK and JNI library; Widget needs 3 helper APKs, Content about 9 and root, App 11. ATL runs Android 1.6's CTS through stand-in `adb`, `pm` and `am` and reports false positives. Whether a CTS APK runs in Win.apk through an instrumentation start is not verified; it needs `Instrumentation` to be started from outside the app, which Win.apk has no way to ask for today |
| AOSP's `frameworks/base/services` | Apache-2.0 | The classes are already in the android-all 14 jar (9,229 under `com/android/server/`, among them the activity, package and window manager services). Robolectric does not run them; it shadows them. No precedent was found for running them outside `system_server`, and what native code they need was not verified. A research question, not a plan |
| `libandroidfw`, `libutils` as source | Apache-2.0 | Both have Windows host builds in AOSP (`windows: { enabled: true }`, for aapt2). `libbinder` has none. Win.apk's resources already run on Robolectric's Java port of libandroidfw; taking the C++ would replace a working layer |
| Android Translation Layer | GPL-3.0 (main repo); bionic_translation's wrapper code has no licence file | Its framework is its own reimplementation on GTK, its libc a wrapper over glibc, its runtime real ART. The code does not fit; its two test harnesses (above) are the precedent worth following |
| Waydroid, Anbox | GPL-3.0 | A whole Android image in a Linux container. Nothing to reuse without a Linux kernel |
| Wine | LGPL-2.1+ | Maps Win32 onto POSIX, the opposite direction. For POSIX on Win32 (`fork`, signals) Cygwin is the reference (LGPL-3.0+ with a linking exception); its code was not examined |
| FEX-Emu, box64 | MIT | Both translate x86 to ARM64, the opposite of Win.apk's arm64 translation. Their thunk generators (`ThunkLibs/`, `src/wrapped/`) exist; their content was not examined |
| musl | MIT | Self-contained files, but not Bionic's behaviour, and the wrong `long double`. Second choice after Bionic's own sources, for nothing today |
| LLVM libc | Apache-2.0 with LLVM exception | Has 49 binary128 math functions on Windows; no complex, regex, wide stdio or threads there. A fallback for `long double` math if Bionic's `ld128` does not build |
| libcore's tests | Apache-2.0, GPL-2.0 with Classpath exception (ojluni) | Win.apk's core library is OpenJDK 21, so they would measure OpenJDK against libcore, not Win.apk's code |

Not verified: redistribution terms of the prebuilt CTS; an NDK build of
Bionic's tests; whether the system services run in process; measured dEQP run
times; the licence of bionic_translation's wrappers.

`THIRD_PARTY_NOTICES.txt` now names Bionic for what the shim takes from it
(`fts` and `strptime`, which it had not named, and the parts added since).

## 3. A compatibility number

Four numbers, each a percentage of an external list, each from a job that is
informational at first (`continue-on-error`, as "AOSP app layer" is) and
publishes its result as an artifact and in the job summary. A job becomes a
gate, as the UI gate is, once its list of expected passes is stable: a test
that passed at the PR's base and fails at its head fails the job.

| Number | Definition | How | Where |
|---|---|---|---|
| **Symbols** | Public x86_64 symbols of `libc`, `libm`, `libdl` at `android-14.0.0_r1` the shim has; and the share of the corpus's imports it has | The three map files, which `windows/test/bionictests/build.sh` takes with Bionic's tests, each name asked of the shim and the linker (`winapk-bionic-test --names`, `bionictests/symbols.py`; `missing.txt` beside it is what is known to be missing, and a name missing that is not there fails the step). 88.6% / 100% / 66.7% (December 2026); surveyed at 66.1% / 55.2% / 66.7%, imports 94.6% / 100% / 100% | Windows, before Bionic's tests, seconds; informational |
| **Bionic** | Tests of `CtsBionicTestCases` that pass, of those that pass on a device | The test program under `winapk-runtime --exec ... --no_isolate --gtest_filter=<suite>.*`, one process per suite so that a crash costs one suite; gtest's JSON output; `expected.txt` in the repository | Windows, with the unit tests |
| **JNI** | `CtsJniTestCases` tests that pass | The APK run as an app, its tests started by a small activity of the harness, results on the log | Windows, runtime tests |
| **GLES** | dEQP cases of Android's GLES2 and EGL must-pass lists that pass | dEQP's x86_64 Android build, the `.qpa` log read by its `log_to_csv.py` | Windows, by hand at first (time) |

A fifth, **framework**, waits for the runner question above (Robolectric's
shared tests under `--java-test`).

The Bionic number has one open decision: where the test program comes from.
Building Bionic's `tests/` outside Soong against the NDK (most files need
only gtest and libbase's headers) keeps the source pinned and reviewable but
is work whose size is unknown; fetching the prebuilt CTS zip in CI is 11 GB
per cache miss and its terms are not stated. The plan below starts with the
build, a file at a time.

## 4. Order of work

Each step is small, has a test, and changes one layer.

| Step | What | Checked by | Kind |
|---|---|---|---|
| M0 | The Symbols number: the map files and the comparison in CI, informational. Done: `windows/test/bionictests/symbols.py` (#388) | The job's own summary | new CI job: issue |
| M1 | Fixes with evidence, in the shim's own style: `swprintf`/`vswprintf` (18 apps), `getwc`/`ungetwc`/`fgetwc` (7), `flockfile`/`funlockfile` (2), then gaps 10, 13, 14 | `test/guest/bionic_guest.c` cases written from Bionic's own tests of each function | fix |
| M2 | The Bionic number: `string_test`, `stdlib_test`, `ctype_test`, `wchar_test`, `stdio_test`, `math_test`, `pthread_test` built with the NDK and run under `--exec`; `expected.txt` | Itself | new harness: issue |
| M3 | What M2 fails on, most-imported first; Bionic's own files for gaps 15 and 16 (regex, glob, complex and `long double` math) | M2's number rises; no expected pass lost | fix, per function |
| M4 | The JNI number, then gap 18's items it shows | `CtsJniTestCases` | new harness: issue |
| M5 | The GLES number on the GLES2 must-pass list; Shader Editor's crash first, as the one known failure | dEQP | new harness: issue |
| M6 | Signal delivery (gap 2): a Windows exception or a `kill` to an Android handler with a `ucontext_t`, the red zone kept | Bionic's `signal_test`, M2 | feature: issue |
| M7 | `fork` and ptys (gap 3), with #117 | Bionic's `unistd_test`, Terminal in the sweep | feature: issue #117 |
| M8 | The framework number; then whether any system service can come from AOSP | Robolectric's shared tests | research: issue |

M1 has begun: `swprintf` and `vswprintf` (gap 4), `fgetwc`, `getwc` and
`ungetwc` (gap 7), `flockfile` and `funlockfile` (gap 12) are in the shim, as
Bionic's own sources have them; then `lfind` (and `lsearch`), `wcscasecmp`
and `wcsncasecmp`, `setlinebuf` (and `setbuffer`) and `setlogmask`. 24 checks
in `test/guest/bionic_guest.c`, run on Windows by CI and under Wine here
(`windows/test/run_poc_wine.sh`'s setup). Then users and groups as Bionic's
`grp_pwd.cpp` answers them (`getpwnam`, `getgrnam`, `getgrgid`, the `_r`
forms, `getgrouplist`), with Android's own ids by name
(`src/bionic/android_ids.inc`, from `android_filesystem_config.h`); the
`getpwuid` the shim had named a system user `uid_<n>`, put every home in
`/data` and the shell in `/system/bin/sh`. Then the services database
(`getservbyname`, `getservbyport`, `getservent`: Bionic's own table,
`src/bionic/android_services.inc`), the protocol and network lookups (Android
has neither database: null, as Bionic's dummies answer, where the loader's
stub answered the same and logged a missing function), and the mount table
(`setmntent`, `getmntent`, `getmntent_r`, `endmntent`, `hasmntopt`). 63 checks
in all. Of the 33 libc symbols the corpus imports and the shim lacked, 9 are
left: `gethostbyaddr`, `daemon`, `setgroups`, `initgroups`, `wcwidth`,
`grantpt`, `res_init`, `sched_setscheduler`, `tmpnam` and `tempnam`,
`close_range`.

M1 needs none of the others. M0 and M2 are what turn "behaves like Android"
from a rule into a number.

## 5. Win.apk's own framework classes against android-all 14

Measured 2026-12-02 on the staged jars of [CI run 46806381832](https://github.com/israel2176/win.apk/actions/runs/46806381832),
against `android-all-14-robolectric-10818077.jar` (what the `aosp-*.jar` are
made from) and the SDK's `android.jar` of API 34 (`platform-34-ext7_r03`), by
reading the class files. A class is a top-level class with its nested ones.

### The public API (SDK 34)

| | Count |
|---|---:|
| Public classes of `android.jar` outside `java.*`, `javax.*`, `org.w3c`, `org.xml` | 4,262 |
| Absent from the stage | 465 |
| Public and protected members | 66,028 |
| Not resolved on the stage's classes (through superclasses and interfaces) | 7,176 (10.9%) |
| ... in absent classes | 4,242 |
| ... in Win.apk's own classes | 2,934 |
| ... in AOSP's classes (`aosp-*.jar`) | 0 |

That count was made once, by hand. It is a gate now:
`windows/test/apicheck/run.sh` resolves every public and protected class,
method and field of `android.jar` against the staged class path
(`ApiSurface.java`; the JDK's and the patched classes first) and compares the
result with `missing.txt`, a list that may only shrink: CI's "AOSP app layer" job
fails on a member the list does not have. Seeded from CI's run of 2027-01-02, on
the stage with the shipped `jre`: of 5,716 classes and 81,694 methods and fields
of the SDK's API, 1,691 lines do not resolve (315 classes, 1,199 fields, 164
methods, 13 superclasses); `windows/test/apicheck/README.md`.

An app that names one of the 7,176 gets `NoSuchMethodError`,
`NoSuchFieldError` or `NoClassDefFoundError`. Most absent classes are whole
subsystems few apps use: `android.health.connect` 153, `android.net.ipsec.ike`
48, `android.media.tv` 46, `android.telephony.mbms` 21; `android.media` 18,
`android.provider` 11, `android.net` 11 and `android.app` 10 are nearer.

### What each own class would need to become AOSP's

| Kind | Classes | SDK members it lacks | Meaning |
|---|---:|---:|---|
| own-only | 1,106 | - | Not in android-all: `com.google` 425 and `org.apache` 390 stand-ins, `androidx.window`, Win.apk's services |
| drop-in | 879 | 191 | AOSP's class has no native method, Win.apk's has none and names no host class (`com.macapk`, `com.winapk`), and every class and member AOSP's names resolves once the classes of this row and the next are AOSP's |
| closure | 384 | 1,290 | As drop-in, with classes of android-all taken along that the stage lacks: 2 at the median, 24 at most, 3 or fewer for 297 |
| link-gap | 183 | 324 | AOSP's class names a member a class that stays Win.apk's lacks: one member for 81, two for 46 |
| host-backed | 158 | 1,129 | AOSP's class has native methods, or Win.apk's is where Windows comes in: needs bodies for the natives, as `aosp-views.jar`'s have |

By package, the SDK members own classes lack and how many the first two rows
would supply: `android.media` 596 (399), `android.net` 480 (254),
`android.telephony` 451 (448), `android.provider` 440 (144), `android.system`
438 (2: `OsConstants` 376 and `Os` 60 are host-backed), `android.app` 157 (20),
`android.adservices` 92 (92), `android.bluetooth` 75 (54), `android.view` 65
(12), `android.hardware` 64 (10). `android.text`, `android.util`,
`android.database`, `android.os` and `android.content` lack almost nothing of
the SDK (14, 3, 3, 5, 7).

### What this says

- 1,263 of the 1,604 own classes that AOSP has (79%) link as AOSP's with no
  native work, and supply 1,481 of the 2,934 SDK members own classes lack.
- The classes app-compatibility fixes have been about are not among them:
  `Context`, `PackageManager`, `ContentResolver`, `Handler`, `Looper`,
  `PendingIntent`, `SQLiteDatabase` are host-backed by Win.apk's own choice;
  `Parcel`, `Binder`, `MessageQueue`, `MediaPlayer`, `MediaCodec`, `AudioTrack`
  by AOSP's natives (51, 20, 6, 49, 47, 54); `Intent`, `Bundle`, `Uri`,
  `ApplicationInfo`, `ActivityManager` are link-gap, each short of 1 to 8
  members on a class that stays Win.apk's.
- The measurement is of linking only. It does not say where an own class
  behaves differently on purpose with no host class in sight, which hidden
  members other Win.apk code reads, or how either version behaves. Including
  hidden members, own classes lack 26,403 of the 69,236 public and protected
  members AOSP's versions declare; reflection reaches those.

### Done, 2026-12-25: classes that hold or format data

The first of the drop-in and closure rows to become AOSP's (`aosp_app_take.sh`,
`DATA_TAKE`): `org.json`, `ExifInterface`, `AudioFormat`, `MediaFormat`,
`MediaDescription`, `MidiDeviceInfo`, `BluetoothClass`, `ScanRecord`,
`MacAddress`, `JobWorkItem`, `BidiFormatter` and `ErrnoException`: 372 SDK
members Win.apk's lacked. Some of what was wrong showed only in the exchange:

- `JobWorkItem.getExtras()` returned a `Bundle`, not a `PersistableBundle`, so
  no app's call to it linked; `MacAddress` had no `CREATOR`.
- `ExifInterface.saveAttributes()` saved nothing.
- `org.json` run beside AOSP's over 1,288 results: a null name was taken, the
  error texts differed, `names()` of an empty object was an empty array.
- `ErrnoException`'s message had no error name: `open failed: ENOENT (No such
  file or directory)` on a phone.

libcore's `Os` came with that message (`Libcore.os.strerror`): `Libcore`, `Os`,
`ForwardingOs` and `BlockGuardOs` are taken whole, over Win.apk's `Linux`. The
closures of `aosp-graphics.jar` and `aosp-resources.jar` each take a part, and
which part depends on what the framework lacks, so the first build without
Win.apk's `ErrnoException` had a `Libcore` with no `BlockGuardOs`. In
`aosp-app.jar` its calls to `BlockGuard`'s VM policy, which Win.apk's has not
got, are inert, so `Libcore.os.open` opens a file; before, it did not link.

`OsConstants` stays Win.apk's file and has every constant of AOSP's now, 400
more, computed from Bionic's headers (`SIGRTMIN` and `SIGRTMAX`, calls there, by hand). A device sets them at run time, so an
app reads the field, and each missing one was a `NoSuchFieldError`; the 138 it
had were right.

`Os` stays Win.apk's file too, and has every public call of AOSP's now (89 were
missing, each a `NoSuchMethodError`, and `ENOSYS` from `Libcore.os`).
`com.macapk.loader.OsCalls` does what libcore's natives do, on the shim's own
functions: the same exception names, retries and buffer positions. The types
they take are AOSP's. The shim refuses what it cannot do as it refuses native
code: extended attributes `ENOTSUP`, a terminal's calls `ENOTTY`, another
user's id through `seteuid` or `setreuid` and `capset` `EPERM`. How it differs
from a phone: `setuid`, `setgid` and `setpgid` succeed and change nothing,
`umask` is always 022, a pipe cannot be sent to another process, and a
`FileChannel` of a stream on a socket or a pipe does not read it (the stream
does). The test found two wrong errnos in the shim: a receive that `SO_RCVTIMEO`
ended was `ETIMEDOUT` (`EAGAIN` on Linux), and a socket call on descriptor -1
`ENOTSOCK` (`EBADF`).

`AutomaticZenRule` was tried and left: Win.apk's has Android 15's members, which
AOSP 14's lacks. The same holds for any class to come: compare what Win.apk's
has over AOSP 14's before deleting it.

### Done, 2026-12-26: network and Wi-Fi records, the providers' contracts

37 more classes, 328 SDK members: `CalendarContract`, `ContactsContract` and
`CallLog`; `LinkProperties`, `LinkAddress`, `RouteInfo`, `IpPrefix`,
`StaticIpConfiguration`, `DhcpInfo`; Wi-Fi's `ScanResult`, `WifiInfo`,
`WifiConfiguration`, `WifiEnterpriseConfig` and the small ones around them; LE
advertising and scanning settings, filters and results; the playback metrics
events. What was wrong and showed in the exchange:

- `PlaybackErrorEvent` had its own numbering: `ERROR_DECODER_INIT_FAILED` was
  10 and is 13, and 10 of its constants had another value or name.
- `new LinkProperties()` answered for the host's network. It is empty, as on a
  phone; `ConnectivityManager` fills the one it hands out
  (`MacApkHostNetwork.linkProperties`), and it goes in a Parcel now.
- `ScanResult.getSecurityTypes()` reads the types from the capabilities.

How it differs from a phone still: a `LinkProperties` lists no routes, and
`WifiInfo` no security type, which the host does not report. Hidden paths that
do not link: `CallLog.Calls.addCall` (the user manager's list of users) and a
managed profile's quick contact. Android 16's
`ContactsContract.RawContacts.DefaultAccount` and Android 15's `ScanResult.isTwtResponder` and
`is80211azNtbResponder` are not in AOSP 14's classes; an app is presented
Android 14 (#496), so it does not look for them.

### Done, 2026-12-26: the SDK's missing classes, network, job and channel records

Counted this time from the SDK's side: every public class, method and
non-constant field of API 34's `android.jar` that the staged jars lack (a
missing constant matters only to reflection, compilers copy its value). It was
1,204 (448 classes, 739 methods, 17 fields), and is 912 (307, 589 and 16) with
`Os`'s calls above; 276 of what is left are a `toString`, `equals`, `hashCode`
or `finalize` that a class does not declare itself.

- **Classes Win.apk had none of**, a `NoClassDefFoundError` in an app
  (`SDK_TAKE`): TV inputs, `BlobStoreManager`, `PeopleManager`, `MediaSession2`,
  Passpoint and `SoftApConfiguration`, LE audio, MTP, `DeviceAdminInfo`,
  `CloudMediaProvider`, `Notification.WearableExtender` and `CarExtender`... No
  service of theirs runs, so their managers are not handed out, as on a phone
  without the feature.
- **45 more own classes deleted**: `NetworkCapabilities`, `NetworkRequest`,
  `NetworkInfo`, `NsdServiceInfo`, `JobInfo`, `NotificationChannel`,
  `Location`, `MediaMetadata`, `android.sax`, the companion device's filters
  and others. What was wrong: `new NetworkCapabilities()` answered for the
  host's network (empty now; `ConnectivityManager` fills the one it hands out),
  an Ethernet network's `NetworkInfo` was named `MOBILE`, and an action's
  builder ignored the extender it was given.

Still absent: health connect's, the ad services', IKE, EAP and VCN, IMS, MBMS
and the SDK sandbox's (about 1.7 MB of classes for services a PC has none of),
and `android.net.sip` and `android.net.rtp`, which android-all 14 lacks too.
`registerNetworkCallback` and `requestNetwork` look at what the request asks for
now that AOSP's `NetworkRequest` can say it (`ConnectivityManager.satisfies`):
any request was answered with the host's one network, so an app that asked for
mobile data to identify its subscriber went ahead on a PC with none. One
difference from a phone is kept: a wired connection answers a request for Wi-Fi
too, or an app that asks for Wi-Fi only would be offline on a PC on a cable.

### Done, 2026-12-26: text spans, 85 more classes, and the managers' own calls

The public members of SDK 34 that did not resolve went from 912 to 637. About
85 more classes that only hold data are AOSP's (`DATA_TAKE`): the text spans
and `SpannableStringBuilder`, the credential and autofill requests,
`PackageInfo`, `PlaybackState`, `Person`, `ZenPolicy` and others. The managers
stay Win.apk's own and got the calls they lacked. What was wrong, not only
missing:

- A Wi-Fi lock or multicast lock was never held, whatever the app did.
- Styled text lost most of its spans crossing a Parcel (a notification's text,
  a saved state).
- `IpSecManager` accepted a transform and left the socket unprotected in
  silence; it throws now.
- A manifest's `<property>` was never found; the 92 test apps have at least 21.
- `queryIntentActivityOptions` was always empty.
- `DnsResolver` looked names up on the app's own executor.
- An app's `StrictMode` listener did not link: the `Violation` was not AOSP's.
- An offset given to `glVertexAttribIPointer`, `glDrawElementsInstanced`,
  `glBindBufferRange` and ten more went to GL as 32 bits where it takes 64.
  Those past the fourth argument lie on the stack on Windows, their upper half
  undefined.

`aosp-resources.jar`, `aosp-graphics.jar` and `aosp-views.jar` leave out of
their closures what `aosp-app.jar` takes, so no class is in two of them.

What is left is whole features with no counterpart here, and `finalize` and
`toString`: Health Connect (about 150 classes), IKE and EAP, SIP and RTP, VCN,
IMS and MBMS, AdServices and the SDK sandbox, `android.net.http` (Cronet).

## 6. AOSP's manifest parser in place of `Manifest.java`: feasibility

`runtime/java/com/macapk/loader/Manifest.java` (2,813 lines, a DOM reader with
its own model) and `MacApkPackageManager.java` (6,267 lines) were changed in 19
commits between 2026-11-05 and 2026-12-02, more than any other framework file.
AOSP 14's parser, `com.android.server.pm.pkg.parsing.ParsingPackageUtils`, is
in android-all 14. Tried on 2026-12-02 on a plain JVM (Linux), class path: the
staged `aosp-*.jar`, `android-framework.jar`, `macapk-loader.jar`, then
android-all 14, the framework's resources loaded as `AospRes` loads them, the
92 APKs of the sweep.

### Does it run

It parsed 91 of 92; the last was refused for `minSdkVersion` 30 against the
probe's 29, which a real run does not present. It needs:

- **79 classes of android-all**: the 62 the run loaded (40 of
  `com.android.server.pm.pkg.component`, 7 of `pkg.parsing`, 5 of
  `parsing.pkg`...) and 17 more those name. Following every class reference
  instead reaches 7,215 classes (the system server), so the take is a list, as
  `aosp_app_take.sh` is, with `ReflectClosure`'s check.
- **About 57 members Win.apk's classes lack**, all hidden API: 33 fields and
  setters of `ApplicationInfo`, 10 methods of `IntentFilter` (`setOrder`,
  `addMimeGroup`, `setAutoVerify`...), and one to three each of `ActivityInfo`,
  `PackageInfo`, `PermissionInfo`, `PackageManager`, `Signature`,
  `ComponentName`, `TextUtils`, `Parcel`, `Environment`, `StorageManager`,
  `Build`. The static check also lists 45 `R.styleable.AndroidManifest*`
  arrays; the run resolved them, which is not explained yet.
- `ParseTypeImpl.forParsingWithoutPlatformCompat()`: the default input asks a
  platform-compat service and, with none, refuses five apps that target below
  31 for a missing `android:exported`.

For the probe the missing members were supplied by AOSP's whole classes or
added to the class files; no source changed.

### Does it differ from `Manifest.java`

27,087 fields of the 91 apps compared (package, versions, each component's
exported, enabled, permission, process, intent filters; an activity's launch
mode, orientation, `configChanges`, soft input mode, task affinity, parent,
alias target; a provider's authority and permissions; the permissions used).
After representation is set aside (AOSP adds `android.app.AppDetailsActivity`
to every package, resolves a null task affinity to the package name, and
keeps mcc and mnc in `configChanges`), what is left:

| Difference | Apps | What Android does | `Manifest.java` |
|---|---:|---|---|
| `android:enabled="@bool/..."` on a service, receiver, activity or provider | 23 (services), 19 (receivers), 2, 1 | Resolves the resource: WorkManager's `SystemAlarmService` and its receivers are disabled | `!"false".equalsIgnoreCase(attr)`: enabled |
| `uses-permission` with `android:maxSdkVersion` | 23 | Not requested above that level | In the list, with the level beside it |
| `<application android:taskAffinity>` | 3 (14 activities) | Activities inherit it | null |
| Intent filters: a scheme given as a resource, a filter with no action, a `<data>` reference | 10 (14 activities) | Resolves; drops | Keeps the reference; keeps the filter |
| `configChanges` beyond mcc and mnc | 1 (2 activities) | 1191 | 0 |

Whether `MacApkPackageManager` corrects any of these later was checked only
for `enabled`: it does not.

### Steps

1. The members AOSP's parser needs. Where Win.apk's class names no host class
   and AOSP's has no native method, the class becomes AOSP's instead of
   gaining members by hand: `IntentFilter`, `ComponentName`, `PatternMatcher`,
   `Signature`, `ActivityInfo`, `ServiceInfo`, `ProviderInfo` and
   `PermissionInfo` are (`aosp_app_take.sh`, `PARSED_TAKE`), which supplies 14
   of the 57. The framework compiled against them unchanged, `LinkScan`'s list
   gained two references (`ApplicationInfo.longVersionCode` from
   `ConstrainDisplayApisConfig`, a `dumpDebug`) and lost one, the comparison
   above came out the same line for line, and `windows/test/aospapp/run.sh`
   passes. The members the parser reaches when it parses are added as AOSP
   declares them (`windows/README.md` lists them), so the comparison runs on
   Win.apk's classes as they are, with no stand-in: `windows/test/manifest/run.sh`,
   a step of CI's "AOSP app layer" job on pull requests. On the sweep's 92
   apps it reads 91 and counts 82 fields that differ beyond representation
   (`service.enabled` 23, `receiver.enabled` 19, `activity.filters` 14,
   `activity.taskAffinity` 14, `usesPermissions` 7, at the probe's API level
   29). Left for when the records are built from the parse: `ApplicationInfo`
   (33; its fields are ones apps read by reflection, so each needs its value
   where the record is built), `Parcel`'s `String8` arrays,
   `Environment.getDataDirectoryPath`, `Signature`'s callers.
2. The parser's classes into `aosp-app.jar` (`aosp_app_take.sh`, `PARSER_TAKE`:
   132 class files, the jar 0.35 MB larger), so it runs from the runtime's own
   class path: the comparison's 91 of 92 and 82 differences are unchanged with
   android-all off the class path. `LinkScan` lists 39 more member references,
   reached when a `PackageInfo` or `ApplicationInfo` is built from a parse
   (`PackageImpl.toAppInfo...`), which nothing does yet. The comparison is an
   informational CI step over the smoke apps, on pull requests.
3. Win.apk's model takes its answers from AOSP's parse, a family of fields at
   a time, the hand-written reading of that family deleted with it
   (`com.macapk.loader.AospManifest`: one parse per file, kept). The first is
   `android:enabled` of the application and every component: the comparison
   goes from 82 differences to 37 (`activity.filters` 14,
   `activity.taskAffinity` 14, `usesPermissions` 7, `configChanges` 2). Where
   AOSP's parser cannot read a file (a bundle that is not an APK, one split
   alone, a manifest Android would refuse at install) there is no parse, the
   log says so once and `Manifest` keeps what it read: a phone would not have
   installed that package. Then an activity's task affinity (its own, else
   the application's, else the package), its `configChanges` as
   `ActivityInfo` holds it on a device (mcc and mnc with what the manifest
   names), which of an activity's or a receiver's intent filters are
   registered (AOSP registers none that has no action: 11 activities of the
   corpus had one), and the permissions requested (AOSP adds
   `POST_NOTIFICATIONS` to an app that targets below 33: 7 apps). One
   difference is left of the 82, an intent filter of VLC's start activity,
   not looked into yet.

   What it costs at an app's start, from the smoke apps' logs on Windows
   (CI run 46946430140): the parse takes 155 to 180 ms where it is first asked
   for, of which about 106 ms is the framework's resources (loaded there
   instead of at the app's first `openAssets`, 124 ms in the run before) and
   4 ms the app's table (kept: the app's own load then takes 1 ms). About 50 ms
   is new, the parser's classes loaded and run for the first time; they are not
   in the class-data sharing list yet.
4. `MacApkPackageManager` answers from AOSP's `ParsedPackage` through
   `PackageInfoUtils`, one kind of component at a time, `Manifest.java`
   shrinking with it; the comparison is the test at each step.

   **The first kind is built: permissions.** `PackageInfoUtils` is in
   `lib/aosp-app.jar` (`aosp_app_take.sh`, `PARSER_TAKE`), and the permissions
   and permission groups a package declares are its records of AOSP's parse
   (`Manifest.permissionInfos`, `permissionGroupInfos`): label, description,
   icon, background permission and known certificates with the name, group,
   protection level and flags Win.apk's reader kept, and the permission trees
   `PackageInfo.permissions` holds on a device. The three places that built a
   `PermissionInfo` by hand (`getPackageInfo`, `getPackageArchiveInfo`, the
   broker's declarations) ask for it; Win.apk's `PermissionGroupInfo` is
   deleted for AOSP's. With them `getPermissionInfo`,
   `getPermissionGroupInfo`, `getAllPermissionGroups` and
   `queryPermissionsByGroup`, which threw or answered nothing, answer as a
   device's permission registry does, from the platform's manifest
   (`framework-res-34.apk`, 911 permissions), the app's and those of the
   installed packages the app may see. `windows/test/manifest/` compares the
   declared permissions of the 92 apps (no difference) and prints a
   `REGISTRY` line per answer of the registry.

   **Then the components and the application.** Every `ActivityInfo` (activity,
   alias, receiver), `ServiceInfo`, `ProviderInfo` and `ApplicationInfo` is
   `PackageInfoUtils`' record of the parse, for the app's own package, another
   installed one and an APK file (`getPackageArchiveInfo`); Win.apk adds what
   the installation gives (uid, paths, splits, library directory, installed)
   and its `ApplicationInfo` class is deleted for AOSP's. Compared field by
   field with what was answered before, over 1,068 records of 23 apps, these
   were wrong or missing: `resizeMode` (517 activities), `flags` (all 557),
   `parentActivityName`, `targetActivity` and `processName` given short in the
   manifest, `maxAspectRatio` of apps for old levels, `windowLayout`, a
   service's `foregroundServiceType`, icon, label and flags, `directBootAware`,
   a provider's label; and 126 activities whose name has no dot
   (`android:name="ContactsListActivity"`) were filed under that name, so a query by the
   class found nothing. The records of a file AOSP's parser does not take (it
   needs a newer Android than is presented, it is one split) are Win.apk's own
   reading as before; a phone does not install such a file.

   `windows/test/manifest/` compares them over the 92 apps, every public field
   of the application's record (`APPINFO-DIFF`) and of each component's
   (`COMPONENT-DIFF`), with what Win.apk's reading alone gives. What used the
   old records went with them: `Boot` installs the app's providers from these;
   `Tasks.finishAffinity` takes an affinity declared empty as none, as
   `ActivityRecord` does, where the package stood in for it;
   `startForeground` with no type is the manifest's type (81 services declare
   one), where `Service.getForegroundServiceType` answered -1.

   Found on the way: AOSP's parser refuses the platform's own file, whose
   `minSdkVersion` is 34, in a process that presents a lower API level.
   Win.apk presented each app its own then (`PresentedSdk`: the app's targetSdk
   within 29..36, never below its minSdk), so the platform's permissions are
   still Win.apk's reading: right in name, group, protection level and flags,
   with no label or description.

   **One API level for every app (#496).** Measured on CI's Windows machines,
   the same code twice (runs 51803776894 and 51807236349), at each app's own
   level and with 34 for all: of the 92 apps, 69 target 35 or 36, 13 target 34
   and 10 less, and none needs more than 34. Every app had the same result, the
   same exceptions and no missing native or function; the only last frames that
   differed are of apps whose frames differ between two runs of one level too;
   the UI gate's lines are the same. What it cannot see is what lies behind an
   app's first screen or an account. So every app is presented 34 now, as on an
   Android 14 device. How it still differs from one: an app whose `minSdkVersion`
   is above 34 runs, presented that, where a device would not install it. The
   parser's refusal is gone with it; reading the platform's permissions through
   the parser is left to do.
   `getGroupOfPlatformPermission` and `getPlatformPermissionsForGroup` stay
   as they were: on a device they are PermissionController's table, which
   Win.apk has no copy of.

## 7. ART's run-tests through the DEX converter

Win.apk runs an app's code on HotSpot after converting its DEX to JVM classes
(`com.macapk.dex`), where a phone runs it on ART. `platform/art`'s `test/`
folder (1,003 tests at `android-14.0.0_r1`, Apache-2.0) is ART's own measure
of that behaviour: each test a small program and the output ART gives.

`windows/test/artrun/run.sh` takes the tests that are plain Java (a `src/`
folder and `expected-stdout.txt`; no native library, smali, second DEX or
build script of their own), 411 of them, and sends each the way an app's code
goes: `javac`, `d8` to DEX, the converter, then `java` over the staged
framework, standard output against ART's. On Linux, about 7 minutes on six
cores. A CI job on pull requests and every night, with `pass.txt` beside the
script as the list a change must not shorten: how many pass is informational,
but a test of `pass.txt` that no longer passes fails the job and "CI result"
(a timeout only warns).

Run as the runtime runs an app's code (no bytecode verification, the serial
collector, the argument ART's own runner gives every test), measured
2026-12-03 on this branch's build: **389 of 411 pass (94.6%)**. Three do not
compile outside ART's build (they name classes its build generates). The 19
that differ, looked at one by one:

| Why | Tests |
|---|---|
| Reads ART's or libcore's internals, which HotSpot's classes do not have (`dalvik.system.VMRuntime`'s state, `Field.getOffset`, `libcore.io.Memory`, `BaseDexClassLoader.pathList`, a thread's `systemThreadGroup`), or prints what only ART has (its JIT's tracing, its GC after a failed link, its own reflection listing of `String`) | `046-reflect`, `082-inline-execute`, `087-gc-after-link`, `100-reflect2`, `104-growth-limit`, `129-ThreadGetId`, `140-field-packing`, `150-loadlibrary`, `496-checker-inlining-class-loader`, `545-tracing-and-jit` |
| A class that is missing or whose initializer failed: ART and HotSpot throw at different moments, and JDK 21 gives the later `NoClassDefFoundError` a cause of its own | `124-missing-classes`, `174-escaping-instance-of-bad-class`, `829-unresolved-enclosing` |
| An exception's type or text: `String.getChars` into a short array is `ArrayIndexOutOfBoundsException` on Android and `StringIndexOutOfBoundsException` on JDK 21; an array index message is `length=5; index=82` on Android | `020-string`, `667-out-of-bounds` |
| A direct `ByteBuffer` has a backing array on Android and none on HotSpot | `070-nio-buffer` |
| A method over the JVM's 64 KB limit that the converter cannot split (it becomes a stub that throws) | `083-compiler-regressions` |
| The harness, not the runtime: the machine's locale (since 2027-01-02 `run.sh` has the JVM print in UTF-8, and it passes everywhere); a test that opens its own DEX by `DEX_LOCATION` | `092-locale`, `086-null-super` |

None is a wrong translation of DEX code. What an app can meet of these: the
direct buffer's array (`buffer.array()` on a direct buffer throws here), the
64 KB limit (8 apps of the popular-apps pass had such a method), and code that
tells the two exceptions apart. The first two are the converter's and the
core library's known limits; neither is a small fix.

**The smali tests, added 2026-12-25.** 107 more tests are written in smali,
DEX instructions no Java compiler gives: irreducible loops, registers whose
type depends on the way taken, constants that are zero and null at once, dead
and odd catch blocks. They are the harder half for a converter. `run.sh`
assembles them with Google's smali and merges them with `d8`, as ART's build
does: **97 of 107 pass (90.7%)**, so 486 of 518 together
(487 with `092-locale`, which passed on CI's machine only and now on every one). The 10 that differ:

| Why | Tests |
|---|---|
| Code that is wrong on purpose, which ART's verifier refuses with a `VerifyError`; the runtime runs an app's code unverified, so it loads (`142` also reads the class loader's `pathList`) | `135-MirandaDispatch`, `142-classloader2`, `506-verify-aput`, `518-null-array-get`, `600-verifier-fails` |
| `invoke-super` naming a class that is no superclass: `NoSuchMethodError` on ART, run here | `594-invoke-super` |
| A broken or missing class that ART only meets when the code using it runs, and HotSpot when the class near it is loaded or reflected on | `595-error-class`, `675-checker-unverified-method`, `803-no-super` |
| ART's method tracing | `802-deoptimization` |

None is a wrong translation of valid code, and no compiler gives the code of
the first two rows.

The 485 tests left out need ART's test library (`libarttest`), a second DEX
or a build script; `139-register-natives`-style JNI tests belong with #389.

## 8. Bionic's own tests through the shim

An app's native code calls Android's C library, which here is Win.apk's shim
(`windows/src/bionic/`, `windows/src/mini_bionic.cpp`) over the UCRT and
Win32. `platform/bionic`'s `tests/` folder (`android-14.0.0_r1`, BSD) is how
Google checks that library on a device, about 4,000 GoogleTest cases.

`windows/test/bionictests/build.sh` builds them with the NDK (r26d, API 34,
x86_64) into one Android program, `bionic-tests`, a PIE as an app's own
executable is: 139 of the 156 test files. Ten do not compile outside the
platform's build (they read Bionic's private headers) and seven need the
platform's helper libraries or the dynamic linker's own test libraries; the
script writes both lists. `run.py` runs the program as the shim's
`posix_spawn` runs an app's child program (`--exec`, `host/exec_main.cpp`),
one process per suite, marks a test that ends the process as CRASH and one
that does not end as TIMEOUT, and runs the rest of its suite again; a test
that fails runs once more in a process of its own, as on a device, and one that
passes only there is named in `alone.txt` and the summary. Death
tests are left out: they need `fork`, which the shim does not have (#117).
Two CI jobs on pull requests and every night: the program built on Ubuntu, run
on Windows; `pass.txt` beside the script is the list a change must not
shorten, and a test of it that no longer passes fails the job and "CI result"
(`TIMEOUT` and `NOTRUN` only warn). The tests are compiled with `-fno-builtin`, as AOSP compiles them:
without it the compiler answers `creal`, `copysignl` or `aligned_alloc(...) ==
nullptr` itself and the shim's function is never called.

### What it found

The first run, on the shim as it was (under Wine): **1,426 of 2,723 pass**. The largest
cause was not a wrong answer but a missing function. The tests import 403
functions the shim did not have, and a missing import is not a link error
here: the loader gives it a stub that returns 0, so the caller goes on with a
wrong value. An app meets the same.

322 functions were added, each as Bionic defines it and each checked by
Bionic's test of it; `iconv` and `regcomp`, which only refused, now work:

| Area | Added |
|---|---|
| `<math.h>` | the long double functions (binary128, as x86_64 Android's), the classification functions, Bessel, `lgamma_r`, `remquo`, `scalbln`, `significand`, `nexttoward`, `copysignl`, `fmal`, `finitef` |
| `<complex.h>` | all 66 |
| `<string.h>`, `<stdlib.h>` | `strchrnul`, `memset_explicit`, `swab`, `getsubopt`, `insque`/`remque`, `imaxabs`/`imaxdiv`, the `_l` forms, `0b` numbers in the `strtol` family, `hsearch` with its `_r` forms |
| `<iconv.h>` | `iconv_open`, `iconv`, `iconv_close` as Bionic's own: ASCII, UTF-8, UTF-16, UTF-32, `wchar_t`, `//IGNORE`, `//TRANSLIT` |
| `<regex.h>` | `regcomp`, `regexec`, `regerror`, `regfree` over the C++ library's POSIX grammars (they only refused); `REG_NEWLINE` by searching each line. Bionic's own is Henry Spencer's, so an expression at the edge of the grammar may be read differently |
| `<wchar.h>`, `<uchar.h>` | `wcpcpy`, `wcsncat`, `wcsspn`, `wcstok`, `wcsdup`, `wmempcpy`, `towctrans`, `wcstoimax`, `wcsftime`, `fputwc`/`fputws`, `mbrtoc16`/`c16rtomb`, `mbrtoc32`/`c32rtomb` |
| `<threads.h>`, `<pthread.h>` | C11 threads (`thrd_*`, `mtx_*`, `cnd_*`, `tss_*`, `call_once`), barriers, the rwlock, barrier, mutex-protocol and inherit-sched attributes |
| `<stdio.h>`, files | `statx`, `fgetpos`/`fsetpos`, `creat64`, `freopen64`, `statvfs64`, `posix_fadvise64`, `futimes`, `lutimes`, `futimesat` |
| `<unistd.h>` and others | `sysconf` for every name Bionic answers, `get_nprocs`, `get_phys_pages`, `getloadavg`, `getlogin`, `setprogname`, `timespec_get`, `thrd_sleep`, termios' `cf*` functions, classful `inet_*`, `ether_aton`/`ether_ntoa`, utmp's no-ops |

Wrong answers put right on the way:

- `aligned_alloc` refuses a size that is not a multiple of the alignment;
  `strsignal` names the real-time signals from `SIGRTMIN` (41, as Bionic keeps 32 to 40: `sigprocmask`
  holds 32 blocked and the rest unblocked); `wcstold` returns
  a binary128.
- A `pthread_key_t` is its slot with the top bit set, as Bionic's, so a key
  never created (0) or already deleted is `EINVAL`, not somebody else's slot.
- A timed wait (mutex, condition, rwlock) checks its timeout as Bionic does:
  nanoseconds out of range are `EINVAL`, a clock that is neither
  `CLOCK_REALTIME` nor `CLOCK_MONOTONIC` likewise;
  `pthread_condattr_setclock` refuses such a clock and no longer clears the
  attribute's shared bit.
- A thread has a name: `pthread_setname_np` keeps 15 characters (`ERANGE`
  past them), `pthread_getname_np` and `prctl(PR_GET_NAME)` read it back, a
  new thread starts with its creator's. `pthread_detach` of a thread being
  joined and a second `pthread_join` are `EINVAL`.
- `clock_getres` is a nanosecond and `EINVAL` for a clock there is none of;
  `nanosleep` refuses negative seconds; `faccessat` and `fchmodat` refuse the
  flags Bionic refuses.
- `statx`, System V semaphores and message queues, `pidfd_open` and
  `close_range` had no function at all, so each "succeeded" with nothing
  done. `statx` answers from `fstatat` now; the others are `ENOSYS`, as on a
  phone or on a kernel older than the call.

After them, on Windows (CI run 47013146880): **1,956 of 2,723 pass, 71.8%**
(1,938 under Wine, whose C runtime computes some `<math.h>` results
differently). `pass.txt` is that run's list.

### What is left

767 tests do not pass: 667 fail, 58 end the process, 9 do not end and 33 skip
themselves. By Bionic's suite:

| Suite | Not passing | Mostly |
|---|---:|---|
| `stdio`, `stdio_ext` (each test twice, with and without FORTIFY) | 248 | `fmemopen`, `open_memstream`, `funopen`, the wide `scanf` family, `%a` and `%La` digits, `%C`/`%S`, `%m`, the stream's buffer and its close-on-exec flag (since written, `streams.cpp` and `scanf.cpp`: about 20 of 199 are left, `fork` and a shell to `popen`) |
| `unistd` (twice likewise), `spawn` | 117 | `fork`, `exec`, `clone`, `posix_spawn`'s attributes (#117); `brk`; `pathconf`, `sysconf(_SC_ARG_MAX)` (since fixed) |
| Files: `dirent`, `fcntl`, `sys_stat`, `glob`, `ftw`, `sys_xattr` | 69 | `O_TMPFILE`, `scandirat`, symbolic links, extended attributes |
| `pthread` | 46 | stack and guard attributes, scheduling, robust and priority-inheritance mutexes, tests that read a thread's state from `/proc` |
| `signal` | 34 | `sigqueue` (since added), `sigaltstack`, `sigsuspend`, real-time signals (since done, #391; `getrlimit(RLIMIT_SIGPENDING)` still answers unlimited, while the queue has the kernel's limit) |
| `wchar`, `wctype`, `uchar` | 28 | wide streams, `wcwidth` and the character classes beyond Latin-1 (below) |
| `time` | 26 | POSIX timers (since added, `timers.cpp`); `TZ`, zone names and `strftime`'s `%c`, `%s`, `%Z` (since Bionic's own, below; two are left: `fork`, a parent process's clock) |
| `stdlib` | 22 | pseudo-terminals, `system`, `realpath` (below) |
| `netdb` | 19 | `gethostbyaddr`, `gethostent`, the host names of loopback (since added) |
| `math_h` (twice, the second with long double) | 12 | a result one unit in the last place off |
| The other suites, a few each | 146 | |

Three findings the numbers do not show:

- The wide-character classes (`iswalpha`, `towupper`) knew ASCII and Latin-1
  and `wcwidth` was missing: Bionic answers all of them from ICU's character
  properties. (Since: they ask Windows' ICU, `icu.cpp`, as Bionic asks
  Android's.)
- `realpath` answers with the host's path (`C:\...`) where `getcwd` answers
  with a rooted one (`/C:/...`) and an app's own files have Android names
  (`/data/user/0/<pkg>`): three spellings of one place. Which one native
  code should see belongs with the path mapping (`paths.cpp`), not here.
- The tests read `/proc` for much of what they check (a thread's state, the
  mappings, the open descriptors): about 30 of the failures are that and not
  the function under test. An app on Android 10 and later cannot read most
  of it either.

Three of these were not point fixes: `stdio`, `math_h` and `time`. The first
two are answered by the host's C runtime, whose formatting and last digits are
Microsoft's, and each difference is patched in the shim after the fact; time
zones are Windows' (a zone is "STD" or "DST", `TZ` is not read, `%Z` prints
Windows' name of the zone). Bionic's own `stdio` (OpenBSD's, over
`read`/`write`), its `libm` (FreeBSD's msun) and its `tzcode` (over the
tzdata file every Android has) are plain C with the licences the shim already
carries; built into the shim over its `read`, `write` and `lseek`, they would
give Android's answers by construction and close most of 286 tests' worth at
once. That replaces a layer, so it
is an issue (#388), not a change made here. (Since: `stdio` is Win.apk's own,
`streams.cpp`, `scanf.cpp` and the rest of `printf.cpp`, written to Bionic's
behaviour over the shim's descriptors. `time` is Bionic's `tzcode` as it is,
`third_party/tzcode`, over the zone file a device has, `bin\aosp\tz\tzdata`,
made from IANA's release by `scripts/update_tzdata.sh`; guest code that reads the
file itself, as Go and cctz do, finds it at `/apex/com.android.tzdata/etc/tz/tzdata`.
`libm` stays the host's: six tests differ, each in the last digit.)

### The NDK's other libraries

`symbols.py` counted libc, libm and libdl, from Bionic's map files. An app's
native code links against about two dozen more (liblog, libandroid, libEGL,
libGLESv3, libvulkan, libmediandk, libaaudio, libicu...), and a name missing
there was found only when an app imported it (#132, #133, #413).
`symbols.py --ndk` counts those too. The names are the ones the NDK's own
x86_64 stub libraries define at API 34 (r26d; `ndksymbols/build.sh` writes
them as `<lib>.txt`), which is what an app can link against. Win.apk has no
export table per library: every system library is one handle, answered by the
shim and then the host's resolvers in turn (`host/guest_libs.cpp`,
`resolve_system`), and only the runtime has them all. So an app asks: the
probe APK `ndksymbols.apk` dlopens each library and dlsyms each name in
`winapk-runtime`, and logs the ones it is not given (`NDKSYM` lines).
`ndk_missing.txt` is the list a change must not lengthen: the Bionic tests' job
fails when it would grow.

What the count says and does not: a name counts when `dlsym` finds it under
any system library's name, so it says the name is answered, not which library
answers it nor that it behaves as Android's. libicu's share depends on the
PC's `icu.dll`.

CI's run of 2027-01-02: **2,472 of 2,763 (89.5%)**. All of `libGLESv2`, `libGLESv3`, `libOpenSLES`, `libbinder_ndk`, `libjnigraphics`, `libnativehelper`, `libneuralnetworks`;
of the others:

| Library | Symbols | In Win.apk |
|---|---:|---:|
| `libEGL` | 73 | 55 |
| `libGLESv1_CM` | 278 | 221 |
| `libOpenMAXAL` | 44 | 0 |
| `libaaudio` | 67 | 56 |
| `libamidi` | 14 | 0 |
| `libandroid` | 323 | 256 |
| `libcamera2ndk` | 69 | 57 |
| `libicu` | 306 | 300 |
| `liblog` | 18 | 6 |
| `libmediandk` | 300 | 268 |
| `libnativewindow` | 30 | 26 |
| `libstdc++` | 13 | 12 |
| `libsync` | 3 | 0 |
| `libvulkan` | 233 | 231 |
| `libz` | 93 | 85 |

## 9. CtsJniTestCases in Win.apk

Google's own tests of JNI and of how an app's libraries load (AOSP 14's
`cts/tests/tests/jni`), built with the SDK's tools and the NDK as one app
(`windows/test/jnicts/build.sh`): the module's sources as they are, an activity
in place of its instrumentation. `run.sh` runs it and compares each test with
`known.txt`, a step of CI's "Bionic's tests through the shim" job.

159 of 162 pass. What the first run found, fixed with it:

- `JNIEnv::GetVersion` answered HotSpot's `0x150000`; ART's is
  `JNI_VERSION_1_6`.
- `android_get_LD_LIBRARY_PATH`, which libdl exports, was not there: a call
  through its weak symbol ended the process.
- A system library opened by any path that ended in its name, so
  `/system/lib64/libicuuc.so`, which no phone has since Android 10, opened,
  and a library an app ships under a system library's name was not loaded from
  its own path. (Since: once the app has loaded its own, a `DT_NEEDED` entry of
  that name is the app's library too; the walk asks the loaded libraries first,
  as `dlopen` does.)
- `libnativehelper.so` (public since Android 12) was not found:
  `JNI_GetCreatedJavaVMs` and `AFileDescriptor_*`.

What is left: `libRS.so` (RenderScript) is not there; there are no linker
namespaces, so a library that two class loaders' libraries both need is one
copy, where Android loads one for each; and `/system/lib64` and the APEXes'
library folders are not there as folders.

## 10. Robolectric's tests in Win.apk

Robolectric keeps tests of the framework that must pass on a device too
(`integration_tests/ctesque`), and most of CTS's graphics tests
(`integration_tests/nativegraphics`), all written for JUnit 4 with
androidx.test. `windows/test/ctesque/build.sh` builds both, from the copy AOSP
keeps of Robolectric, as two apps with the SDK's tools; an activity runs them,
each class on its own, and `standin/` answers what the tests ask of Robolectric
itself (the API level, a few "shadows") as a device would. `run.sh` compares
each test with the module's `known.txt`; a step of CI's "Bionic's tests through
the shim" job.

ctesque: 412 of 418 pass; the first run, 384. nativegraphics: 729 of 745, of a
suite the first run did not reach the end of. What they found, fixed with them:

- `Path.getPathIterator` (API 34) ended the process: AOSP's native writes the
  points at the address `VMRuntime.addressOf` gives of a Java array, which
  HotSpot has none of to give.
- `BitmapFactory.decodeFileDescriptor` gave null and `ImageDecoder` refused a
  `File`: AOSP's natives take the descriptor's number, which Java's have not on
  Windows. Only HEIF and AVIF were read from one.
- SQLite's errors were other exceptions with other messages, a query that
  failed midway ended quietly, `REGEXP` was missing, and an open database's
  file could not be deleted.
- `ContentResolver.openInputStream` and its like gave null for an address no
  provider serves, where Android throws `FileNotFoundException`, and did not
  open `android.resource:`. Its queries and calls still give null or 0 for an
  unknown provider where Android's `insert`, `update`, `delete` and `call`
  throw `IllegalArgumentException`.
- `Time`, `Rational`, `SpannableString`, `SpannedString`, `MimeTypeMap`,
  `MotionEvent`, `KeyCharacterMap`, `CookieManager` and `PackageManager`
  differed from AOSP in details; `Rational`, the two strings and `MimeTypeMap`
  are AOSP's own classes now.

The largest group left is one cause: an `ImageReader`'s window is a stub on
AOSP's graphics, so a frame drawn into it, `Bitmap.createBitmap(Picture)`'s
among them, does not come back.

## 11. dEQP's GLES2 and EGL tests in Win.apk

dEQP is the graphics part of CTS (AOSP 14's `external/deqp`).
`windows/test/deqp/build.sh` builds its GLES2 and EGL modules with the NDK as
one app, with Android's must-pass lists beside it; `run.py` runs a list in
batches, as Tradefed does on a device, takes a case that ends the process as
Crash and goes on with the rest, and counts as CTS counts (NotSupported is a
pass). CI runs both lists on Windows (Direct3D's WARP), informational, on
pull requests, in about seven minutes. By hand:

```bash
windows/test/deqp/build.sh deqp-out
python windows/test/deqp/run.py results deqp-out/deqp.apk deqp-out/gles2-master.txt -- stage/bin/winapk-runtime.exe
```

| List | Windows, WARP | Wine, llvmpipe |
|---|---|---|
| GLES2, 14,269 cases | 13,904 (97.4%) | 13,716 (96.1%) |
| EGL, 3,825 cases | 3,783 (98.9%), before the last two fixes below | 3,823 (99.9%), from 3,667 at first |

What the EGL list found, fixed with it. Of the pbuffer Win.apk puts behind an
app's window (`windows/host/gl/guest_gl.cpp`):

- The first viewport and scissor box were the pbuffer's, a square larger than
  the window, so an app that never calls `glViewport` drew stretched and cut.
- In a config without alpha, pixels read back had alpha 0 until something
  cleared the whole surface.
- `eglQuerySurface` answered for what only a pbuffer has, where the value must
  be left alone.
- The error of a window surface that could not be made was read for the log,
  and the app was told `EGL_SUCCESS`.

And of the configs an app is offered (`windows/host/gl/gl_configs.h`), which
only Windows showed: ANGLE has RGBA4444 configs there, and EGL sorts the
smallest first, so an app that names no color sizes and takes the first got a
window of 16 shades a channel where a phone gives RGB565. RGBA4444 and
RGBA5551 are no longer offered: 12 `preserve_swap` cases failed by it.

Then, of images and buffers:

- `glCopyTexSubImage2D` into a texture whose storage is an `EGLImage` crashed
  (16 cases). Not the sharing: ANGLE's Direct3D 11 renderer takes every
  texture's storage there for an ordinary 2D one, and an image's is another
  class. The runtime's forwarder does that copy as a `glBlitFramebuffer`
  (`windows/host/gl/gl_images.cpp`).
- `libandroid.so` had no `AHardwareBuffer` (13 cases, each a call through a
  null pointer). It is `windows/host/ndk_hardware_buffer.cpp` now: memory
  until an `EGLImage` is made of it (`eglGetNativeClientBufferANDROID`,
  `EGL_NATIVE_BUFFER_ANDROID`), then a texture its CPU locks read and write
  back; `native_hardware_buffer.cpp` gives native code the one behind a Java
  `HardwareBuffer`, and the other way. `AHardwareBuffer_isSupported` says no
  to, and an allocation refuses, more than one layer, mipmaps, cube maps, protected content,
  depth or stencil the CPU reads or writes, and YUV that GL samples; a buffer cannot be
  sent to another process.
- A swap of a floating-point window surface left the app a
  `GL_INVALID_OPERATION`: its pixels were read as bytes, which ANGLE reads as
  floats alone.

What is left in GLES2 on Windows is ANGLE's on Direct3D 11: front and back
stencil masks that differ and a constant color blended with a constant alpha,
which Direct3D has no way to do and ANGLE refuses with `GL_INVALID_OPERATION`
(`fragment_ops`), and a depth range from far to near. Under Wine two-component
byte attributes fail too, the two EGL cases left there among them.

## 12. Where the issues came from (December 2026)

152 issues (#43 to #515) were classified from the text of each issue, its
comments and the pull request that fixed it, beside four read-only reports on
the tree. Nothing was run for it. The classes overlap, the causes of #508 to
#515 are hypotheses, and six issues have no known cause. About 30 of the 152
are not runtime compatibility: 15 planning, test or app's-own-behaviour
issues and 15 launcher or install issues, eight of them "ARM32 only".

### The root causes, ranked

| # | Class | Issues | Examples |
|---|---|---:|---|
| 1 | An own copy of an Android component behaves differently from the original | 39 | #119 RelativeLayout, #124 lifecycle, #393 manifest parser, #410 Settings defaults, #436 `sysconf` |
| 2 | A missing API or symbol, often answered by a stub that returns 0 | 23 | #114 `__pwrite_chk`, #133 libmediandk, #224 `StructStat`, #374 `CompatChanges`, #444 `swprintf` |
| 3 | Packers and protectors inspecting the process | 20 | #181, #182, #211, #359, #426, #432, #509; 12 of the newest 38 issues, at least 10 unfixed |
| 4 | Linux semantics over Windows | 18 | #122 abstract sockets, #123 `/proc`, #198 `flock`, #375 `MSG_PEEK`, #472 host paths leaking |
| 5 | HotSpot is not ART | 16 | #180 stack size, #196 `JNI_OnLoad` order, #310 catch resolution, #440 the 64 KB method limit |
| 6 | Device identity and environment | 14 | #85 `HARDWARE`, #208 installer name, #496 API level |
| 7 | arm64 ABI thunks | 9 | #334 `fenv_t`, #412 `va_list`, #323 `dlsym` past the wrapper |
| 8 | Performance | 6 | two were correctness bugs (#114, #149) |

They were closed by 57 point fixes, 16 added functions and 13 adoptions of
AOSP or Bionic code; 39 are not fixed. Three apps took two to four pull
requests each (#210, #211, #240).

### What design prevents each

- **Adopt the original** (classes 1, 2, 7). Each layer taken whole stopped
  producing its class: views, resources and the app layer ended #118 to #130,
  which had been patched one by one before. On the native side only tzcode is
  Bionic's. Adoption would have prevented most of the 39 + 23 issues of
  classes 1 and 2, less the missing host features (#246, #332).
- **One home** (classes 4, 6, part of 3). System properties were in two
  tables, `/proc` in five files, `/system` and `/apex` paths in eight, system
  call numbers in two tables. About 12 issues trace to it (#85, #123, #345,
  #411, #413, #431, #432, #444, #472, #496, #509, #74).
- **Conformance gates** (classes 2, 5, 7). Every suite found unreported
  defects on its first run: Bionic 1,426 of 2,723 passing, JNI 159 of 162,
  ctesque 384 of 418, ART 486 of 518 (sections 7 to 10).
- **An automatic backlog.** 102 sweep logs showed no stub hit while 483 libc
  symbols were absent: the sweep stopped at the first screen, and a stub is
  logged only when called.
- **Not designed away**: hardware attestation (#359, #430), protectors that
  patch ART's internals, `fork`, ARM32, Windows host features (#348, #373).

### The moves, ranked, and their first steps

"In the tree" was checked against this tree (January 2027); structural moves
(4 to 11) start as an issue.

| # | Move | First step | In the tree |
|---|---|---|---|
| 1 | The suites as non-shrinking base-versus-head gates | Remove `continue-on-error` from the Symbols step | Remains: the step is still informational. Only Bionic's and ART's `pass.txt` fail their jobs |
| 2 | An unresolved strong symbol fails `dlopen`, as Bionic does | Log every stubbed import per library at load; report it in the smoke job | Done: the `stub-imports` lines, and the smoke report's backlog. Refusing the library remains |
| 3 | API-surface and NDK-symbol gates | `android.jar` 34 against the staged jars with a `missing.txt` that cannot grow | Done (`test/apicheck/`, `symbols.py --ndk`): both lists are seeded, and CI fails when either would grow |
| 4 | Finish #393: PackageManager's records only from AOSP's parser | Read `framework-res-34.apk`'s permissions through the parser | Remains (`BrokerPermissions.platform` reads it with `Manifest.parse`) |
| 5 | Take the remaining drop-in classes, then `Intent`, `Bundle`, `Uri` | Rerun the classifier, extend `DATA_TAKE` for `android.util` | Remains |
| 6 | Bionic or upstream source for kernel-free libc (libm, regex, printf/scanf, strtod) | msun as `third_party/libm`, built as tzcode is | Remains |
| 7 | One raw system call table for x86_64 and arm64 | Both number lists in one file | Done: `include/winapk/linux_syscalls.h`, checked against the kernel's headers. Remains: calls neither answers (`getdents64`, `statx`, `clone`) |
| 8 | One device manifest and one Android path door | Generate the native property defaults and `SystemProperties`' from one source | Done: `device_props.inc`, `gen_device_props.py --check`, two tests. Remains: the path door (`/proc`, `/system`, `/apex`) |
| 9 | Bionic's linker semantics, tests first | `build.sh` compiles `bionic/tests/libs`; the dlfcn, dl and elftls suites as a pass list | Remains. One namespace rule was added on its own: a platform file that is no public library does not open by path |
| 10 | arm64 in the suites; an ABI table from Bionic's headers | jnicts built for arm64 with a maximum-arity `Call*MethodV` case | Remains |
| 11 | libcore's `dalvik.system` loaders, one libart stand-in, a protector corpus | `dlopen("libart.so")` answered the same for every app | Done otherwise than proposed: for every app `dlopen` of `libart.so` finds nothing by name and is refused by its path, as a device's namespace refuses it. Remains: which apps see the stand-in in the maps is still chosen by the protector's file name |
| 12 | Detection past the first screen; reports that can be acted on | The screens crawl in the sweep with an aggregated backlog; the ARM32 refusal without "Report a problem", the Store filtered by ABI | Done: `sweep.py --screens` and `backlog.py`, in the sweep (by hand and its weekly night run) and, the backlog, in the smoke test's report. Remains: the ARM32 and Store parts |

Moves 1 to 3 and 12 are small and measure the rest. Moves 4, 6, 7, 9, 10 and
11 own disjoint files; 5 follows 4, and 8 is coordinated with 6. Left
unranked for lack of evidence on cost: Android's multi-process model always
on (#395, #420), and AOSP's `Handler`/`Looper`, SQLite and managers over AIDL.

What the data does not show: no count per move is measured (they are
attributions by reading), and whether the gates' run time fits CI is untested.
