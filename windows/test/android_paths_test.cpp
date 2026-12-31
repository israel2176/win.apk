// android_paths_test.cpp -- winapk-android-paths-test: what a path's text says of it
// (include/winapk/android_paths.h), the rule the guest shim's table, java.io's opens and the
// java.base overlay share. No Windows call.
//
//   winapk-android-paths-test

#include <cstdio>
#include <cstring>
#include <string>

#include "../include/winapk/android_paths.h"

namespace {

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

bool android(const char* p) { return winapk::android_path_text(p, std::strlen(p)); }
bool android(const wchar_t* p) { return winapk::android_path_text(p, std::wcslen(p)); }
bool drive(const char* p) { return winapk::drive_path_at(p, std::strlen(p)); }

}  // namespace

int main() {
    std::printf("which paths are Android's\n");
    check("an app's data", android("/data/user/0/com.example.app/files"));
    check("the root", android("/"));
    check("the same in UTF-16", android(L"/sdcard/x") && !android(L"/C:/x") && !android(L"C:\\x"));
    check("empty", !android(""));
    check("relative", !android("files/x"));
    check("a drive path", !android("C:\\Users\\x") && !android("c:/users/x"));
    check("UNC", !android("//server/share/f") && !android("\\\\server\\share\\f"));
    check("a file URL's path", !android("/C:/a/b.jar") && !android("/d:\\x"));
    // Names with a colon, which an Android file may have: no drive path without the separator.
    check("a name with a colon in the root", android("/a:b") && android("/C:") && android("/C:x"));
    check("no drive is a digit", android("/1:/x"));
    check("a colon further in", android("/sdcard/C:/Users"));

    std::printf("where a drive path starts\n");
    check("letter, colon, separator", drive("C:\\x") && drive("z:/") && drive("C:\\"));
    check("not without the separator", !drive("C:") && !drive("C:x") && !drive(""));
    check("not another character", !drive("1:/x") && !drive("::/x") && !drive("\xD7\x90:/x"));

    std::printf(g_failures ? "%d FAILED\n" : "ALL PASSED\n", g_failures);
    return g_failures;
}
