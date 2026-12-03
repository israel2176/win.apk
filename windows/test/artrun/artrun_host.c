// artrun_host.c -- the two host natives an ART run-test reaches on a plain JVM (run.sh): the log
// line (dropped) and the end of the process, which the converter sends System.exit to
// (com.macapk.loader.MacApkProcessExit).
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>

JNIEXPORT void JNICALL Java_com_macapk_loader_NativeLog_print(JNIEnv* env, jclass c, jint level, jstring tag,
                                                              jstring msg) {
    (void)env, (void)c, (void)level, (void)tag, (void)msg;
}

JNIEXPORT void JNICALL Java_com_macapk_loader_NativeCocoa_exitProcess(JNIEnv* env, jclass c, jint code,
                                                                      jstring why) {
    (void)env, (void)c, (void)why;
    fflush(stdout);
    fflush(stderr);
    _Exit(code);
}
