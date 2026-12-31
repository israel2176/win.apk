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
#include <string>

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

// ---- the permission store, which an app's process may not reach (paths.cpp, refused_to_app) ----

// One name of a host path as Windows opens it, which is its first characters: without the final
// dots and spaces Win32 drops ("appops." and "appops " are "appops"), and without a stream's name
// ("appops::$INDEX_ALLOCATION" is the directory "appops" itself). "." and ".." and a drive ("C:")
// stay. How many characters that is.
inline size_t opened_name_length(const wchar_t* name, size_t len) {
    if (len == 0 || (len == 1 && name[0] == L'.') || (len == 2 && name[0] == L'.' && name[1] == L'.')) return len;
    if (!(len == 2 && name[1] == L':')) {
        for (size_t i = 0; i < len; ++i) {
            if (name[i] == L':') {
                len = i;
                break;
            }
        }
    }
    while (len > 0 && (name[len - 1] == L'.' || name[len - 1] == L' ')) --len;
    return len;
}

// A host path with each name as Windows opens it, '\' between them and no "." or empty name: two
// spellings of one path compare equal. The separators it starts with stay (a UNC path's two).
inline std::wstring opened_path(const std::wstring& path) {
    std::wstring out;
    size_t i = 0;
    for (; i < path.size() && path_separator(path[i]); ++i) out += L'\\';
    bool first = true;
    while (i < path.size()) {
        size_t end = i;
        while (end < path.size() && !path_separator(path[end])) ++end;
        const std::wstring name(path.c_str() + i, opened_name_length(path.c_str() + i, end - i));
        if (!name.empty() && name != L".") {
            if (!first) out += L'\\';
            out += name;
            first = false;
        }
        i = end + 1;
    }
    return out;
}

// Whether a name of `path` may be `name` (ASCII, lower case) to a file system that ignores case:
// the test every path pays, so that all but those cost nothing more. U+017F, the long s, counts
// as 's': it is the one character outside ASCII whose upper case is a letter of ASCII's that a
// name here has, and a volume's case table may hold it.
inline bool may_name(const std::wstring& path, const wchar_t* name) {
    size_t want = 0;
    while (name[want]) ++want;
    for (size_t i = 0; i < path.size();) {
        size_t end = i;
        while (end < path.size() && !path_separator(path[end])) ++end;
        if (end - i >= want && opened_name_length(path.c_str() + i, end - i) == want) {
            bool same = true;
            for (size_t k = 0; same && k < want; ++k) {
                wchar_t c = path[i + k];
                if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
                if (c == 0x017F) c = L's';
                same = c == name[k];
            }
            if (same) return true;
        }
        i = end + 1;
    }
    return false;
}

// paths.cpp: whether `host_file` is in the permission store of this process's app, which the app
// may not reach. False in a process that runs no app (the system broker, --gms, an install).
bool refused_to_app(const std::wstring& host_file);

}  // namespace winapk
