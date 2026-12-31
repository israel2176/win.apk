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

// The path meant_drive_path leaves of `p` in a process whose working directory is `cwd`, by that name only.
std::string meant(const char* p, const char* cwd) {
    const size_t at = winapk::meant_drive_path(p, std::strlen(p), [cwd](const char* prefix, size_t n) {
        return std::string(prefix, n) == cwd;
    });
    return p + at;
}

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

    std::printf("a host path joined onto \"/\" or the working directory\n");
    check("onto the root", meant("/C:\\data\\x.db", "C:\\cwd") == "C:\\data\\x.db");
    check("onto a backslash", meant("\\C:\\data\\x.db", "C:\\cwd") == "C:\\data\\x.db");
    check("onto the working directory", meant("C:\\cwd/C:\\data\\x.db", "C:\\cwd") == "C:\\data\\x.db");
    check("onto the shim's getcwd", meant("/C:/cwd/D:\\data\\x.db", "/C:/cwd") == "D:\\data\\x.db");
    check("onto an Android working directory", meant("/data/user/0/app/C:/x", "/data/user/0/app") == "C:/x");
    check("a plain host path", meant("C:\\data\\x.db", "C:\\cwd") == "C:\\data\\x.db");
    check("a plain Android path", meant("/data/user/0/app/files", "/") == "/data/user/0/app/files");
    // Not a join: the text before is neither. The name stays a name of that directory.
    check("under another directory", meant("C:\\other/C:\\data\\x.db", "C:\\cwd") == "C:\\other/C:\\data\\x.db");
    check("below the working directory", meant("C:\\cwd\\sub/C:\\x", "C:\\cwd") == "C:\\cwd\\sub/C:\\x");
    check("a zip entry in an app's directory",
          meant("/data/user/0/app/files/out/C:/Users/x", "C:\\cwd") == "/data/user/0/app/files/out/C:/Users/x");
    check("a relative path", meant("dir/C:/Users/x", "C:\\cwd") == "dir/C:/Users/x");
    // A rooted host path with a drive-like name further in is still that host path.
    check("the root's join with a name inside", meant("/C:/cwd/sub/D:/x", "C:\\cwd") == "C:/cwd/sub/D:/x");
    check("no separator after the colon",
          meant("/C:", "C:\\cwd") == "/C:" && meant("C:\\cwd/C:x", "C:\\cwd") == "C:\\cwd/C:x");

    std::printf("the permission store's name in a path\n");
    using winapk::may_name;
    using winapk::opened_path;
    check("named", may_name(L"C:\\data\\appops\\app-ops.json", L"appops") && may_name(L"appops", L"appops"));
    check("either slash, any case",
          may_name(L"C:/data/APPops/x", L"appops") && may_name(L"/data/../AppOps", L"appops"));
    check("a final dot or space",
          may_name(L"C:\\data\\appops.\\x", L"appops") && may_name(L"C:\\data\\appops . \\x", L"appops"));
    check("a stream of the folder", may_name(L"C:\\data\\appops::$INDEX_ALLOCATION\\x", L"appops"));
    check("the long s", may_name(L"C:\\data\\appop\x017F\\x", L"appops"));
    check("not a longer or shorter name",
          !may_name(L"C:\\data\\appops2\\x", L"appops") && !may_name(L"C:\\data\\appop\\x", L"appops") &&
              !may_name(L"C:\\data\\my-appops\\x", L"appops") && !may_name(L"C:\\data\\app-ops.json", L"appops"));
    check("not an app's ordinary paths",
          !may_name(L"C:\\Users\\x\\AppData\\Local\\Win.apk\\android\\data\\data\\app\\files", L"appops") &&
              !may_name(L"", L"appops") && !may_name(L"\\\\", L"appops"));

    std::printf("a host path as Windows opens it\n");
    check("separators and case kept", opened_path(L"C:/Data\\\\x/") == L"C:\\Data\\x");
    check("final dots and spaces", opened_path(L"C:\\data\\appops. \\key.pub.") == L"C:\\data\\appops\\key.pub");
    check("streams",
          opened_path(L"C:\\data\\appops::$INDEX_ALLOCATION\\key.pub::$DATA") == L"C:\\data\\appops\\key.pub");
    check("the drive keeps its colon", opened_path(L"c:\\x") == L"c:\\x" && opened_path(L"C:") == L"C:");
    check("dot dropped, dot dot kept", opened_path(L"C:\\a\\.\\..\\b") == L"C:\\a\\..\\b");
    check("UNC", opened_path(L"\\\\server\\share\\x.") == L"\\\\server\\share\\x");
    check("empty", opened_path(L"").empty());

    std::printf(g_failures ? "%d FAILED\n" : "ALL PASSED\n", g_failures);
    return g_failures;
}
