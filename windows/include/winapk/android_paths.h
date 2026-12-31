// android_paths.h -- what a path's text says of it, for everything that maps paths.
//
// An app names files by Android's absolute paths ("/data/user/0/<package>/x") and by
// the host paths the runtime hands it ("C:\...\android\data\data\<name>\x"). The guest
// shim's table (src/bionic/paths.cpp), java.io's opens (host/java_io_open.cpp) and the
// java.base overlay (jdk.internal.util.WinApkPaths, which states the same rule in Java)
// must take every path for the same kind, or a name one of them maps is a drive path
// to another. The rule is here, with no Windows call, so that
// test/android_paths_test.cpp runs it on any machine.

#pragma once

#include <cstddef>

namespace winapk {

template <typename Char>
constexpr bool path_separator(Char c) {
    return c == '/' || c == '\\';
}

// Whether a host drive path starts at `p`: a letter, ':' and a separator ("C:\x", "c:/x").
// "C:" alone and "C:x" are not: after a separator they are a name with a colon, which an
// Android file may have, and no code hands out a drive-relative path.
template <typename Char>
constexpr bool drive_path_at(const Char* p, size_t len) {
    return len >= 3 && p[1] == ':' && path_separator(p[2]) &&
           ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z'));
}

// Whether `p` is an Android absolute path: one leading '/'. "//host/share" is UNC, and
// "/C:/x" (a file URL's path, the shim's getcwd) is the drive path "C:/x".
template <typename Char>
constexpr bool android_path_text(const Char* p, size_t len) {
    return len >= 1 && p[0] == '/' && !(len > 1 && p[1] == '/') && !drive_path_at(p + 1, len - 1);
}

// Guest code that knows no drive letters takes the host paths Java hands it ("C:\...") for
// relative ones and joins them onto "/" or its working directory: SQLite's
// unixFullPathname yields "/C:\data\x.db" or "<getcwd()>/C:\data\x.db". Where the host
// path that was meant starts in `p`, or 0 when `p` is not such a join: the text before it
// must be exactly one separator, or the working directory and one (`is_cwd(p, n)`: whether
// the first `n` characters of `p` name it). Anywhere else "X:" is a name: a path an app
// builds from a directory of its own and a name it was given ("<dir>/C:/Users/...", a zip
// entry's) stays in that directory, as on Android, whatever the name looks like.
template <typename IsCwd>
size_t meant_drive_path(const char* p, size_t len, IsCwd&& is_cwd) {
    for (size_t i = len; i-- > 1;) {
        if (!path_separator(p[i - 1]) || !drive_path_at(p + i, len - i)) continue;
        if (i == 1 || is_cwd(p, i - 1)) return i;
    }
    return 0;
}

}  // namespace winapk
