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

}  // namespace winapk
