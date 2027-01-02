// native_log.cpp -- com.macapk.loader.NativeLog on Windows.

#include "host_natives.h"
#include "winapk/linker.h"
#include "winapk/log_line.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <atomic>
#include <cstdint>

#include <jvmti.h>

namespace winapk::host {

namespace {

// MACAPK_LOG_LEVEL gates the output the same way upstream's Log_print does:
// V=2 D=3 I=4 W=5 E=6, default everything.
int log_min_level() {
    static const int level = [] {
        const char* e = std::getenv("MACAPK_LOG_LEVEL");
        return (e && *e) ? std::atoi(e) : 0;
    }();
    return level;
}

void JNICALL Log_print(JNIEnv* env, jclass, jint level, jstring tag_j, jstring msg_j) {
    if (level < log_min_level()) return;
    const char* tag = tag_j ? env->GetStringUTFChars(tag_j, nullptr) : "";
    const char* msg = msg_j ? env->GetStringUTFChars(msg_j, nullptr) : "";
    const char* lv = level <= 2 ? "V" : level == 3 ? "D" : level == 4 ? "I" : level == 5 ? "W" : "E";
    // Upstream's tags name the Mac port ("Mac.apk.ActivityHost"); the log the
    // user reads here is Win.apk's. Only the printed tag changes.
    const bool mac_tag = std::strncmp(tag, "Mac.apk", 7) == 0;
    // One write for the line (winapk/log_line.h): another thread's "PROBE ..." line on stdout
    // cannot land inside it.
    winapk::write_stderr_line(std::string("[") + lv + "] " + (mac_tag ? "Win.apk" : "") +
                              (mac_tag ? tag + 7 : tag) + ": " + msg + "\n");
    // stderr is buffered (runtime_main.cpp, buffer_stderr): warnings and errors
    // go out at once, so the lines before a crash are on disk.
    if (level >= 5) std::fflush(stderr);
    if (tag_j) env->ReleaseStringUTFChars(tag_j, tag);
    if (msg_j) env->ReleaseStringUTFChars(msg_j, msg);
}

// android.os.SystemClock.elapsedRealtimeNanos(): CLOCK_BOOTTIME, a clock every
// process shares. It used to count from this process's start, so two processes
// of one app disagreed by the time between their starts: the Play Store's
// background process stamps its gRPC calls with elapsedRealtime, the main
// process measured "duration (-14 s) must not be negative" from them and every
// install-queue call failed. The performance counter, converted as the guest's
// clock_gettime(CLOCK_BOOTTIME) is (bionic monotonic_ns), is the system-wide
// monotonic clock HotSpot's System.nanoTime() reads too.
jlong JNICALL Log_bootTimeNanos(JNIEnv*, jclass) {
    static const LONGLONG freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<jlong>(c.QuadPart / freq * 1000000000LL + (c.QuadPart % freq) * 1000000000LL / freq);
}

// Upstream raises the calling thread to the interactive QoS class, so that a
// busy app cannot starve the thread that drives frames and animations. The
// Windows lever is the thread priority. Called on the thread to boost.
void JNICALL Log_boostCurrentThreadQos(JNIEnv*, jclass) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
}

// Upstream's JNI-call tracer is a Mac debugging aid with no Windows
// counterpart; the call is a no-op there too unless MACAPK_TRACE_JNI is set.
void JNICALL Log_installJniTrace(JNIEnv*, jclass) {}

// ---------------------------------------------------------------------------
// pairip integrity-gate emulation.
//
// pairip (Google Play Integrity's method virtualization) compiles the real
// bodies of some methods to its own bytecode inside libpairipcore.so and calls
// them through com.pairip.VMRunner.invoke -> executeVM(byte[] program,
// Object[] args). It also runs a startup/integrity *program* the same way, with
// an empty args array; that program is the one that false-detonates on a
// non-stock environment (here it reaches a raw clone(2)/syscall 220 that the
// shim cannot service, and the process dies in libpairipcore).
//
// The gate, generically and with no per-app knowledge:
//   * captures the address libpairipcore binds to the native executeVM (via a
//     JVMTI NativeMethodBind event, matched by the framework-fixed name and
//     signature), armed from register_host_natives before the app loads
//     VMRunner;
//   * rebinds VMRunner.executeVM to pairip_gate (RegisterNatives), on Boot's
//     call to nativeRegisterPairipGate;
//   * pairip_gate: nargs==0 (the integrity/startup program) -> return null,
//     which skips detonation; nargs>=1 (a resolver or a real method body that
//     the app genuinely needs) -> run the captured real executeVM under the
//     translator's detonation guard.
//
// The app's own Java-level SignatureCheck.verifyIntegrity still runs, so an app
// that truly tampered with itself still detects it; only the native program
// that cannot survive emulation is short-circuited.
// ---------------------------------------------------------------------------

// Address libpairipcore bound to the native executeVM. Written by the
// NativeMethodBind callback, read by pairip_gate. void* (a JNI fn ptr).
std::atomic<void*> g_pairip_real_executeVM{nullptr};

// Our gate; declared here so the capture callback can tell its own address
// apart from the real one (RegisterNatives to the gate also fires a bind).
jobject JNICALL pairip_gate(JNIEnv* env, jclass cls, jbyteArray program, jobjectArray args);

const char kExecuteVmName[] = "executeVM";
const char kExecuteVmSig[] = "([B[Ljava/lang/Object;)Ljava/lang/Object;";

// JVMTI NativeMethodBind: fires for every native method the JVM binds. We only
// care about com.pairip.VMRunner.executeVM; its name+signature are fixed by the
// pairip framework, so matching them is app-independent. The bound address is
// the real native entry we later call for the benign cases.
void JNICALL pairip_capture_nmb(jvmtiEnv* jvmti, JNIEnv* /*env*/, jthread /*thread*/,
                                jmethodID method, void* address, void** /*new_address_ptr*/) {
    if (address == reinterpret_cast<void*>(&pairip_gate)) return;  // our own rebind
    char* name = nullptr;
    char* sig = nullptr;
    if (jvmti->GetMethodName(method, &name, &sig, nullptr) != JVMTI_ERROR_NONE) return;
    const bool match = name && sig && std::strcmp(name, kExecuteVmName) == 0 &&
                       std::strcmp(sig, kExecuteVmSig) == 0;
    if (match) {
        g_pairip_real_executeVM.store(address, std::memory_order_release);
        if (std::getenv("MACAPK_PAIRIP_GATE_TRACE")) {
            winapk::write_stderr_line(std::string("[pairip-gate] captured real executeVM @") +
                                      [address] {
                                          char b[32];
                                          std::snprintf(b, sizeof b, "%p", address);
                                          return std::string(b);
                                      }() +
                                      " (NativeMethodBind)\n");
            std::fflush(stderr);
        }
    }
    if (name) jvmti->Deallocate(reinterpret_cast<unsigned char*>(name));
    if (sig) jvmti->Deallocate(reinterpret_cast<unsigned char*>(sig));
}

// Crash guard for the real executeVM. A pairip resolver / method-body call runs
// legitimate app code, but some of these calls end in the same self-check that
// false-detonates on Win.apk's process structure (an access violation deep in
// libpairipcore). On a device the check's return value is discarded, so catching
// the fault and returning null is exactly what the app sees. clang64 has no
// __try, so the guard is a vectored handler that restores a saved context,
// scoped to this thread while the VM runs. Installed LAST, so the translator's
// own syscall/page-fault handler answers its faults first.
thread_local CONTEXT g_gate_resume;
thread_local volatile bool g_gate_active = false;
thread_local volatile bool g_gate_faulted = false;
thread_local void* g_gate_fault_rip = nullptr;

// The faulting instruction has to be inside libpairipcore's own mapped image.
// executeVM calls back into Java through JNI, and HotSpot's JIT takes access
// violations on purpose there (implicit null checks, safepoint polls); those
// faults are HotSpot's to recover, and swallowing them would corrupt the VM.
// The self-check that false-detonates reads unmapped memory from libpairipcore's
// own x86_64 code, so its faulting rip lies in that image and no other.
bool fault_in_pairipcore(const void* rip) {
    winapk::GuestLinker* linker = winapk::GuestLinker::process();
    const winapk::ElfImage* img = linker ? linker->image_containing(rip) : nullptr;
    return img && img->soname() == "libpairipcore.so";
}

LONG CALLBACK pairip_gate_veh(EXCEPTION_POINTERS* ep) {
    if (!g_gate_active || ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    void* rip = reinterpret_cast<void*>(ep->ContextRecord->Rip);
    if (!fault_in_pairipcore(rip)) return EXCEPTION_CONTINUE_SEARCH;
    g_gate_active = false;
    g_gate_faulted = true;
    g_gate_fault_rip = rip;
    RtlRestoreContext(&g_gate_resume, nullptr);  // jump back to run_real_executeVM_guarded; does not return
    return EXCEPTION_CONTINUE_SEARCH;             // unreachable, keeps the compiler happy
}

void ensure_gate_veh() {
    static bool once = [] { AddVectoredExceptionHandler(0 /*last*/, pairip_gate_veh); return true; }();
    (void)once;
}

jobject run_real_executeVM_guarded(void* fn, JNIEnv* env, jclass cls, jbyteArray program,
                                   jobjectArray args, bool* faulted) {
    using Fn = jobject (*)(JNIEnv*, jclass, jbyteArray, jobjectArray);
    ensure_gate_veh();
    *faulted = false;
    g_gate_faulted = false;
    RtlCaptureContext(&g_gate_resume);        // resume point; the VEH returns execution here on a fault
    if (g_gate_faulted) {
        *faulted = true;
        // A recovered fault is always worth a line: on a device the self-check's
        // result is discarded, so this is invisible to the app, but it tells the
        // reader that pairip's integrity VM detonated and was absorbed here.
        char b[96];
        std::snprintf(b, sizeof b, "[pairip-gate] recovered access violation in libpairipcore @%p -> null\n",
                      g_gate_fault_rip);
        winapk::write_stderr_line(b);
        std::fflush(stderr);
        return nullptr;
    }
    g_gate_active = true;
    jobject r = reinterpret_cast<Fn>(fn)(env, cls, program, args);
    g_gate_active = false;
    return r;
}

// base64 (standard alphabet) decode, for the captured pool values.
std::string b64_decode(const char* s, size_t len) {
    static int8_t T[256];
    static bool init = [] {
        for (int i = 0; i < 256; ++i) T[i] = -1;
        const char* a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) T[(unsigned char)a[i]] = static_cast<int8_t>(i);
        return true;
    }();
    (void)init;
    std::string out;
    int val = 0, bits = -8;
    for (size_t i = 0; i < len; ++i) {
        int8_t c = T[(unsigned char)s[i]];
        if (c < 0) continue;  // skip '=', newlines
        val = (val << 6) + c;
        bits += 6;
        if (bits >= 0) { out.push_back(static_cast<char>((val >> bits) & 0xFF)); bits -= 8; }
    }
    return out;
}

// Replay the pairip string pool captured from a real x86_64 device (redroid) into the app's static
// String fields, at the exact startup moment the device's VM would. The genuine integrity VM verifies
// BEFORE it decrypts and false-detonates on Win.apk's process structure, so the pool is never written
// here; injecting the device-captured values is the faithful equivalent (issue #229). File format, one
// class per line: "F\x02<class>\x02<field>\x01<base64 utf8 value>[\x03<field>\x01<b64>...]".
// MACAPK_PAIRIP_INJECT_STRINGS=<path>. App-agnostic: the pool file is per-build data, the code is not.
void macapk_pairip_inject_pool(JNIEnv* env, const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { std::fprintf(stderr, "[pairip-inject] cannot open %s\n", path); std::fflush(stderr); return; }
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0) { std::fclose(f); return; }
    std::string buf(static_cast<size_t>(sz), '\0');
    size_t rd = std::fread(&buf[0], 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    buf.resize(rd);

    int nset = 0, nmiss = 0, ncls = 0;
    size_t pos = 0;
    while (pos < buf.size()) {
        size_t nl = buf.find('\n', pos);
        std::string line = buf.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? buf.size() : nl + 1;
        if (line.size() < 3 || line[0] != 'F' || line[1] != '\x02') continue;
        size_t p1 = line.find('\x02', 2);
        if (p1 == std::string::npos) continue;
        std::string cls = line.substr(2, p1 - 2);
        for (char& ch : cls) if (ch == '.') ch = '/';  // JNI internal name
        jclass jc = env->FindClass(cls.c_str());
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (!jc) { ++nmiss; continue; }
        ++ncls;
        size_t ep = p1 + 1;
        while (ep <= line.size()) {
            size_t e3 = line.find('\x03', ep);
            std::string entry = line.substr(ep, e3 == std::string::npos ? std::string::npos : e3 - ep);
            ep = (e3 == std::string::npos) ? line.size() + 1 : e3 + 1;
            size_t e1 = entry.find('\x01');
            if (e1 == std::string::npos) continue;
            std::string field = entry.substr(0, e1);
            std::string value = b64_decode(entry.data() + e1 + 1, entry.size() - e1 - 1);
            jfieldID fid = env->GetStaticFieldID(jc, field.c_str(), "Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            if (!fid) { ++nmiss; continue; }
            jstring js = env->NewStringUTF(value.c_str());
            if (env->ExceptionCheck()) { env->ExceptionClear(); if (js) env->DeleteLocalRef(js); ++nmiss; continue; }
            env->SetStaticObjectField(jc, fid, js);
            if (env->ExceptionCheck()) env->ExceptionClear(); else ++nset;
            env->DeleteLocalRef(js);
        }
        env->DeleteLocalRef(jc);
    }
    std::fprintf(stderr, "[pairip-inject] populated %d pooled String fields across %d classes (%d missed) from %s\n",
                 nset, ncls, nmiss, path);
    std::fflush(stderr);
}

jobject JNICALL pairip_gate(JNIEnv* env, jclass cls, jbyteArray program, jobjectArray args) {
    const jsize nargs = args ? env->GetArrayLength(args) : 0;
    const bool trace = std::getenv("MACAPK_PAIRIP_GATE_TRACE") != nullptr;
    // nargs==0: the integrity/startup program. On a real device this program
    // ALSO decrypts the app's string pool before its integrity check; it verifies
    // first and false-detonates on Win.apk's process structure (issue #229), so we
    // cannot run it. Inject the device-captured pool once (if provided), then skip
    // the program -- returning null is what VMRunner.invoke expects for a void
    // program, and it never reaches the raw syscall that cannot be emulated.
    if (nargs == 0) {
        static std::atomic<bool> injected{false};
        bool expected = false;
        if (injected.compare_exchange_strong(expected, true)) {
            if (const char* ip = std::getenv("MACAPK_PAIRIP_INJECT_STRINGS")) {
                macapk_pairip_inject_pool(env, ip);
            }
        }
        if (trace) {
            winapk::write_stderr_line("[pairip-gate] executeVM nargs=0 -> inject+bypass (integrity program)\n");
            std::fflush(stderr);
        }
        return nullptr;
    }
    // nargs>=1: a resolver or a real method body the app genuinely needs. Call
    // the captured real executeVM. Its bound address is the translator's own
    // host thunk for the guest native, so a plain host call runs it through
    // dynarmic exactly as VMRunner.invoke would.
    void* realfn = g_pairip_real_executeVM.load(std::memory_order_acquire);
    if (!realfn) {
        // Capture missed (executeVM never bound before the gate, or app not
        // pairip): nothing to delegate to. Return null rather than crash.
        if (trace) {
            winapk::write_stderr_line("[pairip-gate] executeVM nargs>=1 but no real fn captured -> null\n");
            std::fflush(stderr);
        }
        return nullptr;
    }
    if (trace) {
        char b[64];
        std::snprintf(b, sizeof b, "[pairip-gate] executeVM nargs=%d -> real fn (guarded)\n", (int)nargs);
        winapk::write_stderr_line(b);
        std::fflush(stderr);
    }
    bool faulted = false;
    jobject r = run_real_executeVM_guarded(realfn, env, cls, program, args, &faulted);
    if (faulted) {
        // The resolver reached the self-check that false-detonates on Win.apk's
        // process structure; a device discards its result, so null is faithful.
        if (trace) {
            char b[64];
            std::snprintf(b, sizeof b, "[pairip-gate] executeVM nargs=%d faulted -> null\n", (int)nargs);
            winapk::write_stderr_line(b);
            std::fflush(stderr);
        }
        return nullptr;
    }
    return r;
}

// Called from register_host_natives at JVM setup, before the app loads pairip.
// Installs the NativeMethodBind capture on its own jvmtiEnv. Idempotent.
std::atomic<bool> g_pairip_capture_armed{false};

}  // namespace

void arm_pairip_gate_capture(JNIEnv* env) {
    bool expected = false;
    if (!g_pairip_capture_armed.compare_exchange_strong(expected, true)) return;

    JavaVM* vm = nullptr;
    if (env->GetJavaVM(&vm) != JNI_OK || !vm) return;
    jvmtiEnv* jvmti = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&jvmti), JVMTI_VERSION_1_2) != JNI_OK || !jvmti) return;

    jvmtiCapabilities caps{};
    caps.can_generate_native_method_bind_events = 1;
    if (jvmti->AddCapabilities(&caps) != JVMTI_ERROR_NONE) return;

    jvmtiEventCallbacks cb{};
    cb.NativeMethodBind = &pairip_capture_nmb;
    if (jvmti->SetEventCallbacks(&cb, sizeof cb) != JVMTI_ERROR_NONE) return;
    jvmti->SetEventNotificationMode(JVMTI_ENABLE, JVMTI_EVENT_NATIVE_METHOD_BIND, nullptr);

    if (std::getenv("MACAPK_PAIRIP_GATE_TRACE")) {
        winapk::write_stderr_line("[pairip-gate] NativeMethodBind capture armed\n");
        std::fflush(stderr);
    }
}

namespace {

// Boot calls this after it force-inits VMRunner (so executeVM is already bound
// and captured). Rebind VMRunner.executeVM to our gate. Returns true so Boot
// logs the rebind as done and keeps the app's VMRunner class as is.
jboolean JNICALL Log_registerPairipGate(JNIEnv* env, jclass, jclass vmRunner) {
    if (!vmRunner) return JNI_FALSE;
    JNINativeMethod m{const_cast<char*>(kExecuteVmName), const_cast<char*>(kExecuteVmSig),
                      reinterpret_cast<void*>(&pairip_gate)};
    const jint rc = env->RegisterNatives(static_cast<jclass>(vmRunner), &m, 1);
    if (env->ExceptionCheck()) env->ExceptionClear();
    const bool ok = rc == 0;
    if (std::getenv("MACAPK_PAIRIP_GATE_TRACE")) {
        winapk::write_stderr_line(std::string("[pairip-gate] rebind executeVM -> gate: ") +
                                  (ok ? "OK" : "FAILED") + "\n");
        std::fflush(stderr);
    }
    return ok ? JNI_TRUE : JNI_FALSE;
}

const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE("com.macapk.loader.NativeLog", "print", "(ILjava/lang/String;Ljava/lang/String;)V",
                       Log_print),
    WINAPK_HOST_NATIVE("com.macapk.loader.NativeLog", "nativeBootTimeNanos", "()J", Log_bootTimeNanos),
    WINAPK_HOST_NATIVE("com.macapk.loader.NativeLog", "nativeBoostCurrentThreadQos", "()V",
                       Log_boostCurrentThreadQos),
    WINAPK_HOST_NATIVE("com.macapk.loader.NativeLog", "nativeInstallJniTrace", "()V", Log_installJniTrace),
    WINAPK_HOST_NATIVE("com.macapk.loader.NativeLog", "nativeRegisterPairipGate", "(Ljava/lang/Class;)Z",
                       Log_registerPairipGate),
};

}  // namespace

HostMethods native_log_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

}  // namespace winapk::host
