// OnDemandStubFixture.c -- stands in for winapk-guest-stub.dll in
// OnDemandNativeLoadTest, which runs on a plain JVM: the real stub hands its
// ELF to winapk-runtime.exe's guest linker, which java.exe does not have.
// The test copies macapk-translator.exe next to this DLL, so the real
// translator makes every stub, .source sidecar included, as a copy of it.
//
// JNI_OnLoad counts the loads of ALL copies in a system property (each copy is
// its own module with its own statics), so the test can tell one module per
// ELF from two. OnDemandGuest.ping() resolves only through a library that is
// registered with the guest class's own loader. The test also loads this DLL
// itself, for com.macapk.loader.NativeLog.print, which winapk-runtime.exe
// provides in a real run: it prints each line and keeps the loader's
// stub-making lines in another property for the test to check, and for a
// thread that calls findLibrary with no Java frame under it.
//
//   clang -shared -O2 -I"$JAVA_HOME/include" -I"$JAVA_HOME/include/win32" \
//         -o winapk-guest-stub.dll windows/test/java/OnDemandStubFixture.c

#include <jni.h>
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// System.setProperty(key, System.getProperty(key, "") + line + "\n").
static void append_property(JNIEnv* env, const char* key_utf, jstring line) {
    jclass sys = (*env)->FindClass(env, "java/lang/System");
    jclass str = (*env)->FindClass(env, "java/lang/String");
    jmethodID get = (*env)->GetStaticMethodID(env, sys, "getProperty",
                                              "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    jmethodID set = (*env)->GetStaticMethodID(env, sys, "setProperty",
                                              "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    jmethodID concat = (*env)->GetMethodID(env, str, "concat", "(Ljava/lang/String;)Ljava/lang/String;");
    if (!get || !set || !concat) return;
    jstring key = (*env)->NewStringUTF(env, key_utf);
    jobject old = (*env)->CallStaticObjectMethod(env, sys, get, key, (*env)->NewStringUTF(env, ""));
    jobject with = (*env)->CallObjectMethod(env, old, concat, line);
    jobject done = (*env)->CallObjectMethod(env, with, concat, (*env)->NewStringUTF(env, "\n"));
    (*env)->CallStaticObjectMethod(env, sys, set, key, done);
}

JNIEXPORT void JNICALL Java_com_macapk_loader_NativeLog_print(JNIEnv* env, jclass cls, jint level, jstring tag,
                                                              jstring msg) {
    (void)cls;
    const char* t = tag ? (*env)->GetStringUTFChars(env, tag, NULL) : NULL;
    const char* m = msg ? (*env)->GetStringUTFChars(env, msg, NULL) : NULL;
    fprintf(stderr, "[%d] %s: %s\n", (int)level, t ? t : "", m ? m : "");
    fflush(stderr);
    int keep = m && (strncmp(m, "on-demand native:", 17) == 0 || strncmp(m, "running translator:", 19) == 0);
    if (t) (*env)->ReleaseStringUTFChars(env, tag, t);
    if (m) (*env)->ReleaseStringUTFChars(env, msg, m);
    if (keep) append_property(env, "ondemand.fixture.log", msg);
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* reserved) {
    (void)reserved;
    JNIEnv* env;
    if ((*vm)->GetEnv(vm, (void**)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass sys = (*env)->FindClass(env, "java/lang/System");
    jmethodID get = (*env)->GetStaticMethodID(env, sys, "getProperty",
                                              "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    jmethodID set = (*env)->GetStaticMethodID(env, sys, "setProperty",
                                              "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    if (!get || !set) return JNI_ERR;
    jstring key = (*env)->NewStringUTF(env, "ondemand.fixture.loads");
    jstring old = (jstring)(*env)->CallStaticObjectMethod(env, sys, get, key, (*env)->NewStringUTF(env, "0"));
    const char* text = (*env)->GetStringUTFChars(env, old, NULL);
    char next[16];
    snprintf(next, sizeof next, "%d", atoi(text) + 1);
    (*env)->ReleaseStringUTFChars(env, old, text);
    (*env)->CallStaticObjectMethod(env, sys, set, key, (*env)->NewStringUTF(env, next));
    return JNI_VERSION_1_6;
}

JNIEXPORT jint JNICALL Java_OnDemandGuest_ping(JNIEnv* env, jclass cls) {
    (void)env;
    (void)cls;
    return 73;
}

typedef struct {
    JavaVM* vm;
    jobject loader, name, answer;  // global references
} FindLibraryCall;

static DWORD WINAPI find_library_thread(void* arg) {
    FindLibraryCall* call = arg;
    JNIEnv* env;
    if ((*call->vm)->AttachCurrentThread(call->vm, (void**)&env, NULL) != JNI_OK) return 1;
    jmethodID find = (*env)->GetMethodID(env, (*env)->GetObjectClass(env, call->loader), "findLibrary",
                                         "(Ljava/lang/String;)Ljava/lang/String;");
    jobject answer = find ? (*env)->CallObjectMethod(env, call->loader, find, call->name) : NULL;
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
    } else if (answer) {
        call->answer = (*env)->NewGlobalRef(env, answer);
    }
    (*call->vm)->DetachCurrentThread(call->vm);
    return 0;
}

JNIEXPORT jstring JNICALL Java_OnDemandNativeLoadTest_findLibraryOnNativeThread(JNIEnv* env, jclass cls,
                                                                              jobject loader, jstring name) {
    (void)cls;
    FindLibraryCall call = {0};
    (*env)->GetJavaVM(env, &call.vm);
    call.loader = (*env)->NewGlobalRef(env, loader);
    call.name = (*env)->NewGlobalRef(env, name);
    HANDLE thread = CreateThread(NULL, 0, find_library_thread, &call, 0, NULL);
    if (!thread) return NULL;
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return (jstring)call.answer;
}
