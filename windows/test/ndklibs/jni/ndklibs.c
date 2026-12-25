// ndklibs.c -- ProbeActivity's native half: an app's code on libbinder_ndk, libjnigraphics and libneuralnetworks.
// Built with no NDK (build.sh), so what it uses of the headers is declared here.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct AIBinder AIBinder;
typedef struct AIBinder_Class AIBinder_Class;
typedef struct AIBinder_Weak AIBinder_Weak;
typedef struct AIBinder_DeathRecipient AIBinder_DeathRecipient;
typedef struct AParcel AParcel;
typedef struct AStatus AStatus;
typedef int32_t status_t;
typedef const struct JNINativeInterface* JNIEnv;
typedef void* jobject;

AIBinder_Class* AIBinder_Class_define(const char*, void* (*)(void*), void (*)(void*),
                                      status_t (*)(AIBinder*, uint32_t, const AParcel*, AParcel*));
AIBinder* AIBinder_new(const AIBinder_Class*, void*);
AIBinder* AIBinder_fromJavaBinder(JNIEnv*, jobject);
jobject AIBinder_toJavaBinder(JNIEnv*, AIBinder*);
void AIBinder_incStrong(AIBinder*);
void AIBinder_decStrong(AIBinder*);
int32_t AIBinder_debugGetRefCount(AIBinder*);
bool AIBinder_associateClass(AIBinder*, const AIBinder_Class*);
bool AIBinder_isRemote(const AIBinder*);
bool AIBinder_isAlive(const AIBinder*);
status_t AIBinder_ping(AIBinder*);
void* AIBinder_getUserData(AIBinder*);
status_t AIBinder_prepareTransaction(AIBinder*, AParcel**);
status_t AIBinder_transact(AIBinder*, uint32_t, AParcel**, AParcel**, uint32_t);
status_t AIBinder_setExtension(AIBinder*, AIBinder*);
status_t AIBinder_getExtension(AIBinder*, AIBinder**);
AIBinder_Weak* AIBinder_Weak_new(AIBinder*);
AIBinder* AIBinder_Weak_promote(AIBinder_Weak*);
void AIBinder_Weak_delete(AIBinder_Weak*);
AIBinder_DeathRecipient* AIBinder_DeathRecipient_new(void (*)(void*));
void AIBinder_DeathRecipient_setOnUnlinked(AIBinder_DeathRecipient*, void (*)(void*));
status_t AIBinder_linkToDeath(AIBinder*, AIBinder_DeathRecipient*, void*);
status_t AIBinder_unlinkToDeath(AIBinder*, AIBinder_DeathRecipient*, void*);
AParcel* AParcel_fromJavaParcel(JNIEnv*, jobject);
AParcel* AParcel_create(void);
void AParcel_delete(AParcel*);
int32_t AParcel_getDataPosition(const AParcel*);
int32_t AParcel_getDataSize(const AParcel*);
status_t AParcel_setDataPosition(const AParcel*, int32_t);
status_t AParcel_marshal(const AParcel*, uint8_t*, size_t, size_t);
status_t AParcel_unmarshal(AParcel*, const uint8_t*, size_t);
status_t AParcel_appendFrom(const AParcel*, AParcel*, int32_t, int32_t);
status_t AParcel_writeInt32(AParcel*, int32_t);
status_t AParcel_readInt32(const AParcel*, int32_t*);
status_t AParcel_writeInt64(AParcel*, int64_t);
status_t AParcel_readInt64(const AParcel*, int64_t*);
status_t AParcel_writeString(AParcel*, const char*, int32_t);
status_t AParcel_readString(const AParcel*, void*, bool (*)(void*, int32_t, char**));
status_t AParcel_writeInt32Array(AParcel*, const int32_t*, int32_t);
status_t AParcel_readInt32Array(const AParcel*, void*, bool (*)(void*, int32_t, int32_t**));
status_t AParcel_writeFloatArray(AParcel*, const float*, int32_t);
status_t AParcel_writeByteArray(AParcel*, const int8_t*, int32_t);
status_t AParcel_readByteArray(const AParcel*, void*, bool (*)(void*, int32_t, int8_t**));
status_t AParcel_readCharArray(const AParcel*, void*, bool (*)(void*, int32_t, uint16_t**));
status_t AParcel_readDoubleArray(const AParcel*, void*, bool (*)(void*, int32_t, double**));
status_t AParcel_readBoolArray(const AParcel*, void*, bool (*)(void*, int32_t), void (*)(void*, size_t, bool));
status_t AParcel_writeStringArray(AParcel*, const void*, int32_t, const char* (*)(const void*, size_t, int32_t*));
status_t AParcel_readStringArray(const AParcel*, void*, bool (*)(void*, int32_t),
                                 bool (*)(void*, size_t, int32_t, char**));
status_t AParcel_writeStrongBinder(AParcel*, AIBinder*);
status_t AParcel_readStrongBinder(const AParcel*, AIBinder**);
status_t AParcel_writeParcelFileDescriptor(AParcel*, int);
status_t AParcel_readParcelFileDescriptor(const AParcel*, int*);
status_t AParcel_writeStatusHeader(AParcel*, const AStatus*);
status_t AParcel_readStatusHeader(const AParcel*, AStatus**);
AStatus* AStatus_newOk(void);
AStatus* AStatus_fromExceptionCodeWithMessage(int32_t, const char*);
AStatus* AStatus_fromServiceSpecificErrorWithMessage(int32_t, const char*);
int32_t AStatus_getExceptionCode(const AStatus*);
const char* AStatus_getMessage(const AStatus*);
void AStatus_delete(AStatus*);

typedef struct { uint32_t width, height, stride; int32_t format; uint32_t flags; } AndroidBitmapInfo;
int AndroidBitmap_getInfo(JNIEnv*, jobject, AndroidBitmapInfo*);
int32_t AndroidBitmap_getDataSpace(JNIEnv*, jobject);
int AndroidBitmap_getHardwareBuffer(JNIEnv*, jobject, void**);
int AndroidBitmap_lockPixels(JNIEnv*, jobject, void**);
int AndroidBitmap_unlockPixels(JNIEnv*, jobject);
int AndroidBitmap_compress(const AndroidBitmapInfo*, int32_t, const void*, int32_t, int32_t, void*,
                           bool (*)(void*, const void*, size_t));
int AImageDecoder_createFromBuffer(const void*, size_t, void**);
int AImageDecoder_decodeImage(void*, void*, size_t, size_t);
void AImageDecoder_delete(void*);

int ANeuralNetworks_getDeviceCount(uint32_t*);
int ANeuralNetworks_getDevice(uint32_t, void**);
int ANeuralNetworksDevice_getName(const void*, const char**);
int ANeuralNetworksModel_create(void**);
int ANeuralNetworksModel_addOperand(void*, const void*);
int ANeuralNetworksModel_addOperation(void*, int32_t, uint32_t, const uint32_t*, uint32_t, const uint32_t*);
int ANeuralNetworksModel_identifyInputsAndOutputs(void*, uint32_t, const uint32_t*, uint32_t, const uint32_t*);
int ANeuralNetworksModel_finish(void*);
int ANeuralNetworksModel_getSupportedOperationsForDevices(const void*, const void* const*, uint32_t, bool*);
int ANeuralNetworksCompilation_create(void*, void**);
int ANeuralNetworksCompilation_finish(void*);
void ANeuralNetworksCompilation_free(void*);
void ANeuralNetworksModel_free(void*);

int __android_log_print(int, const char*, const char*, ...);
int strcmp(const char*, const char*);
int memcmp(const void*, const void*, size_t);
void* memcpy(void*, const void*, size_t);
int pipe(int*);
long read(int, void*, size_t);
long write(int, const void*, size_t);
int close(int);
int getpid(void);
int android_get_application_target_sdk_version(void);
void _exit(int);

#define JNI(name) __attribute__((visibility("default"))) Java_dev_winapk_ndklibs_ProbeActivity_##name
#define CHECK(what, ...) \
    __android_log_print(4, "NDKLIBS", "NDKLIBS %s %s", (__VA_ARGS__) ? "ok  " : "FAIL", what)

enum { SUM = 1, FAIL = 2, DIE = 3 };
static const char kDescriptor[] = "dev.winapk.ndklibs.IProbe";
static int g_alive;
static AIBinder_Class* g_class;
static AIBinder_Weak* g_binder;

static bool ints(void* data, int32_t n, int32_t** out) {
    static int32_t room[16];
    *(int32_t*)data = n;
    *out = room;
    return n <= 16;
}
static int32_t* ints_room(void) {
    int32_t n, *room;
    ints(&n, 0, &room);
    return room;
}

static void* on_create(void* args) {
    ++g_alive;
    return args;
}
static void on_destroy(void* user) {
    (void)user;
    --g_alive;
}
static status_t on_transact(AIBinder* b, uint32_t code, const AParcel* in, AParcel* out) {
    (void)b;
    if (code == SUM) {
        int32_t n = 0, sum = 0;
        const status_t rc = AParcel_readInt32Array(in, &n, ints);
        if (rc) return rc;
        for (int32_t i = 0; i < n; ++i) sum += ints_room()[i];
        AParcel_writeStatusHeader(out, AStatus_newOk());
        return AParcel_writeInt32(out, sum);
    }
    if (code == FAIL) {
        AStatus* s = AStatus_fromServiceSpecificErrorWithMessage(5, "broken");
        const status_t rc = AParcel_writeStatusHeader(out, s);
        AStatus_delete(s);
        return rc;
    }
    if (code == DIE) _exit(0);
    return -74;  // STATUS_UNKNOWN_TRANSACTION
}
static AIBinder_Class* the_class(void) {
    if (!g_class) g_class = AIBinder_Class_define(kDescriptor, on_create, on_destroy, on_transact);
    return g_class;
}

jobject JNI(nativeBinder)(JNIEnv* env, jobject cls) {
    (void)cls;
    AIBinder* b = g_binder ? AIBinder_Weak_promote(g_binder) : NULL;
    if (!b) {
        b = AIBinder_new(the_class(), &g_alive);
        if (g_binder) AIBinder_Weak_delete(g_binder);
        g_binder = AIBinder_Weak_new(b);
    }
    jobject o = AIBinder_toJavaBinder(env, b);
    AIBinder_decStrong(b);  // Java's object holds it now
    return o;
}
bool JNI(sameBinder)(JNIEnv* env, jobject cls, jobject o) {
    (void)cls;
    AIBinder* b = AIBinder_fromJavaBinder(env, o);
    AIBinder* own = AIBinder_Weak_promote(g_binder);
    const bool same = b == own && AIBinder_getUserData(b) == &g_alive && !AIBinder_isRemote(b);
    AIBinder_decStrong(b);
    AIBinder_decStrong(own);
    return same;
}
int JNI(alive)(JNIEnv* env, jobject cls) {
    (void)env, (void)cls;
    return g_alive;
}

// The sum of 1, 2 and 39 from a binder of the interface, or a status.
static int32_t sum(AIBinder* b) {
    static const int32_t kNumbers[] = {1, 2, 39};
    AParcel *in = NULL, *out = NULL;
    status_t rc = AIBinder_prepareTransaction(b, &in);
    if (rc) return rc;
    AParcel_writeInt32Array(in, kNumbers, 3);
    rc = AIBinder_transact(b, SUM, &in, &out, 0);
    if (rc || in) return rc ? rc : -1;
    AStatus* s = NULL;
    int32_t answer = 0;
    rc = AParcel_readStatusHeader(out, &s);
    if (!rc && AStatus_getExceptionCode(s) == 0) AParcel_readInt32(out, &answer);
    if (s) AStatus_delete(s);
    AParcel_delete(out);
    return answer;
}

void JNI(callJava)(JNIEnv* env, jobject cls, jobject o) {
    (void)cls;
    AIBinder* b = AIBinder_fromJavaBinder(env, o);
    AIBinder* again = AIBinder_fromJavaBinder(env, o);
    CHECK("a Java binder: one AIBinder for it, of this process, alive",
          b && b == again && AIBinder_debugGetRefCount(b) == 2 && !AIBinder_isRemote(b) && AIBinder_isAlive(b) &&
              AIBinder_ping(b) == 0);
    AIBinder_decStrong(again);
    AParcel* none = NULL;
    CHECK("no transaction before it has a class", AIBinder_prepareTransaction(b, &none) == -38);
    CHECK("associateClass", AIBinder_associateClass(b, the_class()));
    CHECK("Java's onTransact answers native code", sum(b) == 42);
    AParcel *in = NULL, *out = NULL;
    AIBinder_prepareTransaction(b, &in);
    AStatus* s = NULL;
    CHECK("what it throws is a status", AIBinder_transact(b, FAIL, &in, &out, 0) == 0 &&
              AParcel_readStatusHeader(out, &s) == 0 && AStatus_getExceptionCode(s) == -5 &&
              !strcmp(AStatus_getMessage(s), "not now"));
    if (s) AStatus_delete(s);
    AParcel_delete(out);

    AIBinder* own = AIBinder_new(the_class(), NULL);
    CHECK("native code calls its own binder", sum(own) == 42);
    AIBinder* ext = NULL;
    CHECK("an extension", AIBinder_setExtension(own, b) == 0 && AIBinder_getExtension(own, &ext) == 0 && ext == b);
    AIBinder_decStrong(ext);
    AParcel* p = AParcel_create();
    AIBinder* back = NULL;
    AParcel_writeStrongBinder(p, own);
    AParcel_setDataPosition(p, 0);
    CHECK("a binder through a parcel is itself", AParcel_readStrongBinder(p, &back) == 0 && back == own);
    AParcel_delete(p);
    AIBinder_decStrong(back);
    AIBinder_decStrong(own);
    AIBinder_decStrong(b);
}

static char g_text[8][32];
static int g_used;
static bool text(void* data, int32_t n, char** out) {
    *(int32_t*)data = n;
    if (n < 0) return true;
    *out = g_text[g_used++ % 8];
    return n <= 32;
}
static bool bytes(void* data, int32_t n, int8_t** out) {
    static int8_t room[16];
    *(int8_t**)data = *out = room;
    return n == 5;
}
static bool chars(void* data, int32_t n, uint16_t** out) {
    static uint16_t room[16];
    *(uint16_t**)data = *out = room;
    return n == 2;
}
static bool no_doubles(void* data, int32_t n, double** out) {
    (void)out;
    *(int32_t*)data = n;
    return n == -1;
}
static bool room_for(void* data, int32_t n) {
    (void)data;
    return n == 3;
}
static void set_bool(void* data, size_t i, bool v) { ((bool*)data)[i] = v; }
static bool element(void* data, size_t i, int32_t n, char** out) {
    int32_t got;
    if (!text(&got, n, out)) return false;
    ((const char**)data)[i] = n < 0 ? NULL : *out;
    return true;
}
static const char* get_string(const void* data, size_t i, int32_t* n) {
    const char* s = ((const char* const*)data)[i];
    *n = s ? 1 : -1;
    return s;
}

void JNI(parcels)(JNIEnv* env, jobject cls, jobject written, jobject empty) {
    (void)cls;
    AParcel* p = AParcel_fromJavaParcel(env, written);
    int32_t n = 0, m = 0, k = 0;
    CHECK("an int and a string Java wrote", AParcel_readInt32(p, &n) == 0 && n == 7 &&
              AParcel_readString(p, &m, text) == 0 && m == 14 && !strcmp(g_text[0], "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d \xf0\x9f\x98\x80"));
    CHECK("the null string", AParcel_readString(p, &m, text) == 0 && m == -1);
    CHECK("its int array", AParcel_readInt32Array(p, &k, ints) == 0 && k == 3 && ints_room()[1] == -2);
    int8_t* b = NULL;
    uint16_t* c = NULL;
    CHECK("its byte array", AParcel_readByteArray(p, &b, bytes) == 0 && b[4] == 5);
    CHECK("its char array", AParcel_readCharArray(p, &c, chars) == 0 && c[0] == 'a' && c[1] == 0x5d0);
    bool flags[3];
    CHECK("its boolean array", AParcel_readBoolArray(p, flags, room_for, set_bool) == 0 && flags[0] && !flags[1] &&
              flags[2]);
    const char* strings[3];
    CHECK("its string array", AParcel_readStringArray(p, strings, room_for, element) == 0 &&
              !strcmp(strings[0], "one") && !strings[1] && !strcmp(strings[2], "three"));
    CHECK("its null array", AParcel_readDoubleArray(p, &n, no_doubles) == 0 && n == -1);
    AStatus* s = NULL;
    CHECK("its exception", AParcel_readStatusHeader(p, &s) == 0 && AStatus_getExceptionCode(s) == -1 &&
              !strcmp(AStatus_getMessage(s), "no"));
    if (s) AStatus_delete(s);
    CHECK("the end of the parcel: NOT_ENOUGH_DATA",
          AParcel_getDataPosition(p) == AParcel_getDataSize(p) && AParcel_readInt32(p, &n) == -61);
    AParcel_delete(p);

    p = AParcel_fromJavaParcel(env, empty);
    static const float kFloats[] = {0.5f, -1.f};
    static const int8_t kBytes[] = {9, 8, 7};
    static const char* const kStrings[] = {"x", NULL};
    AParcel_writeInt64(p, 1ll << 40);
    AParcel_writeString(p, "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d", 8);
    AParcel_writeString(p, NULL, -1);
    AParcel_writeFloatArray(p, kFloats, 2);
    AParcel_writeByteArray(p, kBytes, 3);
    AParcel_writeStringArray(p, kStrings, 2, get_string);
    s = AStatus_fromExceptionCodeWithMessage(-7, "later");
    AParcel_writeStatusHeader(p, s);
    AStatus_delete(s);
    CHECK("a string and a length that do not agree", AParcel_writeString(p, NULL, 3) == -22 &&
              AParcel_writeInt32Array(p, NULL, 3) == -22);
    AParcel_delete(p);

    AParcel *from = AParcel_create(), *to = AParcel_create();
    AParcel_writeInt32(from, 1);
    AParcel_writeInt64(from, 0x1122334455667788);
    uint8_t raw[12] = {0};
    int64_t wide = 0;
    CHECK("marshal and unmarshal", AParcel_getDataSize(from) == 12 && AParcel_marshal(from, raw, 0, 12) == 0 &&
              raw[0] == 1 && raw[4] == 0x88 && AParcel_marshal(from, raw, 4, 12) == -22 && AParcel_unmarshal(to, raw, 12) == 0 &&
              AParcel_setDataPosition(to, 4) == 0 && AParcel_readInt64(to, &wide) == 0 && wide == 0x1122334455667788);
    CHECK("appendFrom", AParcel_appendFrom(from, to, 0, 4) == 0 && AParcel_getDataSize(to) == 16 &&
              AParcel_appendFrom(from, to, 8, 8) == -22);
    AParcel_delete(from);

    int ends[2], fd = -1;
    char byte = 0;
    pipe(ends);
    from = AParcel_create();
    AParcel_writeParcelFileDescriptor(from, ends[0]);
    AParcel_writeParcelFileDescriptor(from, -1);
    AParcel_setDataPosition(from, 0);
    write(ends[1], "w", 1);
    CHECK("a descriptor through a parcel is a copy of it", AParcel_readParcelFileDescriptor(from, &fd) == 0 &&
              fd >= 0 && fd != ends[0] && read(fd, &byte, 1) == 1 && byte == 'w');
    CHECK("no descriptor is -1", AParcel_readParcelFileDescriptor(from, &m) == 0 && m == -1);
    close(fd);
    close(ends[0]);
    close(ends[1]);
    AParcel_delete(from);
    AParcel_delete(to);
}

static AIBinder* g_far;
static AIBinder_DeathRecipient* g_recipient;
static int g_cookie, g_unlinked;
static void on_unlinked(void* cookie) {
    ++g_unlinked;
    if (cookie == &g_cookie) CHECK("then its link is let go", g_unlinked == 3);
    if (cookie == &g_cookie) __android_log_print(4, "NDKLIBS", "NDKLIBS done");
}
static void on_died(void* cookie) {
    CHECK("the other process ended: the death recipient is told", cookie == &g_cookie && !AIBinder_isAlive(g_far));
}

// A binder native code of another process made.
void JNI(linkRemote)(JNIEnv* env, jobject cls, jobject o) {
    (void)cls;
    g_far = AIBinder_fromJavaBinder(env, o);
    CHECK("a binder of another process", g_far && AIBinder_isRemote(g_far) && AIBinder_ping(g_far) == 0 &&
              !AIBinder_getUserData(g_far));
    CHECK("it answers native code", AIBinder_associateClass(g_far, the_class()) && sum(g_far) == 42);
    AIBinder* own = AIBinder_new(the_class(), NULL);
    g_recipient = AIBinder_DeathRecipient_new(on_died);
    AIBinder_DeathRecipient_setOnUnlinked(g_recipient, on_unlinked);
    CHECK("a binder of this process has no death", AIBinder_linkToDeath(own, g_recipient, NULL) == -38 &&
              g_unlinked == 1);
    AIBinder_decStrong(own);
    int other;
    CHECK("link and unlink", AIBinder_linkToDeath(g_far, g_recipient, &other) == 0 &&
              AIBinder_unlinkToDeath(g_far, g_recipient, &other) == 0 && g_unlinked == 2 &&
              AIBinder_unlinkToDeath(g_far, g_recipient, &other) == -2);
    CHECK("linkToDeath", AIBinder_linkToDeath(g_far, g_recipient, &g_cookie) == 0);
    AParcel *in = NULL, *out = NULL;
    AIBinder_prepareTransaction(g_far, &in);
    AIBinder_transact(g_far, DIE, &in, &out, 0);
}

static uint8_t g_png[4096];
static size_t g_png_size;
static bool save(void* context, const void* data, size_t size) {
    if (context != g_png || g_png_size + size > sizeof g_png) return false;
    memcpy(g_png + g_png_size, data, size);
    g_png_size += size;
    return true;
}

void JNI(images)(JNIEnv* env, jobject cls, jobject bitmap) {
    (void)cls;
    AndroidBitmapInfo info;
    void *pixels = NULL, *buffer = NULL, *decoder = NULL;
    uint32_t out[8];
    CHECK("AndroidBitmap_getDataSpace: sRGB", AndroidBitmap_getDataSpace(env, bitmap) == 142671872);
    CHECK("no hardware buffer behind a bitmap in memory", AndroidBitmap_getHardwareBuffer(env, bitmap, &buffer) == -1);
    AndroidBitmap_getInfo(env, bitmap, &info);
    AndroidBitmap_lockPixels(env, bitmap, &pixels);
    CHECK("AndroidBitmap_compress", AndroidBitmap_compress(&info, 142671872, pixels, 1, 100, g_png, save) == 0);
    AndroidBitmap_unlockPixels(env, bitmap);
    CHECK("AImageDecoder reads it back", AImageDecoder_createFromBuffer(g_png, g_png_size, &decoder) == 0 &&
              AImageDecoder_decodeImage(decoder, out, 16, sizeof out) == 0 && out[0] == 0xff0000ff &&
              out[7] == 0xff0000ff);
    AImageDecoder_delete(decoder);
}

void JNI(networks)(JNIEnv* env, jobject cls) {
    (void)env, (void)cls;
    CHECK("the app's targetSdkVersion is the manifest's", android_get_application_target_sdk_version() == 33);
    uint32_t count = 0;
    void *device = NULL, *model = NULL, *compilation = NULL;
    const char* name = "";
    CHECK("NNAPI: the reference CPU is the one device", ANeuralNetworks_getDeviceCount(&count) == 0 && count == 1 &&
              ANeuralNetworks_getDevice(0, &device) == 0 && ANeuralNetworksDevice_getName(device, &name) == 0 &&
              !strcmp(name, "nnapi-reference"));
    const uint32_t in[] = {0, 1, 2}, result[] = {3}, wrong[] = {9};
    ANeuralNetworksModel_create(&model);
    for (int i = 0; i < 4; ++i) ANeuralNetworksModel_addOperand(model, &count);
    bool supported = true;
    CHECK("NNAPI: a model, which no device takes",
          ANeuralNetworksModel_addOperation(model, 0, 3, in, 1, wrong) == 4 &&
              ANeuralNetworksModel_addOperation(model, 0, 3, in, 1, result) == 0 &&
              ANeuralNetworksModel_identifyInputsAndOutputs(model, 2, in, 1, result) == 0 &&
              ANeuralNetworksCompilation_create(model, &compilation) == 6 && ANeuralNetworksModel_finish(model) == 0 &&
              ANeuralNetworksModel_getSupportedOperationsForDevices(model, (const void* const*)&device, 1, &supported) ==
                  0 &&
              !supported && ANeuralNetworksCompilation_create(model, &compilation) == 0 &&
              ANeuralNetworksCompilation_finish(compilation) == 5);
    ANeuralNetworksCompilation_free(compilation);
    ANeuralNetworksModel_free(model);
}
