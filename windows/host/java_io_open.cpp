// java_io_open.cpp -- java.io's file opens share deletion, as files on Android do.
//
// On Linux an open file can be renamed or deleted: the name goes, the open
// descriptor keeps the file. Android code relies on it, the write-a-pending-
// file-then-rename-it pattern above all, which often renames while the stream
// that wrote the file is still open (closed by a finally or a try-with-
// resources around the rename). Windows allows a rename or delete only when
// every open handle of the file was opened with FILE_SHARE_DELETE, and the
// JDK opens FileInputStream, FileOutputStream and RandomAccessFile without it
// (io_util_md.c winFileHandleOpen shares read and write only). Google Play
// services' Chimera module config failed "to rename pending to live config
// file" hundreds of times a run that way, its live file never written.
//
// The host binds the three classes' open0 to the same open with
// FILE_SHARE_DELETE added: everything else (the access, the disposition, the
// write-through and delete-on-close flags, the \\?\ form of a long path, the
// FileNotFoundException and its "<path> (<reason>)" message, the descriptor's
// handle and append fields) is the JDK's. java.nio's channels already share
// deletion (sun.nio.fs.WindowsChannelFactory), so java.io now matches them.

#include "java_io_open.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "winapk/android_paths.h"
#include "winapk/guest_abi.h"
#include "winapk/mini_bionic.h"
#include "../src/bionic/bionic_internal.h"  // fd_object

namespace {

// java.io.RandomAccessFile's mode bits.
constexpr jint kRafReadOnly = 1;
constexpr jint kRafReadWrite = 2;
constexpr jint kRafSync = 4;
constexpr jint kRafDsync = 8;
constexpr jint kRafTemporary = 16;

jfieldID g_fis_fd = nullptr;
jfieldID g_fos_fd = nullptr;
jfieldID g_raf_fd = nullptr;
jfieldID g_fd_handle = nullptr;
jfieldID g_fd_append = nullptr;

std::wstring wide(JNIEnv* env, jstring s) {
    const jchar* c = env->GetStringChars(s, nullptr);
    if (!c) return {};
    std::wstring w(reinterpret_cast<const wchar_t*>(c), static_cast<size_t>(env->GetStringLength(s)));
    env->ReleaseStringChars(s, c);
    return w;
}

// The host file a path names: an Android path ("/data/user/0/<package>/x",
// one leading '/') is the file the guest shim's table maps it to (paths.cpp);
// anything else is a host path already. Which of the two a path is, is
// android_paths.h's rule, the table's own.
winapk::host::AndroidPathMapper g_path_mapper = nullptr;

std::wstring host_of(const std::wstring& p) {
    if (!g_path_mapper) return p;
    if (!winapk::android_path_text(p.c_str(), p.size())) {
        // "/C:/x", a file URL's path, is the drive path.
        return p.size() > 1 && p[0] == L'/' && winapk::drive_path_at(p.c_str() + 1, p.size() - 1) ? p.substr(1) : p;
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, p.c_str(), static_cast<int>(p.size()), nullptr, 0, nullptr, nullptr);
    std::string u(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, p.c_str(), static_cast<int>(p.size()), &u[0], n, nullptr, nullptr);
    return g_path_mapper(u.c_str());
}

// jdk.internal.util.WinApkPaths.host0(String), Win.apk's java.base overlay:
// the host file an Android path names, for java.io.File's and java.nio's calls.
jstring JNICALL winapk_host_path(JNIEnv* env, jclass, jstring path) {
    if (!path) return nullptr;
    const std::wstring h = host_of(wide(env, path));
    return env->NewString(reinterpret_cast<const jchar*>(h.c_str()), static_cast<jsize>(h.size()));
}

// jdk.internal.util.WinApkPaths.refused0(String): whether the file a path names is one an app's
// process may not change (the permission store, paths.cpp). java.io's opens ask below; File's
// and java.nio's calls that make, change, move or delete a file ask through this, so that the
// store is no more writable by Files.write or File.delete than by a FileOutputStream.
jboolean JNICALL winapk_refused(JNIEnv* env, jclass, jstring path) {
    return path && winapk::refused_to_app(host_of(wide(env, path))) ? JNI_TRUE : JNI_FALSE;
}

// The JDK's pathToNTPath: a path near the Win32 limit is opened by the long-path
// (\\?\) form of its full path; a shorter one as given.
std::wstring win32_path(const std::wstring& p) {
    if (p.size() < MAX_PATH - 12) return p;
    const DWORD n = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (n == 0) return p;
    std::wstring full(n, L'\0');
    const DWORD m = GetFullPathNameW(p.c_str(), n, &full[0], nullptr);
    if (m == 0 || m >= n) return p;
    full.resize(m);
    if (full.rfind(L"\\\\?\\", 0) == 0) return full;
    if (full.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + full.substr(2);
    return L"\\\\?\\" + full;
}

// The JDK's getLastErrorString: the system's message, without its final
// period and line break.
std::wstring error_text(DWORD error) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                       FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, error, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring s = n && buf ? std::wstring(buf, n) : L"error " + std::to_wstring(error);
    if (buf) LocalFree(buf);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
    if (!s.empty() && s.back() == L'.') s.pop_back();
    return s;
}

void throw_not_found(JNIEnv* env, const std::wstring& path, DWORD error) {
    const std::wstring msg = path + L" (" + error_text(error) + L")";
    jclass cls = env->FindClass("java/io/FileNotFoundException");
    jmethodID ctor = cls ? env->GetMethodID(cls, "<init>", "(Ljava/lang/String;)V") : nullptr;
    jstring jmsg = env->NewString(reinterpret_cast<const jchar*>(msg.c_str()), static_cast<jsize>(msg.size()));
    if (!ctor || !jmsg) return;  // an exception is pending already
    if (auto* e = static_cast<jthrowable>(env->NewObject(cls, ctor, jmsg))) env->Throw(e);
}

// Windows does not truncate a file while a view of it is mapped; Linux does. java.nio unmaps a
// MappedByteBuffer only when it is collected, so an app that reads a file through a mapping and then writes
// the file anew (blankj's CacheDiskUtils) finds a buffer nobody holds any more in its way. The buffers no
// longer in use are collected and the open tried again, as FileChannelImpl.map does when it runs out of
// address space. A mapping still in use keeps the error.
HANDLE open_after_unmapping(JNIEnv* env, const std::wstring& path, DWORD access, DWORD disposition, DWORD flags) {
    jclass system = env->FindClass("java/lang/System");
    jmethodID gc = system ? env->GetStaticMethodID(system, "gc", "()V") : nullptr;
    if (gc) env->CallStaticVoidMethod(system, gc);
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (system) env->DeleteLocalRef(system);
    HANDLE h = INVALID_HANDLE_VALUE;
    DWORD error = ERROR_USER_MAPPED_FILE;
    // The collected buffers are unmapped by the reference handler's thread, just after.
    for (DWORD wait = 1; wait <= 64 && error == ERROR_USER_MAPPED_FILE; wait *= 2) {
        Sleep(wait);
        h = CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        disposition, flags, nullptr);
        error = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    }
    SetLastError(error);
    return h;
}

void open_file(JNIEnv* env, jobject self, jfieldID fd_field, jstring path, DWORD access, DWORD disposition,
               DWORD flags, bool append) {
    if (!path) {
        jclass npe = env->FindClass("java/lang/NullPointerException");
        if (npe) env->ThrowNew(npe, nullptr);
        return;
    }
    const std::wstring p = wide(env, path);
    const std::wstring host = host_of(p);
    // The permission store by its host path: the runtime's own Java reads it in an app's process
    // (SpecialAccessStore), and only the launcher writes it. A write from here is the app's, and
    // is refused as a device refuses a file of another uid's (EACCES). By an Android path the
    // store is not there at all (paths.cpp), for a read as well. File's and java.nio's own
    // calls are refused the same way in the java.base overlay (winapk_refused).
    if (((access & GENERIC_WRITE) || (flags & FILE_FLAG_DELETE_ON_CLOSE)) && winapk::refused_to_app(host)) {
        throw_not_found(env, p, ERROR_ACCESS_DENIED);
        return;
    }
    const std::wstring file = win32_path(host);
    HANDLE h = CreateFileW(file.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           disposition, flags, nullptr);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_USER_MAPPED_FILE) {
        h = open_after_unmapping(env, file, access, disposition, flags);
    }
    if (h == INVALID_HANDLE_VALUE) {
        throw_not_found(env, p, GetLastError());
        return;
    }
    jobject fdo = env->GetObjectField(self, fd_field);
    if (!fdo) {
        CloseHandle(h);
        return;
    }
    env->SetLongField(fdo, g_fd_handle, static_cast<jlong>(reinterpret_cast<intptr_t>(h)));
    env->SetBooleanField(fdo, g_fd_append, append ? JNI_TRUE : JNI_FALSE);
}

// FileInputStream.open0(String): O_RDONLY.
void JNICALL fis_open(JNIEnv* env, jobject self, jstring path) {
    open_file(env, self, g_fis_fd, path, GENERIC_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, false);
}

// FileOutputStream.open0(String, boolean append): O_WRONLY | O_CREAT and
// O_APPEND or O_TRUNC; O_TRUNC wins over O_CREAT, as in the JDK.
void JNICALL fos_open(JNIEnv* env, jobject self, jstring path, jboolean append) {
    open_file(env, self, g_fos_fd, path, GENERIC_WRITE, append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
              append);
}

// RandomAccessFile.open0(String, int mode): "r" is O_RDONLY; "rw", "rws" and
// "rwd" O_RDWR | O_CREAT, the last two writing through.
void JNICALL raf_open(JNIEnv* env, jobject self, jstring path, jint mode) {
    DWORD access = GENERIC_READ, disposition = OPEN_EXISTING, flags = FILE_ATTRIBUTE_NORMAL;
    if (!(mode & kRafReadOnly) && (mode & kRafReadWrite)) {
        access = GENERIC_READ | GENERIC_WRITE;
        disposition = OPEN_ALWAYS;
        if (mode & (kRafSync | kRafDsync)) flags = FILE_FLAG_WRITE_THROUGH;
    }
    if (mode & kRafTemporary) flags |= FILE_FLAG_DELETE_ON_CLOSE;
    open_file(env, self, g_raf_fd, path, access, disposition, flags, false);
}

// A stream on a descriptor of the shim's that is no file: new FileInputStream(Os.pipe()[0]), a socket's.
// Such a FileDescriptor has the number and no handle (NativeOs.wrap), and the JDK's streams on Windows know
// only handles. These read and write by the number, as Android's do; every other stream's calls go to the
// JDK's own functions, which they took the place of.
jfieldID g_fd_fd = nullptr;
jfieldID g_fis_closed = nullptr;
jfieldID g_fos_closed = nullptr;

struct JdkStreams {
    jint(JNICALL* read)(JNIEnv*, jobject);
    jint(JNICALL* read_bytes)(JNIEnv*, jobject, jbyteArray, jint, jint);
    jint(JNICALL* available)(JNIEnv*, jobject);
    jlong(JNICALL* length)(JNIEnv*, jobject);
    jlong(JNICALL* position)(JNIEnv*, jobject);
    jlong(JNICALL* skip)(JNIEnv*, jobject, jlong);
    void(JNICALL* write)(JNIEnv*, jobject, jint, jboolean);
    void(JNICALL* write_bytes)(JNIEnv*, jobject, jbyteArray, jint, jint, jboolean);
} g_jdk;

// The number of the stream's descriptor when it is such a one, else -1.
int shim_fd(JNIEnv* env, jobject stream, jfieldID fd_field, jfieldID closed) {
    jobject fdo = env->GetObjectField(stream, fd_field);
    if (!fdo) return -1;
    const bool handle = env->GetLongField(fdo, g_fd_handle) != -1;
    const jint fd = handle ? -1 : env->GetIntField(fdo, g_fd_fd);
    env->DeleteLocalRef(fdo);
    return fd >= 0 && !env->GetBooleanField(stream, closed) && winapk::bionic::fd_object(fd) ? fd : -1;
}

template <typename F>
F shim(const char* name) {
    return reinterpret_cast<F>(winapk::mini_bionic_resolve(name));
}

// Android's text for a failed read or write, ErrnoException's, with the names of what a pipe or a socket
// fails with: "write failed: EPIPE (Broken pipe)".
void throw_errno(JNIEnv* env, const char* call) {
    const int error = *winapk::bionic::guest_errno();
    const char* name = error == 32    ? "EPIPE"
                       : error == 11  ? "EAGAIN"
                       : error == 9   ? "EBADF"
                       : error == 22  ? "EINVAL"
                       : error == 104 ? "ECONNRESET"
                       : error == 107 ? "ENOTCONN"
                                      : nullptr;
    static const auto text = shim<const char*(WINAPK_GUEST_ABI*)(int)>("strerror");
    jclass io = env->FindClass("java/io/IOException");
    const std::string why = name ? std::string(name) + " (" + text(error) + ")" : text(error);
    if (io) env->ThrowNew(io, (std::string(call) + " failed: " + why).c_str());
}

jint read_shim(JNIEnv* env, int fd, void* buf, size_t n) {
    static const auto read = shim<int64_t(WINAPK_GUEST_ABI*)(int, void*, size_t)>("read");
    int64_t r;
    do {
        r = read(fd, buf, n);
    } while (r < 0 && *winapk::bionic::guest_errno() == 4);  // EINTR
    if (r < 0) throw_errno(env, "read");
    return static_cast<jint>(r);
}
void write_shim(JNIEnv* env, int fd, const char* buf, size_t n) {
    static const auto write = shim<int64_t(WINAPK_GUEST_ABI*)(int, const void*, size_t)>("write");
    while (n > 0) {
        const int64_t r = write(fd, buf, n);
        if (r < 0) {
            if (*winapk::bionic::guest_errno() == 4) continue;  // EINTR
            return throw_errno(env, "write");
        }
        buf += r;
        n -= static_cast<size_t>(r);
    }
}

jint JNICALL fis_read(JNIEnv* env, jobject self) {
    const int fd = shim_fd(env, self, g_fis_fd, g_fis_closed);
    if (fd < 0) return g_jdk.read(env, self);
    unsigned char c = 0;
    return read_shim(env, fd, &c, 1) == 1 ? c : -1;
}
jint JNICALL fis_read_bytes(JNIEnv* env, jobject self, jbyteArray bytes, jint off, jint len) {
    const int fd = bytes && off >= 0 && len > 0 && len <= env->GetArrayLength(bytes) - off
                       ? shim_fd(env, self, g_fis_fd, g_fis_closed)
                       : -1;
    if (fd < 0) return g_jdk.read_bytes(env, self, bytes, off, len);
    std::string buf(static_cast<size_t>(std::min<jint>(len, 64 * 1024)), '\0');
    const jint n = read_shim(env, fd, &buf[0], buf.size());
    if (n <= 0) return -1;
    env->SetByteArrayRegion(bytes, off, n, reinterpret_cast<const jbyte*>(buf.data()));
    return n;
}
jint JNICALL fis_available(JNIEnv* env, jobject self) {
    const int fd = shim_fd(env, self, g_fis_fd, g_fis_closed);
    if (fd < 0) return g_jdk.available(env, self);
    static const auto ioctl = shim<int(WINAPK_GUEST_ABI*)(int, int, void*)>("ioctl");
    int n = 0;
    return ioctl(fd, 0x541b, &n) == 0 ? n : 0;  // FIONREAD; an object without one has nothing to count
}
// Neither has a length or a position: 0 of 0, with which readAllBytes and transferTo read to the end.
jlong JNICALL fis_length(JNIEnv* env, jobject self) {
    return shim_fd(env, self, g_fis_fd, g_fis_closed) < 0 ? g_jdk.length(env, self) : 0;
}
jlong JNICALL fis_position(JNIEnv* env, jobject self) {
    return shim_fd(env, self, g_fis_fd, g_fis_closed) < 0 ? g_jdk.position(env, self) : 0;
}
// Read and dropped: there is nothing to seek in.
jlong JNICALL fis_skip(JNIEnv* env, jobject self, jlong count) {
    const int fd = shim_fd(env, self, g_fis_fd, g_fis_closed);
    if (fd < 0) return g_jdk.skip(env, self, count);
    char buf[4096];
    jlong done = 0;
    while (done < count) {
        const jint n = read_shim(env, fd, buf, static_cast<size_t>(std::min<jlong>(count - done, sizeof(buf))));
        if (n <= 0) break;
        done += n;
    }
    return done;
}
void JNICALL fos_write(JNIEnv* env, jobject self, jint byte, jboolean append) {
    const int fd = shim_fd(env, self, g_fos_fd, g_fos_closed);
    if (fd < 0) return g_jdk.write(env, self, byte, append);
    const char c = static_cast<char>(byte);
    write_shim(env, fd, &c, 1);
}
void JNICALL fos_write_bytes(JNIEnv* env, jobject self, jbyteArray bytes, jint off, jint len, jboolean append) {
    const int fd = bytes && off >= 0 && len > 0 && len <= env->GetArrayLength(bytes) - off
                       ? shim_fd(env, self, g_fos_fd, g_fos_closed)
                       : -1;
    if (fd < 0) return g_jdk.write_bytes(env, self, bytes, off, len, append);
    std::string buf(static_cast<size_t>(len), '\0');
    env->GetByteArrayRegion(bytes, off, len, reinterpret_cast<jbyte*>(&buf[0]));
    write_shim(env, fd, buf.data(), buf.size());
}

template <typename F>
bool jdk_function(F* f, const char* name) {
    const HMODULE java = GetModuleHandleW(L"java.dll");
    *f = java ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(java, name))) : nullptr;
    return *f != nullptr;
}

bool bind_streams(JNIEnv* env) {
    jclass fdc = env->FindClass("java/io/FileDescriptor");
    jclass fis = env->FindClass("java/io/FileInputStream");
    jclass fos = env->FindClass("java/io/FileOutputStream");
    if (!fdc || !fis || !fos) return false;
    if (!(g_fd_fd = env->GetFieldID(fdc, "fd", "I")) || !(g_fis_closed = env->GetFieldID(fis, "closed", "Z")) ||
        !(g_fos_closed = env->GetFieldID(fos, "closed", "Z"))) {
        return false;
    }
    if (!jdk_function(&g_jdk.read, "Java_java_io_FileInputStream_read0") ||
        !jdk_function(&g_jdk.read_bytes, "Java_java_io_FileInputStream_readBytes") ||
        !jdk_function(&g_jdk.available, "Java_java_io_FileInputStream_available0") ||
        !jdk_function(&g_jdk.length, "Java_java_io_FileInputStream_length0") ||
        !jdk_function(&g_jdk.position, "Java_java_io_FileInputStream_position0") ||
        !jdk_function(&g_jdk.skip, "Java_java_io_FileInputStream_skip0") ||
        !jdk_function(&g_jdk.write, "Java_java_io_FileOutputStream_write") ||
        !jdk_function(&g_jdk.write_bytes, "Java_java_io_FileOutputStream_writeBytes")) {
        return false;
    }
    const auto method = [](const char* name, const char* sig, auto* fn) {
        return JNINativeMethod{const_cast<char*>(name), const_cast<char*>(sig), reinterpret_cast<void*>(fn)};
    };
    const JNINativeMethod in[] = {
        method("read0", "()I", &fis_read),          method("readBytes", "([BII)I", &fis_read_bytes),
        method("available0", "()I", &fis_available), method("length0", "()J", &fis_length),
        method("position0", "()J", &fis_position),  method("skip0", "(J)J", &fis_skip),
    };
    const JNINativeMethod out[] = {
        method("write", "(IZ)V", &fos_write),
        method("writeBytes", "([BIIZ)V", &fos_write_bytes),
    };
    return env->RegisterNatives(fis, in, 6) == JNI_OK && env->RegisterNatives(fos, out, 2) == JNI_OK;
}

// java.io.WinNTFileSystem.winapkReplace(String from, String to), Win.apk's
// java.base overlay: rename(2) onto an existing file. A POSIX-semantics rename
// (Windows 10 1709 and later, NTFS) replaces the target even while another
// process has it open, as rename(2) does; MoveFileEx refuses that. 0, or the
// Windows error.
struct RenameInfoEx {
    DWORD flags;
    HANDLE root;
    DWORD length;
    wchar_t name[1];
};
constexpr int kFileRenameInfoEx = 22;  // FILE_INFO_BY_HANDLE_CLASS
constexpr DWORD kFileRenameFlagIgnoreReadOnly = 0x40;  // FILE_RENAME_FLAG_IGNORE_READONLY_ATTRIBUTE

jint JNICALL rename_replace(JNIEnv* env, jclass, jstring from, jstring to) {
    if (!from || !to) return ERROR_INVALID_PARAMETER;
    const std::wstring source = host_of(wide(env, from));
    std::wstring dst = host_of(wide(env, to));
    // Neither out of the permission store nor into it (open_file): rename(2)'s EACCES.
    if (winapk::refused_to_app(source) || winapk::refused_to_app(dst)) return ERROR_ACCESS_DENIED;
    const std::wstring src = win32_path(source);
    const DWORD n = GetFullPathNameW(dst.c_str(), 0, nullptr, nullptr);
    if (n == 0) return GetLastError();
    std::wstring full(n, L'\0');
    const DWORD m = GetFullPathNameW(dst.c_str(), n, &full[0], nullptr);
    if (m == 0 || m >= n) return GetLastError();
    full.resize(m);
    const HANDLE h = CreateFileW(src.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    const size_t bytes = sizeof(RenameInfoEx) + full.size() * sizeof(wchar_t);
    std::string buf(bytes, '\0');
    auto* info = reinterpret_cast<RenameInfoEx*>(&buf[0]);
    info->flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
    // rename(2) replaces a read-only file (a chmod without owner-write) as any other. Asked only
    // then: a Windows 10 before 1809 refuses the flag, and the whole rename with it.
    const DWORD target = GetFileAttributesW(full.c_str());
    if (target != INVALID_FILE_ATTRIBUTES && (target & FILE_ATTRIBUTE_READONLY) &&
        !(target & FILE_ATTRIBUTE_DIRECTORY)) {
        info->flags |= kFileRenameFlagIgnoreReadOnly;
    }
    info->root = nullptr;
    info->length = static_cast<DWORD>(full.size() * sizeof(wchar_t));
    std::copy(full.begin(), full.end(), info->name);
    DWORD error = 0;
    if (!SetFileInformationByHandle(h, static_cast<FILE_INFO_BY_HANDLE_CLASS>(kFileRenameInfoEx), info,
                                    static_cast<DWORD>(bytes))) {
        error = GetLastError();
    }
    CloseHandle(h);
    // Where the volume has no POSIX-semantics rename (FAT and exFAT, a network share: the user's
    // folders behind shared storage can be on any of them; Wine), the request itself is refused,
    // not this rename. The plain replacing rename then: it cannot replace a target another
    // handle holds without FILE_SHARE_DELETE, and does everything else. The overlay's own
    // fallback was Files.move on the Android path, which names no host file, so every save
    // through a temporary file failed there (androidx DataStore: "Unable to rename ... .tmp").
    if (error == ERROR_INVALID_PARAMETER || error == ERROR_INVALID_FUNCTION || error == ERROR_NOT_SUPPORTED ||
        error == ERROR_INVALID_LEVEL) {
        error = MoveFileExW(src.c_str(), win32_path(full).c_str(), MOVEFILE_REPLACE_EXISTING) ? 0 : GetLastError();
    }
    return static_cast<jint>(error);
}

bool bind(JNIEnv* env, const char* clazz, jfieldID* fd_field, const char* sig, void* fn) {
    jclass cls = env->FindClass(clazz);
    if (!cls) return false;
    *fd_field = env->GetFieldID(cls, "fd", "Ljava/io/FileDescriptor;");
    if (!*fd_field) return false;
    JNINativeMethod m{const_cast<char*>("open0"), const_cast<char*>(sig), fn};
    return env->RegisterNatives(cls, &m, 1) == JNI_OK;
}

}  // namespace

namespace winapk::host {

void java_io_set_path_mapper(AndroidPathMapper mapper) { g_path_mapper = mapper; }

bool java_io_open_init(JNIEnv* env) {
    // Android paths for java.io.File and java.nio (the overlay's WinApkPaths),
    // whatever the opens below do.
    if (jclass paths = env->FindClass("jdk/internal/util/WinApkPaths")) {
        JNINativeMethod m{const_cast<char*>("host0"), const_cast<char*>("(Ljava/lang/String;)Ljava/lang/String;"),
                          reinterpret_cast<void*>(&winapk_host_path)};
        if (env->RegisterNatives(paths, &m, 1) != JNI_OK) env->ExceptionClear();
        // On its own: an overlay without it keeps its Android paths.
        JNINativeMethod r{const_cast<char*>("refused0"), const_cast<char*>("(Ljava/lang/String;)Z"),
                          reinterpret_cast<void*>(&winapk_refused)};
        if (env->RegisterNatives(paths, &r, 1) != JNI_OK) env->ExceptionClear();
    } else {
        env->ExceptionClear();
    }
    jclass fdc = env->FindClass("java/io/FileDescriptor");
    if (fdc) {
        g_fd_handle = env->GetFieldID(fdc, "handle", "J");
        g_fd_append = env->GetFieldID(fdc, "append", "Z");
    }
    const bool ok = g_fd_handle && g_fd_append &&
                    bind(env, "java/io/FileInputStream", &g_fis_fd, "(Ljava/lang/String;)V",
                         reinterpret_cast<void*>(&fis_open)) &&
                    bind(env, "java/io/FileOutputStream", &g_fos_fd, "(Ljava/lang/String;Z)V",
                         reinterpret_cast<void*>(&fos_open)) &&
                    bind(env, "java/io/RandomAccessFile", &g_raf_fd, "(Ljava/lang/String;I)V",
                         reinterpret_cast<void*>(&raf_open));
    if (!ok) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        std::fprintf(stderr, "[win.apk] cannot bind java.io's file opens; open files cannot be renamed or deleted\n");
    }
    if (ok && !bind_streams(env)) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        std::fprintf(stderr, "[win.apk] cannot bind java.io's streams; none can read a pipe or a socket of Os's\n");
    }
    // The overlay's replacing rename, where the overlay is there (a plain JDK
    // has no such method, and its renameTo then never replaces).
    if (jclass fs = env->FindClass("java/io/WinNTFileSystem")) {
        JNINativeMethod m{const_cast<char*>("winapkReplace"), const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;)I"),
                          reinterpret_cast<void*>(&rename_replace)};
        if (env->RegisterNatives(fs, &m, 1) != JNI_OK) env->ExceptionClear();
    } else {
        env->ExceptionClear();
    }
    return ok;
}

}  // namespace winapk::host
