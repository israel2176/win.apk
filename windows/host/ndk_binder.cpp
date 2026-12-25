// ndk_binder.cpp -- see ndk_binder.h.
//
// On a device libbinder_ndk is a C face of libbinder, which Java's Binder and Parcel stand on too. Here the Binder
// and the Parcel are Java's, with their transport between processes, so the C face stands on them:
//
//   an AParcel is an android.os.Parcel. Its bytes are laid out as libbinder lays them out, so native code reads what
//   Java wrote and the other way round;
//   an AIBinder made here (AIBinder_new) is seen by Java and by other processes as a com.macapk.loader.NdkBinder,
//   made when the binder first leaves native code. That object holds a strong reference to the AIBinder until it is
//   collected; the AIBinder holds it weakly;
//   an AIBinder of any other IBinder is a proxy holding it, one per IBinder at a time (ABpBinder).
//
// The checks, their order and the statuses are AOSP 14's (frameworks/native/libs/binder/ndk).

#include "ndk_binder.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <jni.h>
#include <windows.h>

#include "host_natives.h"
#include "winapk/arm64_guest.h"
#include "winapk/guest_abi.h"
#include "winapk/guest_jni.h"

#define GUEST WINAPK_GUEST_ABI

namespace winapk::host {

namespace {

// android/binder_status.h
enum : int32_t {
    kOk = 0,
    kUnknownError = INT32_MIN,
    kNoMemory = -12,
    kInvalidOperation = -38,
    kBadValue = -22,
    kBadType = kUnknownError + 1,
    kNameNotFound = -2,
    kPermissionDenied = -1,
    kNoInit = -19,
    kAlreadyExists = -17,
    kDeadObject = -32,
    kFailedTransaction = kUnknownError + 2,
    kBadIndex = -75,
    kNotEnoughData = -61,
    kWouldBlock = -11,
    kTimedOut = -110,
    kUnknownTransaction = -74,
    kFdsNotAllowed = kUnknownError + 7,
    kUnexpectedNull = kUnknownError + 8,
};
enum : int32_t {
    kExNone = 0,
    kExSecurity = -1,
    kExUnsupportedOperation = -7,
    kExServiceSpecific = -8,
    kExParcelable = -9,
    kExHasNotedAppOps = -127,
    kExHasStrictMode = -128,
    kExTransactionFailed = -129,
};
constexpr uint32_t kLastCall = 0x00ffffff;
constexpr uint32_t kExtensionTransaction = ('_' << 24) | ('E' << 16) | ('X' << 8) | 'T';
constexpr uint32_t kFlagPrivateVendor = 0x10000000, kFlagOneway = 1, kFlagClearBuf = 0x20;

bool is_user_command(uint32_t code) { return code >= 1 && code <= kLastCall; }

int32_t prune_status(int32_t s) {
    switch (s) {
        case kOk: case kNoMemory: case kInvalidOperation: case kBadValue: case kBadType: case kNameNotFound:
        case kPermissionDenied: case kNoInit: case kAlreadyExists: case kDeadObject: case kFailedTransaction:
        case kBadIndex: case kNotEnoughData: case kWouldBlock: case kTimedOut: case kUnknownTransaction:
        case kFdsNotAllowed: case kUnexpectedNull:
            return s;
        default: return kUnknownError;
    }
}

int32_t prune_exception(int32_t e) { return e <= 0 && e >= kExParcelable ? e : kExTransactionFailed; }

// The calling thread's host JNIEnv; guest threads are attached on first use.
JNIEnv* env_here() {
    JNIEnv* guest = winapk::guest_env_for_current_thread();
    return guest ? winapk::host_env_of(guest) : nullptr;
}

// A function of the app's, as host code calls it.
template <class F>
F callable(F fn) {
    return fn ? reinterpret_cast<F>(winapk::arm64::host_callable(reinterpret_cast<void*>(fn))) : nullptr;
}

struct Java {
    jclass ndk = nullptr, string = nullptr;
    jmethodID make, native_of, is_remote, transact, descriptor_of, dump, link, unlink, write_fd, read_fd;
    jmethodID obtain, recycle, position, set_position, data_size, set_data_size, avail, write_int, read_int,
        write_long, read_long, write_string, read_string, write_token, enforce, write_binder, read_binder, append,
        marshall, unmarshall, objects;
    jmethodID write_array[6], create_array[6];  // int, long, float, double, char, byte
    jmethodID calling_uid, calling_pid, ping, alive, identity_hash;
    jclass parcel, binder, system;
    bool ok = false;
};

bool clear(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

const Java& java(JNIEnv* env) {
    static const Java j = [env] {
        Java n;
        const auto cls = [env](const char* name) {
            jclass c = env->FindClass(name);
            if (!c) return static_cast<jclass>(nullptr);
            auto g = static_cast<jclass>(env->NewGlobalRef(c));
            env->DeleteLocalRef(c);
            return g;
        };
        n.ndk = cls("com/macapk/loader/NdkBinder");
        n.string = cls("java/lang/String");
        n.parcel = cls("android/os/Parcel");
        n.binder = cls("android/os/Binder");
        n.system = cls("java/lang/System");
        jclass ibinder = cls("android/os/IBinder");
        if (!n.ndk || !n.string || !n.parcel || !n.binder || !n.system || !ibinder) {
            clear(env);
            return n;
        }
#define BINDER_ "Landroid/os/IBinder;"
#define PARCEL_ "Landroid/os/Parcel;"
        const auto s = [&](jclass c, const char* m, const char* sig) { return env->GetStaticMethodID(c, m, sig); };
        const auto v = [&](const char* m, const char* sig) { return env->GetMethodID(n.parcel, m, sig); };
        n.make = s(n.ndk, "make", "(JLjava/lang/String;)Lcom/macapk/loader/NdkBinder;");
        n.native_of = s(n.ndk, "nativeOf", "(" BINDER_ ")J");
        n.is_remote = s(n.ndk, "isRemote", "(" BINDER_ ")Z");
        n.transact = s(n.ndk, "transact", "(" BINDER_ "I" PARCEL_ PARCEL_ "I)I");
        n.descriptor_of = s(n.ndk, "descriptorOf", "(" BINDER_ ")Ljava/lang/String;");
        n.dump = s(n.ndk, "dump", "(" BINDER_ "I[Ljava/lang/String;)I");
        n.link = s(n.ndk, "linkToDeath", "(" BINDER_ "J)Ljava/lang/Object;");
        n.unlink = s(n.ndk, "unlinkToDeath", "(" BINDER_ "Ljava/lang/Object;)I");
        n.write_fd = s(n.ndk, "writeFd", "(" PARCEL_ "I)I");
        n.read_fd = s(n.ndk, "readFd", "(" PARCEL_ ")I");
        n.obtain = s(n.parcel, "obtain", "()" PARCEL_);
        n.recycle = v("recycle", "()V");
        n.position = v("dataPosition", "()I");
        n.set_position = v("setDataPosition", "(I)V");
        n.data_size = v("dataSize", "()I");
        n.set_data_size = v("setDataSize", "(I)V");
        n.avail = v("dataAvail", "()I");
        n.write_int = v("writeInt", "(I)V");
        n.read_int = v("readInt", "()I");
        n.write_long = v("writeLong", "(J)V");
        n.read_long = v("readLong", "()J");
        n.write_string = v("writeString", "(Ljava/lang/String;)V");
        n.read_string = v("readString", "()Ljava/lang/String;");
        n.write_token = v("writeInterfaceToken", "(Ljava/lang/String;)V");
        n.enforce = v("enforceInterface", "(Ljava/lang/String;)V");
        n.write_binder = v("writeStrongBinder", "(" BINDER_ ")V");
        n.read_binder = v("readStrongBinder", "()" BINDER_);
        n.append = v("appendFrom", "(" PARCEL_ "II)V");
        n.marshall = v("marshall", "()[B");
        n.unmarshall = v("unmarshall", "([BII)V");
        n.objects = v("macapkTransportObjects", "()[Ljava/lang/Object;");
#undef BINDER_
#undef PARCEL_
        const char* const names[] = {"Int", "Long", "Float", "Double", "Char", "Byte"};
        const char* const types[] = {"[I", "[J", "[F", "[D", "[C", "[B"};
        for (int i = 0; i < 6; ++i) {
            n.write_array[i] = v((std::string("write") + names[i] + "Array").c_str(),
                                 (std::string("(") + types[i] + ")V").c_str());
            n.create_array[i] = v((std::string("create") + names[i] + "Array").c_str(),
                                  (std::string("()") + types[i]).c_str());
        }
        n.calling_uid = s(n.binder, "getCallingUid", "()I");
        n.calling_pid = s(n.binder, "getCallingPid", "()I");
        n.ping = env->GetMethodID(ibinder, "pingBinder", "()Z");
        n.alive = env->GetMethodID(ibinder, "isBinderAlive", "()Z");
        n.identity_hash = s(n.system, "identityHashCode", "(Ljava/lang/Object;)I");
        n.ok = !clear(env);
        if (!n.ok) std::fprintf(stderr, "[win.apk] libbinder_ndk: the framework's Binder is not the one expected\n");
        return n;
    }();
    return j;
}

// A local reference released at the end of its scope.
struct Local {
    JNIEnv* env;
    jobject o;
    Local(JNIEnv* e, jobject ref) : env(e), o(ref) {}
    ~Local() { if (o) env->DeleteLocalRef(o); }
    Local(const Local&) = delete;
    Local& operator=(const Local&) = delete;
};

// UTF-8 as libutils converts it, and back; Java's strings by their UTF-16.
jstring to_java(JNIEnv* env, const char* s, size_t n) {
    std::u16string w;
    if (n) {
        w.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(n), nullptr, 0)));
        MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(n), reinterpret_cast<wchar_t*>(w.data()),
                            static_cast<int>(w.size()));
    }
    return env->NewString(reinterpret_cast<const jchar*>(w.data()), static_cast<jsize>(w.size()));
}
jstring to_java(JNIEnv* env, const std::string& s) { return to_java(env, s.data(), s.size()); }

std::string to_utf8(JNIEnv* env, jstring s) {
    if (!s) return {};
    std::u16string w(static_cast<size_t>(env->GetStringLength(s)), u'\0');
    env->GetStringRegion(s, 0, static_cast<jsize>(w.size()), reinterpret_cast<jchar*>(w.data()));
    if (w.empty()) return {};
    const auto* chars = reinterpret_cast<const wchar_t*>(w.data());
    std::string out(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, chars, static_cast<int>(w.size()), nullptr, 0,
                                                            nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, chars, static_cast<int>(w.size()), out.data(), static_cast<int>(out.size()),
                        nullptr, nullptr);
    return out;
}

jobjectArray to_java(JNIEnv* env, const char** args, uint32_t n) {
    jobjectArray a = env->NewObjectArray(static_cast<jsize>(n), java(env).string, nullptr);
    for (uint32_t i = 0; a && i < n; ++i) {
        Local s(env, to_java(env, args[i], std::strlen(args[i])));
        env->SetObjectArrayElement(a, static_cast<jsize>(i), s.o);
    }
    return a;
}

struct AIBinder;
struct AParcel;
using OnCreate = void*(GUEST*)(void*);
using OnDestroy = void(GUEST*)(void*);
using OnTransact = int32_t(GUEST*)(AIBinder*, uint32_t, const AParcel*, AParcel*);
using OnDump = int32_t(GUEST*)(AIBinder*, int, const char**, uint32_t);

struct AIBinder_Class {
    std::string descriptor;
    OnCreate on_create;
    OnDestroy on_destroy;
    OnTransact on_transact;
    OnDump on_dump = nullptr;
    bool write_header = true;
};

struct AIBinder {
    std::atomic<int32_t> strong{1};
    std::atomic<int32_t> weak{1};  // the strong references hold one together
    std::mutex mutex;              // clazz of a proxy, java of a local binder, extension
    const AIBinder_Class* clazz = nullptr;
    const bool local;
    void* user = nullptr;
    // A local binder: its NdkBinder, a weak global reference. A proxy: its IBinder, a global reference.
    jobject java = nullptr;
    int32_t hash = 0;  // a proxy's place in g_proxies
    AIBinder* extension = nullptr;

    explicit AIBinder(bool is_local) : local(is_local) {}
};

std::mutex g_proxies_lock;
std::unordered_multimap<int32_t, AIBinder*> g_proxies;  // by System.identityHashCode of their IBinder

void inc_strong(AIBinder* b) {
    if (b) b->strong.fetch_add(1);
}
bool promote(AIBinder* b) {
    int32_t n = b->strong.load();
    while (n > 0) {
        if (b->strong.compare_exchange_weak(n, n + 1)) return true;
    }
    return false;
}
void dec_weak(AIBinder* b) {
    if (b->weak.fetch_sub(1) == 1) delete b;
}
void dec_strong(AIBinder* b) {
    if (!b || b->strong.fetch_sub(1) != 1) return;
    JNIEnv* env = env_here();
    if (b->local) {
        b->clazz->on_destroy(b->user);
        if (env && b->java) env->DeleteWeakGlobalRef(static_cast<jweak>(b->java));
        if (b->extension) dec_strong(b->extension);
    } else {
        {
            std::lock_guard<std::mutex> lock(g_proxies_lock);
            auto [at, end] = g_proxies.equal_range(b->hash);
            for (; at != end; ++at) {
                if (at->second == b) {
                    g_proxies.erase(at);
                    break;
                }
            }
        }
        if (env) env->DeleteGlobalRef(b->java);
    }
    dec_weak(b);
}

// The IBinder of a binder, a local reference.
jobject java_of(JNIEnv* env, AIBinder* b) {
    if (!b) return nullptr;
    if (!b->local) return env->NewLocalRef(b->java);
    std::lock_guard<std::mutex> lock(b->mutex);
    if (b->java) {
        if (jobject live = env->NewLocalRef(b->java)) return live;
        env->DeleteWeakGlobalRef(static_cast<jweak>(b->java));
        b->java = nullptr;
    }
    const Java& j = java(env);
    Local descriptor(env, to_java(env, b->clazz->descriptor));
    inc_strong(b);  // the object's, let go in nativeRelease
    jobject o = env->CallStaticObjectMethod(j.ndk, j.make, reinterpret_cast<jlong>(b), descriptor.o);
    if (clear(env) || !o) {
        b->strong.fetch_sub(1);
        return nullptr;
    }
    b->java = env->NewWeakGlobalRef(o);
    return o;
}

// The binder of an IBinder, with a strong reference for the caller.
AIBinder* native_of(JNIEnv* env, jobject o) {
    if (!o) return nullptr;
    const Java& j = java(env);
    if (const jlong own = env->CallStaticLongMethod(j.ndk, j.native_of, o)) {
        auto* b = reinterpret_cast<AIBinder*>(own);
        inc_strong(b);  // the object holds one, and the caller holds the object
        return b;
    }
    const int32_t hash = env->CallStaticIntMethod(j.system, j.identity_hash, o);
    std::lock_guard<std::mutex> lock(g_proxies_lock);
    auto [at, end] = g_proxies.equal_range(hash);
    for (; at != end; ++at) {
        if (env->IsSameObject(at->second->java, o) && promote(at->second)) return at->second;
    }
    auto* b = new AIBinder(false);
    b->java = env->NewGlobalRef(o);
    b->hash = hash;
    g_proxies.emplace(hash, b);
    return b;
}

struct AParcel {
    AIBinder* binder;  // what the parcel is for: only compared
    jobject parcel;    // android.os.Parcel
    bool owned;        // a global reference of ours
};

AParcel* new_parcel(JNIEnv* env, AIBinder* binder) {
    const Java& j = java(env);
    if (!j.ok) return nullptr;
    Local p(env, env->CallStaticObjectMethod(j.parcel, j.obtain));
    if (clear(env) || !p.o) return nullptr;
    return new AParcel{binder, env->NewGlobalRef(p.o), true};
}

int32_t avail(JNIEnv* env, const AParcel* p) { return env->CallIntMethod(p->parcel, java(env).avail); }
int32_t position(JNIEnv* env, const AParcel* p) { return env->CallIntMethod(p->parcel, java(env).position); }
void seek(JNIEnv* env, const AParcel* p, int32_t at) { env->CallVoidMethod(p->parcel, java(env).set_position, at); }

int32_t write_int(JNIEnv* env, AParcel* p, int32_t v) {
    env->CallVoidMethod(p->parcel, java(env).write_int, v);
    return clear(env) ? kNoMemory : kOk;
}
int32_t read_int(JNIEnv* env, const AParcel* p, int32_t* v) {
    if (avail(env, p) < 4) return kNotEnoughData;
    *v = env->CallIntMethod(p->parcel, java(env).read_int);
    return kOk;
}
int32_t write_long(JNIEnv* env, AParcel* p, int64_t v) {
    env->CallVoidMethod(p->parcel, java(env).write_long, static_cast<jlong>(v));
    return clear(env) ? kNoMemory : kOk;
}
int32_t read_long(JNIEnv* env, const AParcel* p, int64_t* v) {
    if (avail(env, p) < 8) return kNotEnoughData;
    *v = env->CallLongMethod(p->parcel, java(env).read_long);
    return kOk;
}

// ---- AIBinder ----------------------------------------------------------------------------------

GUEST AIBinder_Class* AIBinder_Class_define(const char* descriptor, OnCreate on_create, OnDestroy on_destroy,
                                            OnTransact on_transact) {
    if (!descriptor || !on_create || !on_destroy || !on_transact) return nullptr;
    return new AIBinder_Class{descriptor, callable(on_create), callable(on_destroy), callable(on_transact)};
}
GUEST void AIBinder_Class_setOnDump(AIBinder_Class* c, OnDump on_dump) { c->on_dump = callable(on_dump); }
GUEST void AIBinder_Class_disableInterfaceTokenHeader(AIBinder_Class* c) { c->write_header = false; }
GUEST const char* AIBinder_Class_getDescriptor(const AIBinder_Class* c) { return c->descriptor.c_str(); }

GUEST AIBinder* AIBinder_new(const AIBinder_Class* clazz, void* args) {
    if (!clazz) return nullptr;
    void* user = clazz->on_create(args);
    auto* b = new AIBinder(true);
    b->clazz = clazz;
    b->user = user;
    return b;
}

GUEST bool AIBinder_isRemote(const AIBinder* b) {
    JNIEnv* env = b && !b->local ? env_here() : nullptr;
    return env && env->CallStaticBooleanMethod(java(env).ndk, java(env).is_remote, b->java);
}
GUEST bool AIBinder_isAlive(const AIBinder* b) {
    if (!b) return false;
    if (b->local) return true;
    JNIEnv* env = env_here();
    const bool alive = env && env->CallBooleanMethod(b->java, java(env).alive);
    return env && !clear(env) && alive;
}
GUEST int32_t AIBinder_ping(AIBinder* b) {
    if (!b) return kUnexpectedNull;
    if (b->local) return kOk;
    JNIEnv* env = env_here();
    if (!env) return kNoInit;
    const bool there = env->CallBooleanMethod(b->java, java(env).ping);
    return !clear(env) && there ? kOk : kDeadObject;
}
GUEST int32_t AIBinder_dump(AIBinder* b, int fd, const char** args, uint32_t n) {
    if (!b) return kUnexpectedNull;
    if (b->local) return b->clazz->on_dump ? prune_status(b->clazz->on_dump(b, fd, args, n)) : kOk;
    JNIEnv* env = env_here();
    if (!env) return kNoInit;
    Local a(env, to_java(env, args, n));
    const int32_t rc = env->CallStaticIntMethod(java(env).ndk, java(env).dump, b->java, fd, a.o);
    return clear(env) ? kUnknownError : prune_status(rc);
}

GUEST void AIBinder_incStrong(AIBinder* b) { inc_strong(b); }
GUEST void AIBinder_decStrong(AIBinder* b) { dec_strong(b); }
GUEST int32_t AIBinder_debugGetRefCount(AIBinder* b) { return b ? b->strong.load() : -1; }

GUEST bool AIBinder_associateClass(AIBinder* b, const AIBinder_Class* clazz) {
    if (!b || !clazz) return false;
    if (b->local) return b->clazz == clazz;
    {
        std::lock_guard<std::mutex> lock(b->mutex);
        if (b->clazz == clazz) return true;
    }
    JNIEnv* env = env_here();
    if (!env) return false;
    Local d(env, env->CallStaticObjectMethod(java(env).ndk, java(env).descriptor_of, b->java));
    if (clear(env)) return false;
    const std::string descriptor = to_utf8(env, static_cast<jstring>(d.o));
    if (descriptor != clazz->descriptor) {
        std::fprintf(stderr, "[win.apk] libbinder_ndk: a binder expected to be '%s' is '%s'\n",
                     clazz->descriptor.c_str(), descriptor.c_str());
        return false;
    }
    std::lock_guard<std::mutex> lock(b->mutex);
    if (!b->clazz) b->clazz = clazz;  // the first class given is the one kept
    return true;
}
GUEST const AIBinder_Class* AIBinder_getClass(AIBinder* b) {
    if (!b) return nullptr;
    std::lock_guard<std::mutex> lock(b->mutex);
    return b->clazz;
}
GUEST void* AIBinder_getUserData(AIBinder* b) { return b && b->local ? b->user : nullptr; }

GUEST uint32_t AIBinder_getCallingUid() {
    JNIEnv* env = env_here();
    return env ? static_cast<uint32_t>(env->CallStaticIntMethod(java(env).binder, java(env).calling_uid)) : 0;
}
GUEST int32_t AIBinder_getCallingPid() {
    JNIEnv* env = env_here();
    return env ? env->CallStaticIntMethod(java(env).binder, java(env).calling_pid) : 0;
}
// Serving another process' call: this thread's caller is not this process.
GUEST bool AIBinder_isHandlingTransaction() {
    return static_cast<uint32_t>(AIBinder_getCallingPid()) != GetCurrentProcessId();
}

struct AIBinder_Weak {
    AIBinder* binder;
};
GUEST AIBinder_Weak* AIBinder_Weak_new(AIBinder* b) {
    if (!b) return nullptr;
    b->weak.fetch_add(1);
    return new AIBinder_Weak{b};
}
GUEST void AIBinder_Weak_delete(AIBinder_Weak* w) {
    if (!w) return;
    dec_weak(w->binder);
    delete w;
}
GUEST AIBinder* AIBinder_Weak_promote(AIBinder_Weak* w) { return w && promote(w->binder) ? w->binder : nullptr; }
GUEST AIBinder_Weak* AIBinder_Weak_clone(const AIBinder_Weak* w) { return w ? AIBinder_Weak_new(w->binder) : nullptr; }
GUEST bool AIBinder_Weak_lt(const AIBinder_Weak* a, const AIBinder_Weak* b) {
    if (!a || !b) return a < b;
    return a->binder < b->binder;
}
GUEST bool AIBinder_lt(const AIBinder* a, const AIBinder* b) { return a < b; }

// BBinder::transact of a binder made here.
int32_t transact_local(JNIEnv* env, AIBinder* b, uint32_t code, const AParcel* data, AParcel* reply) {
    if (code == kExtensionTransaction) {
        AIBinder* ext;
        {
            std::lock_guard<std::mutex> lock(b->mutex);
            ext = b->extension;
        }
        Local o(env, java_of(env, ext));
        env->CallVoidMethod(reply->parcel, java(env).write_binder, o.o);
        return clear(env) ? kUnknownError : kOk;
    }
    if (!is_user_command(code)) return kUnknownTransaction;
    if (b->clazz->write_header) {
        Local token(env, to_java(env, b->clazz->descriptor));
        env->CallVoidMethod(data->parcel, java(env).enforce, token.o);
        if (clear(env)) return kBadType;
    }
    return prune_status(b->clazz->on_transact(b, code, data, reply));
}

GUEST int32_t AIBinder_prepareTransaction(AIBinder* b, AParcel** in) {
    if (!b || !in) return kUnexpectedNull;
    const AIBinder_Class* clazz = AIBinder_getClass(b);
    if (!clazz) return kInvalidOperation;
    JNIEnv* env = env_here();
    *in = env ? new_parcel(env, b) : nullptr;
    if (!*in) return kNoInit;
    if (clazz->write_header) {
        Local token(env, to_java(env, clazz->descriptor));
        env->CallVoidMethod((*in)->parcel, java(env).write_token, token.o);
        clear(env);
    }
    return kOk;
}

GUEST void AParcel_delete(AParcel* p) {
    if (!p) return;
    JNIEnv* env = p->owned ? env_here() : nullptr;
    if (env) env->DeleteGlobalRef(p->parcel);
    delete p;
}

GUEST int32_t AIBinder_transact(AIBinder* b, uint32_t code, AParcel** in, AParcel** out, uint32_t flags) {
    if (!in) return kUnexpectedNull;
    struct Destroy {
        AParcel** in;
        ~Destroy() {
            AParcel_delete(*in);
            *in = nullptr;
        }
    } destroy{in};
    if (!is_user_command(code)) return kUnknownTransaction;
    if (flags & ~(kFlagPrivateVendor | kFlagOneway | kFlagClearBuf)) return kBadValue;
    if (!b || !*in || !out) return kUnexpectedNull;
    if ((*in)->binder != b) return kBadValue;
    JNIEnv* env = env_here();
    *out = env ? new_parcel(env, b) : nullptr;
    if (!*out) return kNoInit;
    int32_t rc;
    if (b->local) {
        seek(env, *in, 0);
        rc = transact_local(env, b, code, *in, *out);
        seek(env, *out, 0);
    } else {
        rc = env->CallStaticIntMethod(java(env).ndk, java(env).transact, b->java, static_cast<jint>(code),
                                      (*in)->parcel, (*out)->parcel, static_cast<jint>(flags));
        rc = clear(env) ? kFailedTransaction : prune_status(rc);
    }
    if (rc != kOk) {
        AParcel_delete(*out);
        *out = nullptr;
    }
    return rc;
}

GUEST int32_t AIBinder_getExtension(AIBinder* b, AIBinder** out) {
    if (out) *out = nullptr;
    if (!b || !out) return kUnexpectedNull;
    if (b->local) {
        std::lock_guard<std::mutex> lock(b->mutex);
        inc_strong(b->extension);
        *out = b->extension;
        return kOk;
    }
    JNIEnv* env = env_here();
    if (!env) return kNoInit;
    if (!AIBinder_isRemote(b)) return kOk;  // a Java binder of this process has none
    std::unique_ptr<AParcel, void (*)(AParcel*)> data(new_parcel(env, b), [](AParcel* p) { AParcel_delete(p); });
    std::unique_ptr<AParcel, void (*)(AParcel*)> reply(new_parcel(env, b), [](AParcel* p) { AParcel_delete(p); });
    if (!data || !reply) return kNoInit;
    const int32_t rc = env->CallStaticIntMethod(java(env).ndk, java(env).transact, b->java,
                                                static_cast<jint>(kExtensionTransaction), data->parcel, reply->parcel,
                                                0);
    if (clear(env) || rc != kOk) return prune_status(rc);
    Local ext(env, env->CallObjectMethod(reply->parcel, java(env).read_binder));
    if (clear(env)) return kBadType;
    *out = native_of(env, ext.o);
    return kOk;
}
GUEST int32_t AIBinder_setExtension(AIBinder* b, AIBinder* ext) {
    if (!b || !ext) return kUnexpectedNull;
    if (!b->local) return kInvalidOperation;
    inc_strong(ext);
    AIBinder* old;
    {
        std::lock_guard<std::mutex> lock(b->mutex);
        old = b->extension;
        b->extension = ext;
    }
    dec_strong(old);
    return kOk;
}

GUEST AIBinder* AIBinder_fromJavaBinder(JNIEnv* env, jobject o) {
    return o && java(host_env_of(env)).ok ? native_of(host_env_of(env), o) : nullptr;
}
GUEST jobject AIBinder_toJavaBinder(JNIEnv* env, AIBinder* b) {
    return b && java(host_env_of(env)).ok ? java_of(host_env_of(env), b) : nullptr;
}

// ---- death recipients --------------------------------------------------------------------------

using OnDied = void(GUEST*)(void*);

struct AIBinder_DeathRecipient {
    OnDied on_died;
    OnDied on_unlinked = nullptr;
};

struct Link {
    const AIBinder_DeathRecipient* recipient;  // whose it is: only compared
    AIBinder* binder;                          // only compared
    void* cookie;
    OnDied on_died, on_unlinked;
    jobject death = nullptr;  // the Java recipient, a global reference
    jobject target = nullptr;  // the IBinder, a weak global reference
    bool dying = false;
};

std::mutex g_links_lock;
std::map<int64_t, Link> g_links;  // by the number the Java recipient has
int64_t g_next_link = 1;

// A link that is no longer one: what it held is let go and the app told.
void unlinked(JNIEnv* env, const Link& l) {
    if (l.death) env->DeleteGlobalRef(l.death);
    if (l.target) env->DeleteWeakGlobalRef(static_cast<jweak>(l.target));
    if (l.on_unlinked) l.on_unlinked(l.cookie);
}

int32_t unlink(JNIEnv* env, const Link& l) {
    int32_t rc = kDeadObject;
    if (Local target(env, env->NewLocalRef(l.target)); target.o && !l.dying) {
        rc = env->CallStaticIntMethod(java(env).ndk, java(env).unlink, target.o, l.death);
        if (clear(env)) rc = kUnknownError;
    }
    unlinked(env, l);
    return prune_status(rc);
}

GUEST AIBinder_DeathRecipient* AIBinder_DeathRecipient_new(OnDied on_died) {
    return on_died ? new AIBinder_DeathRecipient{callable(on_died)} : nullptr;
}
GUEST void AIBinder_DeathRecipient_setOnUnlinked(AIBinder_DeathRecipient* r, OnDied on_unlinked) {
    if (r) r->on_unlinked = callable(on_unlinked);
}
GUEST void AIBinder_DeathRecipient_delete(AIBinder_DeathRecipient* r) {
    if (!r) return;
    std::vector<Link> gone;
    {
        std::lock_guard<std::mutex> lock(g_links_lock);
        for (auto it = g_links.begin(); it != g_links.end();) {
            if (it->second.recipient == r) {
                gone.push_back(it->second);
                it = g_links.erase(it);
            } else {
                ++it;
            }
        }
    }
    JNIEnv* env = gone.empty() ? nullptr : env_here();
    for (const Link& l : gone) {
        if (env) unlink(env, l);
    }
    delete r;
}

GUEST int32_t AIBinder_linkToDeath(AIBinder* b, AIBinder_DeathRecipient* r, void* cookie) {
    if (!b || !r) return kUnexpectedNull;
    JNIEnv* env = env_here();
    if (!env) return kNoInit;
    Link l{r, b, cookie, r->on_died, r->on_unlinked};
    if (!AIBinder_isRemote(b)) {  // BBinder: this process owns it
        unlinked(env, l);
        return kInvalidOperation;
    }
    int64_t id;
    {
        std::lock_guard<std::mutex> lock(g_links_lock);
        id = g_next_link++;
    }
    Local death(env, env->CallStaticObjectMethod(java(env).ndk, java(env).link, b->java, static_cast<jlong>(id)));
    if (clear(env) || !death.o) {
        unlinked(env, l);
        return kDeadObject;
    }
    l.death = env->NewGlobalRef(death.o);
    l.target = env->NewWeakGlobalRef(b->java);
    std::lock_guard<std::mutex> lock(g_links_lock);
    g_links.emplace(id, l);
    return kOk;
}

GUEST int32_t AIBinder_unlinkToDeath(AIBinder* b, AIBinder_DeathRecipient* r, void* cookie) {
    if (!b || !r) return kUnexpectedNull;
    Link l{};
    {
        std::lock_guard<std::mutex> lock(g_links_lock);
        auto it = g_links.rbegin();
        while (it != g_links.rend() &&
               !(it->second.recipient == r && it->second.binder == b && it->second.cookie == cookie)) {
            ++it;
        }
        if (it == g_links.rend()) return kNameNotFound;
        l = it->second;
        g_links.erase(std::prev(it.base()));
    }
    JNIEnv* env = env_here();
    return env ? unlink(env, l) : kNoInit;
}

// ---- AStatus -----------------------------------------------------------------------------------

struct AStatus {
    int32_t exception = kExNone;
    int32_t error = 0;  // the service's own code, or the transaction's status
    std::string message;
};
AStatus g_ok_status;

GUEST AStatus* AStatus_newOk() { return &g_ok_status; }
GUEST AStatus* AStatus_fromExceptionCodeWithMessage(int32_t exception, const char* message) {
    const int32_t e = prune_exception(exception);
    return new AStatus{e, e == kExTransactionFailed ? kFailedTransaction : 0, message ? message : ""};
}
GUEST AStatus* AStatus_fromExceptionCode(int32_t exception) {
    return AStatus_fromExceptionCodeWithMessage(exception, nullptr);
}
GUEST AStatus* AStatus_fromServiceSpecificErrorWithMessage(int32_t error, const char* message) {
    return new AStatus{kExServiceSpecific, error, message ? message : ""};
}
GUEST AStatus* AStatus_fromServiceSpecificError(int32_t error) {
    return AStatus_fromServiceSpecificErrorWithMessage(error, nullptr);
}
AStatus from_status(int32_t status) {
    const int32_t s = prune_status(status);
    return {s == kOk ? kExNone : kExTransactionFailed, s, ""};
}
GUEST AStatus* AStatus_fromStatus(int32_t status) { return new AStatus(from_status(status)); }
GUEST bool AStatus_isOk(const AStatus* s) { return s->exception == kExNone; }
GUEST int32_t AStatus_getExceptionCode(const AStatus* s) { return prune_exception(s->exception); }
GUEST int32_t AStatus_getServiceSpecificError(const AStatus* s) {
    return s->exception == kExServiceSpecific ? s->error : 0;
}
GUEST int32_t AStatus_getStatus(const AStatus* s) { return s->exception == kExTransactionFailed ? s->error : kOk; }
GUEST const char* AStatus_getMessage(const AStatus* s) { return s->message.c_str(); }
GUEST const char* AStatus_getDescription(const AStatus* s) {
    static const char* const kNames[] = {"NONE", "SECURITY", "BAD_PARCELABLE", "ILLEGAL_ARGUMENT", "NULL_POINTER",
                                         "ILLEGAL_STATE", "NETWORK_MAIN_THREAD", "UNSUPPORTED_OPERATION",
                                         "SERVICE_SPECIFIC", "PARCELABLE"};
    std::string d = "No error";
    if (s->exception != kExNone) {
        const bool failed = s->exception == kExTransactionFailed;
        d = "Status(" + std::to_string(s->exception) + ", EX_" +
            (failed ? "TRANSACTION_FAILED" : kNames[-prune_exception(s->exception) % 10]) + "): '";
        if (failed || s->exception == kExServiceSpecific) d += std::to_string(s->error) + ": ";
        d += s->message + "'";
    }
    char* c = new char[d.size() + 1];
    std::memcpy(c, d.c_str(), d.size() + 1);
    return c;
}
GUEST void AStatus_deleteDescription(const char* d) { delete[] d; }
GUEST void AStatus_delete(AStatus* s) {
    if (s != &g_ok_status) delete s;
}

// ---- AParcel -----------------------------------------------------------------------------------

GUEST AParcel* AParcel_create() {
    JNIEnv* env = env_here();
    return env ? new_parcel(env, nullptr) : nullptr;
}
GUEST AParcel* AParcel_fromJavaParcel(JNIEnv* env, jobject parcel) {
    JNIEnv* host = host_env_of(env);
    return parcel && java(host).ok ? new AParcel{nullptr, host->NewGlobalRef(parcel), true} : nullptr;
}
GUEST int32_t AParcel_setDataPosition(const AParcel* p, int32_t at) {
    if (at < 0) return kBadValue;
    seek(env_here(), p, at);
    return kOk;
}
GUEST int32_t AParcel_getDataPosition(const AParcel* p) { return position(env_here(), p); }
GUEST int32_t AParcel_getDataSize(const AParcel* p) {
    JNIEnv* env = env_here();
    return env->CallIntMethod(p->parcel, java(env).data_size);
}
GUEST int32_t AParcel_reset(AParcel* p) {
    JNIEnv* env = env_here();
    env->CallVoidMethod(p->parcel, java(env).recycle);
    clear(env);
    return kOk;
}
GUEST int32_t AParcel_appendFrom(const AParcel* from, AParcel* to, int32_t start, int32_t size) {
    JNIEnv* env = env_here();
    if (size == 0) return kOk;
    const int32_t whole = AParcel_getDataSize(from);
    if (start < 0 || size < 0 || start > whole || size > whole - start) return kBadValue;
    env->CallVoidMethod(to->parcel, java(env).append, from->parcel, start, size);
    return clear(env) ? kNoMemory : kOk;
}
GUEST int32_t AParcel_marshal(const AParcel* p, uint8_t* buffer, size_t start, size_t len) {
    JNIEnv* env = env_here();
    Local objects(env, env->CallObjectMethod(p->parcel, java(env).objects));
    if (clear(env) || (objects.o && env->GetArrayLength(static_cast<jarray>(objects.o)) > 0)) return kInvalidOperation;
    Local bytes(env, env->CallObjectMethod(p->parcel, java(env).marshall));
    if (clear(env) || !bytes.o) return kNoMemory;
    auto array = static_cast<jbyteArray>(bytes.o);
    const auto size = static_cast<size_t>(env->GetArrayLength(array));
    if (len > size || start > size - len) return kBadValue;
    env->GetByteArrayRegion(array, static_cast<jsize>(start), static_cast<jsize>(len),
                            reinterpret_cast<jbyte*>(buffer));
    return kOk;
}
GUEST int32_t AParcel_unmarshal(AParcel* p, const uint8_t* buffer, size_t len) {
    if (len > INT32_MAX) return kBadValue;
    JNIEnv* env = env_here();
    Local bytes(env, env->NewByteArray(static_cast<jsize>(len)));
    if (clear(env) || !bytes.o) return kNoMemory;
    auto array = static_cast<jbyteArray>(bytes.o);
    env->SetByteArrayRegion(array, 0, static_cast<jsize>(len), reinterpret_cast<const jbyte*>(buffer));
    env->CallVoidMethod(p->parcel, java(env).unmarshall, array, 0, static_cast<jint>(len));
    return clear(env) ? kNoMemory : kOk;
}

// The plain values: 32 or 64 bits each, a bool, a char and a byte too.
GUEST int32_t AParcel_writeInt32(AParcel* p, int32_t v) { return write_int(env_here(), p, v); }
GUEST int32_t AParcel_writeUint32(AParcel* p, uint32_t v) { return write_int(env_here(), p, static_cast<int32_t>(v)); }
GUEST int32_t AParcel_writeInt64(AParcel* p, int64_t v) { return write_long(env_here(), p, v); }
GUEST int32_t AParcel_writeUint64(AParcel* p, uint64_t v) { return write_long(env_here(), p, static_cast<int64_t>(v)); }
GUEST int32_t AParcel_writeFloat(AParcel* p, float v) {
    int32_t bits;
    std::memcpy(&bits, &v, 4);
    return write_int(env_here(), p, bits);
}
GUEST int32_t AParcel_writeDouble(AParcel* p, double v) {
    int64_t bits;
    std::memcpy(&bits, &v, 8);
    return write_long(env_here(), p, bits);
}
GUEST int32_t AParcel_writeBool(AParcel* p, bool v) { return write_int(env_here(), p, v ? 1 : 0); }
GUEST int32_t AParcel_writeChar(AParcel* p, char16_t v) { return write_int(env_here(), p, v); }
GUEST int32_t AParcel_writeByte(AParcel* p, int8_t v) { return write_int(env_here(), p, v); }

GUEST int32_t AParcel_readInt32(const AParcel* p, int32_t* v) { return read_int(env_here(), p, v); }
GUEST int32_t AParcel_readUint32(const AParcel* p, uint32_t* v) {
    return read_int(env_here(), p, reinterpret_cast<int32_t*>(v));
}
GUEST int32_t AParcel_readInt64(const AParcel* p, int64_t* v) { return read_long(env_here(), p, v); }
GUEST int32_t AParcel_readUint64(const AParcel* p, uint64_t* v) {
    return read_long(env_here(), p, reinterpret_cast<int64_t*>(v));
}
GUEST int32_t AParcel_readFloat(const AParcel* p, float* v) {
    int32_t bits;
    const int32_t rc = read_int(env_here(), p, &bits);
    if (rc == kOk) std::memcpy(v, &bits, 4);
    return rc;
}
GUEST int32_t AParcel_readDouble(const AParcel* p, double* v) {
    int64_t bits;
    const int32_t rc = read_long(env_here(), p, &bits);
    if (rc == kOk) std::memcpy(v, &bits, 8);
    return rc;
}
template <class T>
int32_t read_small(const AParcel* p, T* v) {
    int32_t n;
    const int32_t rc = read_int(env_here(), p, &n);
    if (rc == kOk) *v = static_cast<T>(n);  // to a bool: whether it is not 0
    return rc;
}
GUEST int32_t AParcel_readBool(const AParcel* p, bool* v) { return read_small(p, v); }
GUEST int32_t AParcel_readChar(const AParcel* p, char16_t* v) { return read_small(p, v); }
GUEST int32_t AParcel_readByte(const AParcel* p, int8_t* v) { return read_small(p, v); }

GUEST int32_t AParcel_writeStrongBinder(AParcel* p, AIBinder* b) {
    JNIEnv* env = env_here();
    Local o(env, java_of(env, b));
    env->CallVoidMethod(p->parcel, java(env).write_binder, o.o);
    return clear(env) ? kNoMemory : kOk;
}
GUEST int32_t AParcel_readStrongBinder(const AParcel* p, AIBinder** b) {
    JNIEnv* env = env_here();
    if (avail(env, p) < 4) return kBadType;
    Local o(env, env->CallObjectMethod(p->parcel, java(env).read_binder));
    if (clear(env)) return kBadType;
    *b = native_of(env, o.o);
    return kOk;
}
GUEST int32_t AParcel_writeParcelFileDescriptor(AParcel* p, int fd) {
    if (fd < -1) return kUnknownError;
    JNIEnv* env = env_here();
    const int32_t rc = env->CallStaticIntMethod(java(env).ndk, java(env).write_fd, p->parcel, fd);
    return clear(env) ? kUnknownError : prune_status(rc);
}
GUEST int32_t AParcel_readParcelFileDescriptor(const AParcel* p, int* fd) {
    JNIEnv* env = env_here();
    const int32_t got = env->CallStaticIntMethod(java(env).ndk, java(env).read_fd, p->parcel);
    if (clear(env) || got < -1) return kBadType;
    *fd = got;
    return kOk;
}

GUEST int32_t AParcel_writeString(AParcel* p, const char* s, int32_t length) {
    if (s ? length < 0 : length != -1) return kBadValue;
    JNIEnv* env = env_here();
    if (!s) return write_int(env, p, -1);
    Local j(env, to_java(env, s, static_cast<size_t>(length)));
    if (clear(env)) return kNoMemory;
    env->CallVoidMethod(p->parcel, java(env).write_string, j.o);
    return clear(env) ? kNoMemory : kOk;
}

using StringAllocator = bool(GUEST*)(void* data, int32_t length, char** buffer);

// `allocate` gives the place for a string of so many bytes, its end included; -1: the null string.
template <class Allocate>
int32_t read_string(const AParcel* p, Allocate allocate) {
    JNIEnv* env = env_here();
    Local j(env, env->CallObjectMethod(p->parcel, java(env).read_string));
    if (clear(env)) return kBadValue;
    if (!j.o) return allocate(-1, nullptr) ? kOk : kUnexpectedNull;
    const std::string s = to_utf8(env, static_cast<jstring>(j.o));
    char* out = nullptr;
    if (!allocate(static_cast<int32_t>(s.size() + 1), &out) || !out) return kNoMemory;
    std::memcpy(out, s.c_str(), s.size() + 1);
    return kOk;
}
GUEST int32_t AParcel_readString(const AParcel* p, void* data, StringAllocator allocator) {
    const auto allocate = callable(allocator);
    return read_string(p, [&](int32_t n, char** out) { return allocate(data, n, out); });
}

int32_t write_array_size(JNIEnv* env, AParcel* p, bool null, int32_t length) {
    if (length < -1 || (!null && length < 0) || (null && length > 0)) return kBadValue;
    return write_int(env, p, length);
}
int32_t read_array_size(JNIEnv* env, const AParcel* p, int32_t* length) {
    if (const int32_t rc = read_int(env, p, length)) return rc;
    if (*length < -1) return kBadValue;
    return *length > avail(env, p) ? kNoMemory : kOk;
}

using ArrayAllocator = bool(GUEST*)(void* data, int32_t length);

GUEST int32_t AParcel_writeStringArray(AParcel* p, const void* data, int32_t length,
                                       const char*(GUEST* getter)(const void*, size_t, int32_t*)) {
    const int32_t rc = write_array_size(env_here(), p, length < 0, length);
    if (rc != kOk) return rc;
    const auto get = callable(getter);
    for (int32_t i = 0; i < length; ++i) {
        int32_t n = 0;
        const char* s = get(data, static_cast<size_t>(i), &n);
        if (!s && n != -1) return kBadValue;
        if (const int32_t e = AParcel_writeString(p, s, n)) return e;
    }
    return kOk;
}
GUEST int32_t AParcel_readStringArray(const AParcel* p, void* data, ArrayAllocator allocator,
                                      bool(GUEST* element)(void*, size_t, int32_t, char**)) {
    int32_t length;
    if (const int32_t rc = read_array_size(env_here(), p, &length)) return rc;
    if (!callable(allocator)(data, length)) return kNoMemory;
    const auto allocate = callable(element);
    for (int32_t i = 0; i < length; ++i) {
        const int32_t rc = read_string(
            p, [&](int32_t n, char** out) { return allocate(data, static_cast<size_t>(i), n, out); });
        if (rc != kOk) return rc;
    }
    return kOk;
}

GUEST int32_t AParcel_writeParcelableArray(AParcel* p, const void* data, int32_t length,
                                           int32_t(GUEST* writer)(AParcel*, const void*, size_t)) {
    const int32_t rc = write_array_size(env_here(), p, length < 0, length);
    if (rc != kOk) return rc;
    const auto write = callable(writer);
    for (int32_t i = 0; i < length; ++i) {
        if (const int32_t e = write(p, data, static_cast<size_t>(i))) return e;
    }
    return kOk;
}
GUEST int32_t AParcel_readParcelableArray(const AParcel* p, void* data, ArrayAllocator allocator,
                                          int32_t(GUEST* reader)(const AParcel*, void*, size_t)) {
    int32_t length;
    if (const int32_t rc = read_array_size(env_here(), p, &length)) return rc;
    if (!callable(allocator)(data, length)) return length < 0 ? kUnexpectedNull : kNoMemory;
    const auto read = callable(reader);
    for (int32_t i = 0; i < length; ++i) {
        if (const int32_t e = read(p, data, static_cast<size_t>(i))) return e;
    }
    return kOk;
}

GUEST int32_t AParcel_writeBoolArray(AParcel* p, const void* data, int32_t length,
                                     bool(GUEST* getter)(const void*, size_t)) {
    JNIEnv* env = env_here();
    const int32_t rc = write_array_size(env, p, length < 0, length);
    if (rc != kOk) return rc;
    const auto get = callable(getter);
    for (int32_t i = 0; i < length; ++i) write_int(env, p, get(data, static_cast<size_t>(i)) ? 1 : 0);
    return kOk;
}
GUEST int32_t AParcel_readBoolArray(const AParcel* p, void* data, ArrayAllocator allocator,
                                    void(GUEST* setter)(void*, size_t, bool)) {
    JNIEnv* env = env_here();
    int32_t length;
    if (const int32_t rc = read_array_size(env, p, &length)) return rc;
    if (!callable(allocator)(data, length)) return length < 0 ? kUnexpectedNull : kNoMemory;
    const auto set = callable(setter);
    for (int32_t i = 0; i < length; ++i) {
        int32_t v;
        if (const int32_t rc = read_int(env, p, &v)) return rc;
        set(data, static_cast<size_t>(i), v != 0);
    }
    return kOk;
}

// The arrays of numbers, whole: Java's writeIntArray and its like write what libbinder writes. (An array of chars
// has 32 bits for each.)
template <int Index, class Element, class Array, Array (JNIEnv::*New)(jsize),
          void (JNIEnv::*Get)(Array, jsize, jsize, Element*), void (JNIEnv::*Set)(Array, jsize, jsize, const Element*),
          int32_t InParcel = sizeof(Element)>
struct Numbers {
    static int32_t write(AParcel* p, const void* data, int32_t length) {
        JNIEnv* env = env_here();
        if (length <= 0 || !data) return write_array_size(env, p, !data, length);
        if (length > INT32_MAX / InParcel) return kNoMemory;
        Local a(env, (env->*New)(length));
        if (clear(env) || !a.o) return kNoMemory;
        (env->*Set)(static_cast<Array>(a.o), 0, length, static_cast<const Element*>(data));
        env->CallVoidMethod(p->parcel, java(env).write_array[Index], a.o);
        return clear(env) ? kNoMemory : kOk;
    }
    static int32_t read(const AParcel* p, void* data, bool(GUEST* allocator)(void*, int32_t, void**)) {
        JNIEnv* env = env_here();
        const int32_t start = position(env, p);
        int32_t length;
        if (const int32_t rc = read_array_size(env, p, &length)) return rc;
        void* out = nullptr;
        if (!callable(allocator)(data, length, &out)) return length < 0 ? kUnexpectedNull : kNoMemory;
        if (length <= 0) return kOk;
        if (!out || length > INT32_MAX / InParcel || length * InParcel > avail(env, p)) return kNoMemory;
        seek(env, p, start);
        Local a(env, env->CallObjectMethod(p->parcel, java(env).create_array[Index]));
        if (clear(env) || !a.o) return kNoMemory;
        (env->*Get)(static_cast<Array>(a.o), 0, length, static_cast<Element*>(out));
        return kOk;
    }
};
#define NUMBERS(name, index, element, Type, ...)                                                                   \
    using name = Numbers<index, element, element##Array, &JNIEnv::New##Type##Array, &JNIEnv::Get##Type##ArrayRegion, \
                         &JNIEnv::Set##Type##ArrayRegion __VA_OPT__(,) __VA_ARGS__>;                                 \
    GUEST int32_t write_##name(AParcel* p, const void* data, int32_t length) { return name::write(p, data, length); } \
    GUEST int32_t read_##name(const AParcel* p, void* data, bool(GUEST* allocator)(void*, int32_t, void**)) {         \
        return name::read(p, data, allocator);                                                                        \
    }
NUMBERS(Ints, 0, jint, Int)
NUMBERS(Longs, 1, jlong, Long)
NUMBERS(Floats, 2, jfloat, Float)
NUMBERS(Doubles, 3, jdouble, Double)
NUMBERS(Chars, 4, jchar, Char, 4)
NUMBERS(Bytes, 5, jbyte, Byte)
#undef NUMBERS

GUEST int32_t AParcel_writeStatusHeader(AParcel* p, const AStatus* s) {
    if (s->exception == kExTransactionFailed) return s->error;  // the transaction itself fails
    JNIEnv* env = env_here();
    write_int(env, p, s->exception);
    if (s->exception == kExNone) return kOk;
    Local message(env, to_java(env, s->message));
    env->CallVoidMethod(p->parcel, java(env).write_string, message.o);
    if (clear(env)) return kNoMemory;
    write_int(env, p, 0);  // no remote stack trace
    if (s->exception == kExServiceSpecific) return write_int(env, p, s->error);
    return s->exception == kExParcelable ? write_int(env, p, 0) : kOk;
}
GUEST int32_t AParcel_readStatusHeader(const AParcel* p, AStatus** out) {
    JNIEnv* env = env_here();
    AStatus s;
    // A header sized in bytes, itself included, skipped whole.
    const auto skip = [&] {
        const int32_t start = position(env, p);
        int32_t size;
        const int32_t rc = read_int(env, p, &size);
        if (rc != kOk) return rc;
        if (size < 0 || size - 4 > avail(env, p)) return static_cast<int32_t>(kUnknownError);
        if (size > 4) seek(env, p, start + size);
        return static_cast<int32_t>(kOk);
    };
    if (const int32_t rc = read_int(env, p, &s.exception)) return rc;
    if (s.exception == kExHasNotedAppOps) {
        if (const int32_t rc = skip()) return rc;
        if (const int32_t rc = read_int(env, p, &s.exception)) return rc;
    }
    if (s.exception == kExHasStrictMode) {
        if (const int32_t rc = skip()) return rc;
        s.exception = kExNone;
    }
    if (s.exception != kExNone) {
        Local message(env, env->CallObjectMethod(p->parcel, java(env).read_string));
        if (clear(env)) return kBadValue;
        s.message = to_utf8(env, static_cast<jstring>(message.o));
        int32_t trace;
        if (const int32_t rc = read_int(env, p, &trace)) return rc;
        if (trace < 0 || trace > avail(env, p)) return kUnknownError;
        if (trace) seek(env, p, position(env, p) + trace);
        if (s.exception == kExServiceSpecific) {
            if (const int32_t rc = read_int(env, p, &s.error)) return rc;
        } else if (s.exception == kExParcelable) {
            if (const int32_t rc = skip()) return rc;
        }
    }
    *out = new AStatus(std::move(s));
    return kOk;
}

// ---- com.macapk.loader.NdkBinder ---------------------------------------------------------------

jint JNICALL Ndk_transact(JNIEnv* env, jclass, jlong binder, jint code, jobject data, jobject reply, jint) {
    auto* b = reinterpret_cast<AIBinder*>(binder);
    AParcel in{b, data, false}, out{b, reply, false};
    return transact_local(env, b, static_cast<uint32_t>(code), &in, &out);
}

void JNICALL Ndk_dump(JNIEnv* env, jclass, jlong binder, jint fd, jobjectArray args) {
    auto* b = reinterpret_cast<AIBinder*>(binder);
    if (!b->clazz->on_dump) return;
    std::vector<std::string> text;
    for (jsize i = 0; i < env->GetArrayLength(args); ++i) {
        Local s(env, env->GetObjectArrayElement(args, i));
        text.push_back(to_utf8(env, static_cast<jstring>(s.o)));
    }
    std::vector<const char*> list;
    for (const std::string& s : text) list.push_back(s.c_str());
    b->clazz->on_dump(b, fd, list.data(), static_cast<uint32_t>(list.size()));
}

void JNICALL Ndk_release(JNIEnv*, jclass, jlong binder) { dec_strong(reinterpret_cast<AIBinder*>(binder)); }

void JNICALL Ndk_died(JNIEnv* env, jclass, jlong id) {
    Link l;
    {
        std::lock_guard<std::mutex> lock(g_links_lock);
        const auto it = g_links.find(id);
        if (it == g_links.end()) return;
        it->second.dying = true;
        l = it->second;
    }
    l.on_died(l.cookie);
    {
        std::lock_guard<std::mutex> lock(g_links_lock);
        const auto it = g_links.find(id);
        if (it == g_links.end()) return;  // unlinked from its own callback
        g_links.erase(it);
    }
    unlinked(env, l);
}

const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE("com.macapk.loader.NdkBinder", "nativeTransact",
                       "(JILandroid/os/Parcel;Landroid/os/Parcel;I)I", Ndk_transact),
    WINAPK_HOST_NATIVE("com.macapk.loader.NdkBinder", "nativeDump", "(JI[Ljava/lang/String;)V", Ndk_dump),
    WINAPK_HOST_NATIVE("com.macapk.loader.NdkBinder", "nativeRelease", "(J)V", Ndk_release),
    WINAPK_HOST_NATIVE("com.macapk.loader.NdkBinder", "nativeDied", "(J)V", Ndk_died),
};

struct Entry {
    const char* name;
    void* fn;
};

}  // namespace

HostMethods ndk_binder_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

void* ndk_binder_resolve(const char* name) {
    if (name[0] != 'A' || (std::strncmp(name, "AIBinder", 8) != 0 && std::strncmp(name, "AParcel_", 8) != 0 &&
                           std::strncmp(name, "AStatus_", 8) != 0)) {
        return nullptr;
    }
#define F(name) {#name, reinterpret_cast<void*>(&name)}
#define ARRAY(type, fn)                                                       \
    {"AParcel_write" #type "Array", reinterpret_cast<void*>(&write_##fn)},    \
        {"AParcel_read" #type "Array", reinterpret_cast<void*>(&read_##fn)}
    static const Entry kEntries[] = {
        F(AIBinder_Class_define), F(AIBinder_Class_disableInterfaceTokenHeader), F(AIBinder_Class_getDescriptor),
        F(AIBinder_Class_setOnDump), F(AIBinder_DeathRecipient_delete), F(AIBinder_DeathRecipient_new),
        F(AIBinder_DeathRecipient_setOnUnlinked), F(AIBinder_Weak_clone), F(AIBinder_Weak_delete),
        F(AIBinder_Weak_lt), F(AIBinder_Weak_new), F(AIBinder_Weak_promote), F(AIBinder_associateClass),
        F(AIBinder_debugGetRefCount), F(AIBinder_decStrong), F(AIBinder_dump), F(AIBinder_fromJavaBinder),
        F(AIBinder_getCallingPid), F(AIBinder_getCallingUid), F(AIBinder_getClass), F(AIBinder_getExtension),
        F(AIBinder_getUserData), F(AIBinder_incStrong), F(AIBinder_isAlive), F(AIBinder_isHandlingTransaction),
        F(AIBinder_isRemote), F(AIBinder_linkToDeath), F(AIBinder_lt), F(AIBinder_new), F(AIBinder_ping),
        F(AIBinder_prepareTransaction), F(AIBinder_setExtension), F(AIBinder_toJavaBinder), F(AIBinder_transact),
        F(AIBinder_unlinkToDeath), F(AParcel_appendFrom), F(AParcel_create), F(AParcel_delete),
        F(AParcel_fromJavaParcel), F(AParcel_getDataPosition), F(AParcel_getDataSize), F(AParcel_marshal),
        F(AParcel_readBool), F(AParcel_readBoolArray), F(AParcel_readByte), F(AParcel_readChar),
        F(AParcel_readDouble), F(AParcel_readFloat), F(AParcel_readInt32), F(AParcel_readInt64),
        F(AParcel_readParcelFileDescriptor), F(AParcel_readParcelableArray), F(AParcel_readStatusHeader),
        F(AParcel_readString), F(AParcel_readStringArray), F(AParcel_readStrongBinder), F(AParcel_readUint32),
        F(AParcel_readUint64), F(AParcel_reset), F(AParcel_setDataPosition), F(AParcel_unmarshal),
        F(AParcel_writeBool), F(AParcel_writeBoolArray), F(AParcel_writeByte), F(AParcel_writeChar),
        F(AParcel_writeDouble), F(AParcel_writeFloat), F(AParcel_writeInt32), F(AParcel_writeInt64),
        F(AParcel_writeParcelFileDescriptor), F(AParcel_writeParcelableArray), F(AParcel_writeStatusHeader),
        F(AParcel_writeString), F(AParcel_writeStringArray), F(AParcel_writeStrongBinder), F(AParcel_writeUint32),
        F(AParcel_writeUint64), F(AStatus_delete), F(AStatus_deleteDescription), F(AStatus_fromExceptionCode),
        F(AStatus_fromExceptionCodeWithMessage), F(AStatus_fromServiceSpecificError),
        F(AStatus_fromServiceSpecificErrorWithMessage), F(AStatus_fromStatus), F(AStatus_getDescription),
        F(AStatus_getExceptionCode), F(AStatus_getMessage), F(AStatus_getServiceSpecificError), F(AStatus_getStatus),
        F(AStatus_isOk), F(AStatus_newOk), ARRAY(Int32, Ints), ARRAY(Uint32, Ints), ARRAY(Int64, Longs),
        ARRAY(Uint64, Longs), ARRAY(Float, Floats), ARRAY(Double, Doubles), ARRAY(Char, Chars), ARRAY(Byte, Bytes),
    };
#undef ARRAY
#undef F
    for (const Entry& e : kEntries) {
        if (std::strcmp(e.name, name) == 0) return e.fn;
    }
    return nullptr;
}

}  // namespace winapk::host
