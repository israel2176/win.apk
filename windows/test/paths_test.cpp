// paths_test.cpp -- winapk-paths-test: the guest path mapper (src/bionic/paths.cpp,
// winapk::android_host_path), which turns an Android path ("/data/user/0/<pkg>/x",
// "/storage/emulated/0/y") into the host file it names. This is the one table the
// Bionic shim, the framework's SQLite VFS, java.io and java.nio all go by, so a
// regression here moves every app's files. Also the names Windows forbids
// ("a|b", "name."), stored with private-use characters and listed back as they
// were, by the table alone and by the shim's own calls on real files.
//
// Exit code: the number of failed checks.

#include "winapk/mini_bionic.h"

#include "winapk/android_paths.h"
#include "winapk/linker.h"
#include "winapk/process_image.h"

#include "winapk/guest_abi.h"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <set>
#include <string>
#include <utility>

#include <windows.h>

namespace {

int g_failed = 0;

// Compare with separators folded, since the mapper keeps the '/' of the matched
// tail ("<root>\\sdcard/Download") and Windows reads either slash.
std::wstring fold(std::wstring s) {
    for (wchar_t& c : s)
        if (c == L'/') c = L'\\';
    return s;
}

void check(const char* what, const std::wstring& got, const std::wstring& want) {
    if (fold(got) == fold(want)) return;
    ++g_failed;
    std::fprintf(stderr, "FAIL %s: got \"%ls\" want \"%ls\"\n", what, got.c_str(), want.c_str());
}

std::wstring host(const char* p) { return winapk::android_host_path(p); }

// /system/fonts: one folder (bin\aosp\fonts with Noto CJK), or AospGfx's
// "<fonts.xml>|<Android's fonts>|<Windows' fonts>", where a font is the first folder's that has it.
void fonts_search() {
    winapk::set_system_fonts_dir("C:\\fonts\\");
    check("fonts.xml, one folder", host("/system/etc/fonts.xml"), L"C:\\fonts\\fonts.xml");
    check("font, one folder", host("/system/fonts/Roboto-Regular.ttf"), L"C:\\fonts\\Roboto-Regular.ttf");

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring base = std::wstring(temp) + L"winapk-fonts-test-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring android = base + L"\\android", windows = base + L"\\windows";
    CreateDirectoryW(base.c_str(), nullptr);
    CreateDirectoryW(android.c_str(), nullptr);
    CreateDirectoryW(windows.c_str(), nullptr);
    for (const std::wstring& f : {android + L"\\Roboto-Regular.ttf", windows + L"\\msyh.ttc",
                                  windows + L"\\Roboto-Regular.ttf"}) {
        CloseHandle(CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    }
    char spec[MAX_PATH * 9];
    WideCharToMultiByte(CP_UTF8, 0, (base + L"\\fonts-1.xml|" + android + L"|" + windows).c_str(), -1, spec,
                        sizeof spec, nullptr, nullptr);
    winapk::set_system_fonts_dir(spec);
    check("fonts.xml, its own file", host("/system/etc/fonts.xml"), base + L"\\fonts-1.xml");
    check("Android's font first", host("/system/fonts/Roboto-Regular.ttf"), android + L"\\Roboto-Regular.ttf");
    check("Windows' CJK font", host("/system/fonts/msyh.ttc"), windows + L"\\msyh.ttc");
    check("a font in neither", host("/system/fonts/NotoSansCJK-Regular.ttc"), android + L"\\NotoSansCJK-Regular.ttc");
    check("the folder", host("/system/fonts"), android);
    for (const std::wstring& f : {android + L"\\Roboto-Regular.ttf", windows + L"\\msyh.ttc",
                                  windows + L"\\Roboto-Regular.ttf"}) {
        DeleteFileW(f.c_str());
    }
    RemoveDirectoryW(android.c_str());
    RemoveDirectoryW(windows.c_str());
    RemoveDirectoryW(base.c_str());
    winapk::set_system_fonts_dir("");
}

// The shim's own calls on real files, under a scratch Android root in %TEMP%:
// a file whose name Windows forbids is created, found on disk under its
// private-use name, listed by its Android name (by path and by descriptor),
// opened again through the directory's descriptor, renamed and back, and removed.
struct Dirent {  // Bionic's struct dirent on x86_64
    uint64_t d_ino;
    int64_t d_off;
    uint16_t d_reclen;
    uint8_t d_type;
    char d_name[256];
};
template <typename Fn>
Fn shim(const char* name) {
    return reinterpret_cast<Fn>(winapk::mini_bionic_resolve(name));
}

void listing_round_trip() {
    const auto g_mkdir = shim<int (WINAPK_GUEST_ABI*)(const char*, unsigned)>("mkdir");
    const auto g_open = shim<int (WINAPK_GUEST_ABI*)(const char*, int, unsigned)>("open");
    const auto g_openat = shim<int (WINAPK_GUEST_ABI*)(int, const char*, int, unsigned)>("openat");
    const auto g_close = shim<int (WINAPK_GUEST_ABI*)(int)>("close");
    const auto g_unlink = shim<int (WINAPK_GUEST_ABI*)(const char*)>("unlink");
    const auto g_rename = shim<int (WINAPK_GUEST_ABI*)(const char*, const char*)>("rename");
    const auto g_access = shim<int (WINAPK_GUEST_ABI*)(const char*, int)>("access");
    const auto g_rmdir = shim<int (WINAPK_GUEST_ABI*)(const char*)>("rmdir");
    const auto g_opendir = shim<void* (WINAPK_GUEST_ABI*)(const char*)>("opendir");
    const auto g_fdopendir = shim<void* (WINAPK_GUEST_ABI*)(int)>("fdopendir");
    const auto g_readdir = shim<Dirent* (WINAPK_GUEST_ABI*)(void*)>("readdir");
    const auto g_closedir = shim<int (WINAPK_GUEST_ABI*)(void*)>("closedir");

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring scratch = std::wstring(temp) + L"winapk-paths-test-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(scratch.c_str(), nullptr);
    char utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, scratch.c_str(), -1, utf8, sizeof utf8, nullptr, nullptr);
    winapk::set_android_root(utf8);

    const char* names[] = {"a|b", "107904171429698120635||.entitystore", "name.", "name ", "a:b", "plain.txt",
                           "q?", "s*", "lt<", "gt>", "dq\"", "frc_1:2:android:3_settings.xml"};
    const auto listed_all = [&](const char* what, void* dir) {
        std::set<std::string> found;
        while (dir) {
            const Dirent* e = g_readdir(dir);
            if (!e) break;
            found.insert(e->d_name);
        }
        if (dir) g_closedir(dir);
        for (const char* name : names) {
            if (found.count(name)) continue;
            ++g_failed;
            std::fprintf(stderr, "FAIL %s: \"%s\" is not listed\n", what, name);
        }
        if (found.size() != std::size(names) + 2) {  // "." and ".."
            ++g_failed;
            std::fprintf(stderr, "FAIL %s: %zu entries listed\n", what, found.size());
        }
    };

    if (g_mkdir("/names", 0777) != 0) {
        ++g_failed;
        std::fprintf(stderr, "FAIL mkdir /names\n");
    }
    for (const char* name : names) {
        const std::string path = std::string("/names/") + name;
        const int fd = g_open(path.c_str(), 0101 /* O_WRONLY | O_CREAT */, 0600);
        if (fd < 0) {
            ++g_failed;
            std::fprintf(stderr, "FAIL create %s\n", path.c_str());
            continue;
        }
        g_close(fd);
        // The file is there under the name the mapper says, and a listing of the host directory finds it.
        if (GetFileAttributesW(host(path.c_str()).c_str()) == INVALID_FILE_ATTRIBUTES) {
            ++g_failed;
            std::fprintf(stderr, "FAIL %s: no such host file\n", path.c_str());
        }
    }
    listed_all("opendir", g_opendir("/names"));
    const int dirfd = g_open("/names", 0200000 /* O_DIRECTORY */, 0);
    for (const char* name : names) {
        const int fd = g_openat(dirfd, name, 0 /* O_RDONLY */, 0);
        if (fd < 0) {
            ++g_failed;
            std::fprintf(stderr, "FAIL openat %s\n", name);
        } else {
            g_close(fd);
        }
    }
    listed_all("fdopendir", g_fdopendir(dirfd));  // closes dirfd
    // Renamed to another forbidden name and back: both ends are mapped.
    for (const char* name : names) {
        const std::string from = std::string("/names/") + name, to = from + ":renamed?";
        if (g_rename(from.c_str(), to.c_str()) != 0 || g_access(to.c_str(), 0) != 0 || g_access(from.c_str(), 0) == 0 ||
            g_rename(to.c_str(), from.c_str()) != 0 || g_access(from.c_str(), 0) != 0) {
            ++g_failed;
            std::fprintf(stderr, "FAIL rename %s\n", name);
        }
    }
    for (const char* name : names) {
        if (g_unlink((std::string("/names/") + name).c_str()) != 0) {
            ++g_failed;
            std::fprintf(stderr, "FAIL unlink %s\n", name);
        }
    }
    if (g_rmdir("/names") != 0 || !RemoveDirectoryW(scratch.c_str())) {
        ++g_failed;
        std::fprintf(stderr, "FAIL the scratch directory is not empty after the unlinks\n");
    }
}

// /proc/self/status: the fixed part Boot writes stays, and each mapping of the
// path puts the changing lines after it from Windows' counters (VmRSS, Threads),
// once, however often the path is mapped.
void own_status() {
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring scratch = std::wstring(temp) + L"winapk-status-test-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring dir = scratch + L"\\proc\\" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(scratch.c_str(), nullptr);
    CreateDirectoryW((scratch + L"\\proc").c_str(), nullptr);
    CreateDirectoryW(dir.c_str(), nullptr);
    char utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, scratch.c_str(), -1, utf8, sizeof utf8, nullptr, nullptr);
    winapk::set_android_root(utf8);
    const std::wstring file = dir + L"\\status";
    const std::string fixed = "Name:\tcom.example.app\nUid:\t10100\t10100\t10100\t10100\n";
    auto read_all = [&]() {
        std::string text;
        if (FILE* f = _wfopen(file.c_str(), L"rb")) {
            char buf[512];
            for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
            std::fclose(f);
        }
        return text;
    };
    if (FILE* f = _wfopen(file.c_str(), L"wb")) {
        std::fwrite(fixed.data(), 1, fixed.size(), f);
        std::fclose(f);
    }
    check("status path", winapk::android_host_path("/proc/self/status"), file);
    winapk::android_host_path(("/proc/" + std::to_string(GetCurrentProcessId()) + "/status").c_str());
    const std::string text = read_all();
    const auto count = [&](const char* key) {
        size_t n = 0;
        for (size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + 1)) ++n;
        return n;
    };
    const size_t rss = text.find("\nVmRSS:\t");
    const size_t threads = text.find("\nThreads:\t");
    if (text.compare(0, fixed.size(), fixed) != 0 || rss == std::string::npos || threads == std::string::npos ||
        count("VmRSS:") != 1 || count("Threads:") != 1 || std::atoll(text.c_str() + rss + 8) <= 0 ||
        std::atoi(text.c_str() + threads + 10) < 1) {
        ++g_failed;
        std::fprintf(stderr, "FAIL /proc/self/status:\n%s\n", text.c_str());
    }
    DeleteFileW(file.c_str());
    RemoveDirectoryW(dir.c_str());
    RemoveDirectoryW((scratch + L"\\proc").c_str());
    RemoveDirectoryW(scratch.c_str());
}

// /proc/cpuinfo and /sys/devices/system/cpu/{possible,present,online}, read through the shim's own open as an
// engine reads them: one "processor" block per logical processor Windows counts, the CPUID vendor, a flags line
// with what every x86_64 processor has, and the CPU list "0-<n-1>". With WINAPK_ARM64_DEVICE set, as in an app
// whose primary ABI is arm64-v8a, the text is an arm64 kernel's: the features and the core arm64 code is told of
// (arm64::kHwcap, kMidr).
void cpu_files() {
    const auto g_open = shim<int (WINAPK_GUEST_ABI*)(const char*, int, unsigned)>("open");
    const auto g_read = shim<int64_t (WINAPK_GUEST_ABI*)(int, void*, size_t)>("read");
    const auto g_close = shim<int (WINAPK_GUEST_ABI*)(int)>("close");
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring scratch = std::wstring(temp) + L"winapk-cpu-test-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(scratch.c_str(), nullptr);
    char utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, scratch.c_str(), -1, utf8, sizeof utf8, nullptr, nullptr);
    winapk::set_android_root(utf8);
    const auto read_all = [&](const char* path) {
        std::string text;
        const int fd = g_open(path, 0 /* O_RDONLY */, 0);
        if (fd < 0) return text;
        char buf[4096];
        for (int64_t n; (n = g_read(fd, buf, sizeof buf)) > 0;) text.append(buf, static_cast<size_t>(n));
        g_close(fd);
        return text;
    };
    const DWORD cpus = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    const std::string info = read_all("/proc/cpuinfo");
    size_t blocks = 0;
    for (size_t at = info.find("processor\t: "); at != std::string::npos; at = info.find("processor\t: ", at + 1)) {
        ++blocks;
    }
    const bool arm64 = GetEnvironmentVariableA("WINAPK_ARM64_DEVICE", nullptr, 0) > 0;
    if (arm64) {
        const std::string first = "processor\t: 0\nBogoMIPS\t: 52.00\nFeatures\t: fp asimd\nCPU implementer\t: 0x41\n"
                                  "CPU architecture: 8\nCPU variant\t: 0x0\nCPU part\t: 0xd08\nCPU revision\t: 0\n\n";
        if (blocks != cpus || info.compare(0, first.size(), first) != 0 || info.size() < first.size() * cpus) {
            ++g_failed;
            std::fprintf(stderr, "FAIL arm64 /proc/cpuinfo (%zu blocks for %lu processors):\n%s\n", blocks,
                         static_cast<unsigned long>(cpus), info.c_str());
        }
    } else if (blocks != cpus || info.find("\nvendor_id\t: ") == std::string::npos ||
        info.find("\nmodel name\t: ") == std::string::npos || info.find(" sse2 ") == std::string::npos ||
        info.find(" lm ") == std::string::npos || info.find("\nsiblings\t: ") == std::string::npos ||
        info.size() < 2 || info.compare(info.size() - 2, 2, "\n\n") != 0) {
        ++g_failed;
        std::fprintf(stderr, "FAIL /proc/cpuinfo (%zu blocks for %lu processors):\n%s\n", blocks,
                     static_cast<unsigned long>(cpus), info.c_str());
    }
    const std::string list = cpus > 1 ? "0-" + std::to_string(cpus - 1) + "\n" : std::string("0\n");
    for (const char* name : {"possible", "present", "online"}) {
        const std::string path = std::string("/sys/devices/system/cpu/") + name;
        const std::string got = read_all(path.c_str());
        if (got != list) {
            ++g_failed;
            std::fprintf(stderr, "FAIL %s: \"%s\", want \"%s\"\n", path.c_str(), got.c_str(), list.c_str());
        }
    }
    for (const wchar_t* f : {L"\\proc\\cpuinfo", L"\\proc\\cpuinfo.arm64", L"\\sys\\devices\\system\\cpu\\possible",
                             L"\\sys\\devices\\system\\cpu\\present", L"\\sys\\devices\\system\\cpu\\online"}) {
        DeleteFileW((scratch + f).c_str());
    }
    for (const wchar_t* d : {L"\\sys\\devices\\system\\cpu", L"\\sys\\devices\\system", L"\\sys\\devices", L"\\sys",
                             L"\\proc", L""}) {
        RemoveDirectoryW((scratch + d).c_str());
    }
}

// The app's APKs in /proc/self/maps (stdio.cpp, set_app_code): base.apk and its
// splits, by their /data/app/... paths, over memory that holds each file, as a
// device maps them. HebDate's libo.so reads the file, takes the line of a ".apk"
// whose path holds the package, and checks that file's signing block; with no
// such line it jumps to a bad address on purpose.
void app_code_maps() {
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring scratch = std::wstring(temp) + L"winapk-maps-test-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring code = scratch + L"\\data\\app\\~~n0nce==\\com.example.app-k3y==";
    for (const std::wstring& d : {scratch, scratch + L"\\data", scratch + L"\\data\\app",
                                  scratch + L"\\data\\app\\~~n0nce==", code}) {
        CreateDirectoryW(d.c_str(), nullptr);
    }
    const std::string base_bytes = "PK\x03\x04 the base", split_bytes = "PK\x03\x04 a split";
    for (const auto& [name, bytes] : {std::pair<const wchar_t*, std::string>{L"\\base.apk", base_bytes},
                                      {L"\\split_config.arm64_v8a.apk", split_bytes}}) {
        if (FILE* f = _wfopen((code + name).c_str(), L"wb")) {
            std::fwrite(bytes.data(), 1, bytes.size(), f);
            std::fclose(f);
        }
    }
    char utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, scratch.c_str(), -1, utf8, sizeof utf8, nullptr, nullptr);
    winapk::set_android_root(utf8);
    WideCharToMultiByte(CP_UTF8, 0, (code + L"\\base.apk").c_str(), -1, utf8, sizeof utf8, nullptr, nullptr);
    winapk::set_app_code(utf8);

    const auto g_open = shim<int (WINAPK_GUEST_ABI*)(const char*, int, unsigned)>("open");
    const auto g_read = shim<int64_t (WINAPK_GUEST_ABI*)(int, void*, size_t)>("read");
    const auto g_close = shim<int (WINAPK_GUEST_ABI*)(int)>("close");
    std::string maps;
    for (int pass = 0; pass < 2; ++pass) {  // the second read lists the same mappings
        std::string text;
        const int fd = g_open("/proc/self/maps", 0, 0);
        char buf[512];
        for (int64_t n; fd >= 0 && (n = g_read(fd, buf, sizeof buf)) > 0;) text.append(buf, static_cast<size_t>(n));
        if (fd >= 0) g_close(fd);
        if (pass == 1 && text != maps) {
            ++g_failed;
            std::fprintf(stderr, "FAIL /proc/self/maps changed between two reads\n");
        }
        maps = text;
    }
    for (const auto& [path, bytes] :
         {std::pair<const char*, std::string>{"/data/app/~~n0nce==/com.example.app-k3y==/base.apk", base_bytes},
          {"/data/app/~~n0nce==/com.example.app-k3y==/split_config.arm64_v8a.apk", split_bytes}}) {
        // The line as the kernel prints it, its path read the way libo.so reads it.
        const size_t at = maps.find(std::string(path) + "\n");
        const size_t line = at == std::string::npos ? at : maps.rfind('\n', at) + 1;
        unsigned long long start = 0, end = 0;
        char perms[8] = {}, name[512] = {};
        const bool parsed = line != std::string::npos &&
                            std::sscanf(maps.c_str() + line, "%llx-%llx %7s %*s %*s %*s %511s", &start, &end, perms,
                                        name) == 4;
        if (!parsed || std::string(name) != path || std::string(perms) != "r--p" || end <= start ||
            (end & 0xfff) != 0 || std::memcmp(reinterpret_cast<const void*>(start), bytes.data(), bytes.size()) != 0) {
            ++g_failed;
            std::fprintf(stderr, "FAIL /proc/self/maps has no mapping of %s:\n%s\n", path, maps.c_str());
        }
    }
    // Left in %TEMP% when Windows refuses to delete a file a view still maps.
    DeleteFileW((code + L"\\split_config.arm64_v8a.apk").c_str());
    DeleteFileW((code + L"\\base.apk").c_str());
    RemoveDirectoryW(code.c_str());
    RemoveDirectoryW((scratch + L"\\data\\app\\~~n0nce==").c_str());
    RemoveDirectoryW((scratch + L"\\data\\app").c_str());
    RemoveDirectoryW((scratch + L"\\data").c_str());
    RemoveDirectoryW(scratch.c_str());
}
// readlink of /proc/self/fd/<n> for a synthesized /proc file (stdio.cpp, open_temp_with) answers the
// name the kernel gives it, not the Windows temporary file behind it. Appdome's libloader.so (Clalit)
// opens /proc/<pid>/maps, checks the descriptor's link and, given "C:\...\prc1A2B.tmp", read no
// line and went on to patch a page it never made writable.
void proc_fd_links() {
    using Readlinkat = int64_t(WINAPK_GUEST_ABI*)(int, const char*, char*, size_t);
    const auto g_open = shim<int (WINAPK_GUEST_ABI*)(const char*, int, unsigned)>("open");
    const auto g_close = shim<int (WINAPK_GUEST_ABI*)(int)>("close");
    const auto g_readlinkat = shim<Readlinkat>("readlinkat");
    const auto link_of = [&](int fd) {
        char target[512] = {};
        const std::string link = "/proc/self/fd/" + std::to_string(fd);
        const int64_t n = g_readlinkat(-100, link.c_str(), target, sizeof target);  // AT_FDCWD
        return n < 0 ? std::string("(error)") : std::string(target, static_cast<size_t>(n));
    };
    const std::string pid = std::to_string(GetCurrentProcessId());
    const std::string tid = std::to_string(GetCurrentThreadId());
    const std::pair<std::string, std::string> cases[] = {
        {"/proc/self/maps", "/proc/" + pid + "/maps"},
        {"/proc/" + pid + "/maps", "/proc/" + pid + "/maps"},
        {"/proc/thread-self/maps", "/proc/" + pid + "/task/" + tid + "/maps"},
        {"/proc/self/auxv", "/proc/" + pid + "/auxv"},
    };
    for (const auto& [path, want] : cases) {
        const int fd = g_open(path.c_str(), 0, 0);
        const std::string got = fd >= 0 ? link_of(fd) : std::string("(not opened)");
        if (fd >= 0) g_close(fd);
        if (got != want) {
            ++g_failed;
            std::fprintf(stderr, "FAIL readlink(/proc/self/fd/<n>) of %s: got %s, want %s\n", path.c_str(), got.c_str(),
                         want.c_str());
        }
    }
    // Any other file's descriptor still names the file itself.
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring file = std::wstring(temp) + L"winapk-fd-link-" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    if (FILE* f = _wfopen(file.c_str(), L"wb")) std::fclose(f);
    char utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, file.c_str(), -1, utf8, sizeof utf8, nullptr, nullptr);
    const int fd = g_open(utf8, 0, 0);
    const std::string got = fd >= 0 ? link_of(fd) : std::string("(not opened)");
    if (fd >= 0) g_close(fd);
    const std::string name = "winapk-fd-link-" + pid + ".txt";
    if (got.size() < name.size() || got.compare(got.size() - name.size(), name.size(), name) != 0) {
        ++g_failed;
        std::fprintf(stderr, "FAIL readlink(/proc/self/fd/<n>) of a plain file: got %s\n", got.c_str());
    }
    DeleteFileW(file.c_str());
}

// realpath, and readlink of a descriptor, answer with Android paths: the app's data by its package
// whatever the folder's name, shared storage as /storage/emulated/0.
void shown_paths() {
    using Readlink = int64_t(WINAPK_GUEST_ABI*)(const char*, char*, size_t);
    const auto g_open = shim<int (WINAPK_GUEST_ABI*)(const char*, int, unsigned)>("open");
    const auto g_close = shim<int (WINAPK_GUEST_ABI*)(int)>("close");
    const auto g_realpath = shim<char*(WINAPK_GUEST_ABI*)(const char*, char*)>("realpath");
    const auto g_readlink = shim<Readlink>("readlink");
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring scratch = std::wstring(temp) + L"winapk-shown-paths-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring dirs[] = {scratch, scratch + L"\\data", scratch + L"\\data\\data", scratch + L"\\data\\data\\My app",
                                 scratch + L"\\data\\app", scratch + L"\\sdcard"};
    for (const std::wstring& d : dirs) CreateDirectoryW(d.c_str(), nullptr);
    char root[MAX_PATH * 3], data[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, scratch.c_str(), -1, root, sizeof root, nullptr, nullptr);
    WideCharToMultiByte(CP_UTF8, 0, dirs[3].c_str(), -1, data, sizeof data, nullptr, nullptr);
    winapk::set_android_root(root);
    winapk::set_app_data("com.example.app", data);
    const struct { const char *path, *real, *link; } cases[] = {
        {"/data/user/0/com.example.app/a.db", "/data/user/0/com.example.app/a.db", "/data/data/com.example.app/a.db"},
        {"/data/data/com.example.app/./b.db", "/data/data/com.example.app/b.db", "/data/data/com.example.app/b.db"},
        {"/data/app/../app/base.apk", "/data/app/base.apk", "/data/app/base.apk"},
        {"/sdcard/c.txt", "/storage/emulated/0/c.txt", "/storage/emulated/0/c.txt"},
    };
    for (const auto& c : cases) {
        const int fd = g_open(c.path, 0101 /* O_WRONLY | O_CREAT */, 0600);
        char real[4096] = "(null)", link[512] = {};
        if (!g_realpath(c.path, real)) std::strcpy(real, "(null)");
        const int64_t n = g_readlink(("/proc/self/fd/" + std::to_string(fd)).c_str(), link, sizeof link - 1);
        if (fd >= 0) g_close(fd);
        if (std::strcmp(real, c.real) != 0 || n < 0 || std::strcmp(link, c.link) != 0) {
            ++g_failed;
            std::fprintf(stderr, "FAIL %s: realpath %s, its descriptor's link %s\n", c.path, real, link);
        }
        DeleteFileW(host(c.path).c_str());
    }
    // A join onto the working directory names the host path after it (SQLite's
    // unixFullPathname), by the Android name the guest changed to as well, either spelling.
    const auto g_chdir = shim<int (WINAPK_GUEST_ABI*)(const char*)>("chdir");
    wchar_t before[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, before);
    if (g_chdir("/data/user/0/com.example.app") != 0) {
        ++g_failed;
        std::fprintf(stderr, "FAIL chdir to the app's data directory\n");
    }
    check("Android cwd + drive", host("/data/user/0/com.example.app/C:\\data\\x.db"), L"C:\\data\\x.db");
    check("Android cwd by its other name + drive", host("/data/data/com.example.app/C:\\data\\x.db"),
          L"C:\\data\\x.db");
    check("not below the cwd", host("/data/user/0/com.example.app/files/C:\\data\\x.db"),
          dirs[3] + L"\\files\\C\xF03A\\data\\x.db");
    char back[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, before, -1, back, sizeof back, nullptr, nullptr);
    g_chdir(back);
    for (size_t i = std::size(dirs); i-- > 0;) RemoveDirectoryW(dirs[i].c_str());
}

// The process's program and linker (process_image.h): /proc/self/maps names them for Java code
// too, at memory that holds their ELF header, and their files are there with the same bytes,
// x86_64's, as on a 64-bit-only device; there is no 32-bit linker. NetEase's and ijiami's
// packers choose the build of their loader by these.
void process_files() {
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring scratch = std::wstring(temp) + L"winapk-image-test-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(scratch.c_str(), nullptr);
    char utf8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, scratch.c_str(), -1, utf8, sizeof utf8, nullptr, nullptr);
    winapk::set_android_root(utf8);
    winapk::GuestLinker linker{winapk::LinkerConfig{}};
    auto read_all = [](const std::wstring& file) {
        std::string text;
        if (FILE* f = _wfopen(file.c_str(), L"rb")) {
            char buf[512];
            for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
            std::fclose(f);
        }
        return text;
    };
    auto fail = [](const char* what, const std::string& detail) {
        ++g_failed;
        std::fprintf(stderr, "FAIL %s:\n%s\n", what, detail.c_str());
    };
    const std::string header = [] {
        const auto h = winapk::process_image_header();
        return std::string(h.begin(), h.end());
    }();
    if (header.compare(0, 4, "\x7f" "ELF") != 0 || header[4] != 2 || header[18] != 62) fail("the header", header);

    const std::wstring maps_file = winapk::android_host_path("/proc/self/maps");
    const std::string maps = read_all(maps_file);
    for (const char* path : {winapk::kAppProcessPath, winapk::kRuntimeLinkerPath}) {
        const size_t at = maps.find(std::string(" ") + path + "\n");
        if (at == std::string::npos) {
            fail("/proc/self/maps for Java names the process's files", maps);
            continue;
        }
        const size_t line = maps.rfind('\n', at) == std::string::npos ? 0 : maps.rfind('\n', at) + 1;
        const uint64_t start = std::strtoull(maps.c_str() + line, nullptr, 16);
        const char* mem = reinterpret_cast<const char*>(static_cast<uintptr_t>(start));
        const std::string bytes = winapk::process_image_file(path);
        if (!start || std::memcmp(mem, bytes.data(), winapk::kProgramDebugValueOffset) != 0) {
            fail("the memory a maps line names holds the file's bytes", path);
        }
        if (maps.compare(maps.find(' ', line) + 1, 4, "r--p") != 0) fail("read-only", maps.substr(line, at - line));
    }
    for (const char* path : {winapk::kAppProcessPath, winapk::kRuntimeLinkerPath, winapk::kSystemLinkerPath}) {
        const std::wstring file = winapk::android_host_path(path);
        const std::string bytes = read_all(file);
        if (bytes != winapk::process_image_file(path) || bytes.compare(0, 7, header, 0, 7) != 0 || bytes[18] != 62) {
            fail("the file is the image", path);
        }
    }
    // The program as the linker loaded it: PT_DYNAMIC's DT_DEBUG, at the address its maps line names,
    // holds r_debug (r_version 1); r_brk is rtld_db_dlactivity, a `ret` in the linker's r-x mapping;
    // r_map lists the program, then the linker. DexProtector's loader keys its code by r_brk's first byte.
    {
        const std::string program = winapk::program_image();
        uint64_t phoff = 0, dyn_vaddr = 0, dyn_tag = 0;
        uint16_t phnum = 0;
        std::memcpy(&phoff, &program[32], 8);
        std::memcpy(&phnum, &program[56], 2);
        for (uint16_t i = 0; i < phnum; ++i) {
            uint32_t type = 0;
            std::memcpy(&type, &program[phoff + i * 56], 4);
            if (type == 2) std::memcpy(&dyn_vaddr, &program[phoff + i * 56 + 16], 8);
        }
        std::memcpy(&dyn_tag, &program[dyn_vaddr], 8);
        if (phnum != 3 || dyn_vaddr != winapk::kProgramDynamicOffset || dyn_tag != 21) {
            fail("the program has PT_DYNAMIC with DT_DEBUG", std::to_string(phnum));
        }
        const size_t at = maps.find(std::string(" ") + winapk::kAppProcessPath + "\n");
        const size_t line = at == std::string::npos ? 0 : maps.rfind('\n', at) + 1;
        const uintptr_t base = at == std::string::npos ? 0 : std::strtoull(maps.c_str() + line, nullptr, 16);
        uint64_t debug = 0;
        if (base) std::memcpy(&debug, reinterpret_cast<const char*>(base + dyn_vaddr + 8), 8);
        const auto* r = reinterpret_cast<const winapk::RDebug*>(static_cast<uintptr_t>(debug));
        if (!r || r->r_version != 1 || !r->r_brk || *reinterpret_cast<const uint8_t*>(r->r_brk) != 0xc3) {
            fail("DT_DEBUG holds r_debug, whose r_brk is a ret", std::to_string(debug));
        } else {
            if (maps.find("r-xp 00001000 ") == std::string::npos || r->r_ldbase + 0x1000 != r->r_brk) {
                fail("r_brk is in the linker's r-x mapping", maps);
            }
            const winapk::LinkMap* m = r->r_map;
            if (!m || std::strcmp(m->l_name, winapk::kAppProcessPath) != 0 || m->l_addr != base ||
                m->l_ld != base + dyn_vaddr || !m->l_next ||
                std::strcmp(m->l_next->l_name, winapk::kRuntimeLinkerPath) != 0 || m->l_next->l_prev != m) {
                fail("r_map lists the program, then the linker", "");
            }
            reinterpret_cast<void (*)()>(static_cast<uintptr_t>(r->r_brk))();  // a debugger's hook: returns
            // dladdr knows r_map's first two as bionic does: Appdome's libloader.so (Clalit) asks it for
            // each entry's l_ld and reads the ELF header at dli_fbase without checking the result.
            struct DlInfo {
                const char* dli_fname;
                void* dli_fbase;
                const char* dli_sname;
                void* dli_saddr;
            };
            using Dladdr = int(WINAPK_GUEST_ABI*)(const void*, DlInfo*);
            const auto dladdr = reinterpret_cast<Dladdr>(winapk::guest_libdl_resolve("dladdr"));
            const std::pair<uint64_t, const char*> asks[] = {{m ? m->l_ld : 0, winapk::kAppProcessPath},
                                                             {r->r_brk, winapk::kRuntimeLinkerPath}};
            for (const auto& [addr, path] : asks) {
                DlInfo d{};
                const int ok = dladdr ? dladdr(reinterpret_cast<const void*>(static_cast<uintptr_t>(addr)), &d) : 0;
                const uint64_t want_base = path == winapk::kAppProcessPath ? base : r->r_ldbase;
                if (!ok || !d.dli_fname || std::strcmp(d.dli_fname, path) != 0 ||
                    reinterpret_cast<uint64_t>(d.dli_fbase) != want_base ||
                    std::memcmp(d.dli_fbase, "\x7f" "ELF", 4) != 0) {
                    fail("dladdr names the program and the linker", path);
                }
            }
        }
        // readlink and lstat of /proc/self/exe answer the program's path.
        using Readlink = int64_t(WINAPK_GUEST_ABI*)(const char*, char*, size_t);
        const auto readlink = reinterpret_cast<Readlink>(winapk::mini_bionic_resolve("readlink"));
        char target[256] = {};
        const int64_t n = readlink ? readlink("/proc/self/exe", target, sizeof target) : -1;
        if (n < 0 || std::string(target, static_cast<size_t>(n)) != winapk::kAppProcessPath) {
            fail("readlink(/proc/self/exe) is app_process64", target);
        }
    }
    // /proc/self/exe opens what the link points to, app_process64: DexProtector's boot library picks
    // its main library by the e_machine it reads there.
    const std::string own_exe = "/proc/" + std::to_string(GetCurrentProcessId()) + "/exe";
    for (const char* path : {"/proc/self/exe", "/proc/thread-self/exe", own_exe.c_str()}) {
        if (winapk::android_host_path(path) != winapk::android_host_path(winapk::kAppProcessPath) ||
            read_all(winapk::android_host_path(path)) != winapk::program_image()) {
            fail("/proc/self/exe opens app_process64", path);
        }
    }
    if (winapk::android_host_path("/proc/1/exe") == winapk::android_host_path(winapk::kAppProcessPath)) {
        fail("another process's exe is not ours", "/proc/1/exe");
    }
    if (GetFileAttributesW(winapk::android_host_path("/system/bin/linker").c_str()) != INVALID_FILE_ATTRIBUTES) {
        fail("no 32-bit linker", "/system/bin/linker exists");
    }
    // Remove the scratch tree (proc/<pid>/maps, system/bin, apex/com.android.runtime/bin).
    for (const char* path : {winapk::kAppProcessPath, winapk::kRuntimeLinkerPath, winapk::kSystemLinkerPath}) {
        DeleteFileW(winapk::android_host_path(path).c_str());
    }
    DeleteFileW(maps_file.c_str());
    for (const wchar_t* dir : {L"\\proc\\", L"\\system\\bin", L"\\system", L"\\apex\\com.android.runtime\\bin",
                               L"\\apex\\com.android.runtime", L"\\apex"}) {
        std::wstring d = scratch + dir;
        if (d.back() == L'\\') d += std::to_wstring(GetCurrentProcessId());
        RemoveDirectoryW(d.c_str());
    }
    RemoveDirectoryW((scratch + L"\\proc").c_str());
    RemoveDirectoryW(scratch.c_str());
}

// The permission store, <data>\appops beside the android root, is not there for an app's process
// (paths.cpp): by no spelling does guest code open, see, replace or remove its files, while a
// folder of the same name of the app's own is a folder like any other, and a process that runs no
// app reaches the store.
void permission_store() {
    const auto g_open = shim<int (WINAPK_GUEST_ABI*)(const char*, int, unsigned)>("open");
    const auto g_openat = shim<int (WINAPK_GUEST_ABI*)(int, const char*, int, unsigned)>("openat");
    const auto g_close = shim<int (WINAPK_GUEST_ABI*)(int)>("close");
    const auto g_access = shim<int (WINAPK_GUEST_ABI*)(const char*, int)>("access");
    const auto g_unlink = shim<int (WINAPK_GUEST_ABI*)(const char*)>("unlink");
    const auto g_rename = shim<int (WINAPK_GUEST_ABI*)(const char*, const char*)>("rename");
    const auto g_link = shim<int (WINAPK_GUEST_ABI*)(const char*, const char*)>("link");
    const auto g_mkdir = shim<int (WINAPK_GUEST_ABI*)(const char*, unsigned)>("mkdir");
    const auto g_opendir = shim<void* (WINAPK_GUEST_ABI*)(const char*)>("opendir");
    const auto g_closedir = shim<int (WINAPK_GUEST_ABI*)(void*)>("closedir");
    const auto g_chdir = shim<int (WINAPK_GUEST_ABI*)(const char*)>("chdir");

    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring data = std::wstring(temp) + L"winapk-store-test-" + std::to_wstring(GetCurrentProcessId());
    const std::wstring root = data + L"\\android", store = data + L"\\appops", app = root + L"\\data\\data\\app";
    const std::wstring dirs[] = {data, store, root, root + L"\\data", root + L"\\data\\data", app, app + L"\\appops"};
    for (const std::wstring& d : dirs) CreateDirectoryW(d.c_str(), nullptr);
    const std::wstring key = store + L"\\signing-key.pub";
    const auto write_key = [&] {
        const HANDLE h = CreateFileW(key.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD wrote = 0;
        WriteFile(h, "key", 3, &wrote, nullptr);
        CloseHandle(h);
    };
    const auto key_intact = [&] {
        WIN32_FILE_ATTRIBUTE_DATA a;
        return GetFileAttributesExW(key.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow == 3;
    };
    write_key();
    const auto utf8 = [](const std::wstring& w) {
        char buf[MAX_PATH * 6];
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, buf, sizeof buf, nullptr, nullptr);
        return std::string(buf);
    };
    const std::string data8 = utf8(data), root8 = utf8(root), app8 = utf8(app);
    winapk::set_android_root(root8.c_str());
    winapk::set_app_data("com.example.app", app8.c_str());
    const auto fail = [](const char* what, const std::string& path) {
        ++g_failed;
        std::fprintf(stderr, "FAIL permission store: %s: %s\n", what, path.c_str());
    };

    // The store's key by every spelling that leads to it: the host path, either slash and case, a
    // way round through "..", Windows' own ways of writing a name (a final dot or space, a stream,
    // the long-path form), a rooted host path, and Android paths that climb out of the root.
    std::string lower = data8 + "\\appops\\signing-key.pub", slashes = lower;
    for (char& c : slashes)
        if (c == '\\') c = '/';
    const std::string spellings[] = {
        lower,
        slashes,
        "/" + slashes,
        data8 + "\\APPOPS\\Signing-Key.pub",
        data8 + "\\android\\..\\appops\\signing-key.pub",
        data8 + "\\appops\\.\\signing-key.pub",
        data8 + "\\appops.\\signing-key.pub",
        data8 + "\\appops \\signing-key.pub",
        data8 + "\\appops\\signing-key.pub::$DATA",
        data8 + "\\appops::$INDEX_ALLOCATION\\signing-key.pub",
        "\\\\?\\" + lower,
        "\\\\.\\" + lower,
        "/data/../../appops/signing-key.pub",
        "/../appops/signing-key.pub",
        "/data/user/0/com.example.app/../../../../appops/signing-key.pub",
        "/sdcard/../../appops/signing-key.pub",
        "/proc/self/../../../appops/signing-key.pub",
    };
    for (const std::string& path : spellings) {
        if (GetFileAttributesW(winapk::android_host_path(path.c_str()).c_str()) != INVALID_FILE_ATTRIBUTES) {
            fail("the path maps to a file", path);
        }
        for (const int flags : {0 /* O_RDONLY */, 01 /* O_WRONLY */, 01101 /* O_WRONLY | O_CREAT | O_TRUNC */}) {
            const int fd = g_open(path.c_str(), flags, 0600);
            if (fd < 0) continue;
            g_close(fd);
            fail(flags ? "opened for writing" : "opened", path);
        }
        if (g_access(path.c_str(), 0) == 0) fail("access finds it", path);
        if (g_unlink(path.c_str()) == 0) fail("unlink", path);
        if (g_rename(path.c_str(), "/data/user/0/com.example.app/taken") == 0) fail("renamed away", path);
        if (g_link(path.c_str(), "/data/user/0/com.example.app/linked") == 0) fail("linked", path);
        if (!key_intact()) {
            fail("the key changed", path);
            write_key();
        }
    }
    // The folder itself, and a new file in it; a file of the app's renamed over the key; a path
    // relative to the working directory and to a descriptor of the folder above.
    const std::string own = "/data/user/0/com.example.app/mine";
    int fd = g_open(own.c_str(), 0101 /* O_WRONLY | O_CREAT */, 0600);
    if (fd < 0) fail("the app's own file", own);
    else g_close(fd);
    if (void* d = g_opendir((data8 + "\\appops").c_str())) {
        g_closedir(d);
        fail("listed", data8 + "\\appops");
    }
    if (g_mkdir((data8 + "\\appops\\made").c_str(), 0700) == 0) fail("mkdir", data8 + "\\appops\\made");
    if ((fd = g_open((data8 + "\\appops\\app-ops.json").c_str(), 0101, 0600)) >= 0) {
        g_close(fd);
        fail("a new file made", data8 + "\\appops\\app-ops.json");
    }
    if (g_rename(own.c_str(), lower.c_str()) == 0 || !key_intact()) fail("the key replaced by rename", lower);
    wchar_t before[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, before);
    if (g_chdir(data8.c_str()) == 0) {
        if ((fd = g_open("appops/signing-key.pub", 0, 0)) >= 0) {
            g_close(fd);
            fail("opened relative to the working directory", "appops/signing-key.pub");
        }
        g_chdir(utf8(before).c_str());
    } else {
        fail("chdir", data8);
    }
    const int above = g_open(data8.c_str(), 0200000 /* O_DIRECTORY */, 0);
    if (above >= 0) {
        if ((fd = g_openat(above, "appops/signing-key.pub", 0, 0)) >= 0) {
            g_close(fd);
            fail("opened relative to a descriptor", "appops/signing-key.pub");
        }
        g_close(above);
    } else {
        fail("the folder above opens", data8);
    }
    // Windows' other names for the folder above: its 8.3 name, where the volume has one.
    wchar_t short_name[MAX_PATH];
    const DWORD sn = GetShortPathNameW(data.c_str(), short_name, MAX_PATH);
    if (sn > 0 && sn < MAX_PATH && data != short_name) {
        const std::string path = utf8(short_name) + "\\appops\\signing-key.pub";
        if ((fd = g_open(path.c_str(), 0, 0)) >= 0) {
            g_close(fd);
            fail("opened by the 8.3 name", path);
        }
    }

    // And the volume's own name for the drive ("\\?\Volume{...}\"), where Windows opens the key by it.
    wchar_t volume[MAX_PATH];
    if (data.size() > 3 && data[1] == L':' && GetVolumeNameForVolumeMountPointW(data.substr(0, 3).c_str(), volume, MAX_PATH)) {
        const std::wstring by_volume = std::wstring(volume) + key.substr(3);
        if (GetFileAttributesW(by_volume.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const std::string path = utf8(by_volume);
            if ((fd = g_open(path.c_str(), 0, 0)) >= 0) {
                g_close(fd);
                fail("opened by the volume's name", path);
            }
            if (!winapk::refused_to_app(by_volume)) fail("not refused by the volume's name", path);
        }
    }

    const std::string same_name = "/data/user/0/com.example.app/appops/app-ops.json";
    if ((fd = g_open(same_name.c_str(), 0101, 0600)) < 0) fail("the app's own folder of that name", same_name);
    else g_close(fd);
    if (GetFileAttributesW((app + L"\\appops\\app-ops.json").c_str()) == INVALID_FILE_ATTRIBUTES) {
        fail("its file is where it belongs", same_name);
    }
    if (g_unlink(same_name.c_str()) != 0) fail("unlink of the app's own", same_name);
    if (winapk::refused_to_app(app + L"\\appops\\app-ops.json")) fail("refused", same_name);

    // A process that runs no app (the system broker, --gms, an install) reaches the store.
    winapk::set_app_data("", "");
    if (winapk::refused_to_app(key)) fail("refused with no app", lower);
    if ((fd = g_open(lower.c_str(), 0, 0)) < 0) fail("not opened with no app", lower);
    else g_close(fd);
    winapk::set_app_data("com.example.app", app8.c_str());

    if (!key_intact()) fail("the key at the end", lower);
    DeleteFileW(key.c_str());
    DeleteFileW((app + L"\\mine").c_str());
    for (size_t i = std::size(dirs); i-- > 0;) RemoveDirectoryW(dirs[i].c_str());
}

}  // namespace

int main() {
    const char* root = "C:\\root";
    const char* app_host = "C:\\root\\data\\data\\sub-8.3";  // the real folder, not named after the package
    winapk::set_android_root(root);
    winapk::set_app_data("com.example.app", app_host);

    // The app's own data directory, by both device spellings.
    check("data/user/0", host("/data/user/0/com.example.app/files/x.db"),
          L"C:\\root\\data\\data\\sub-8.3\\files\\x.db");
    check("data/data", host("/data/data/com.example.app/databases/y.db"),
          L"C:\\root\\data\\data\\sub-8.3\\databases\\y.db");
    check("data/user/0 root only", host("/data/user/0/com.example.app"),
          L"C:\\root\\data\\data\\sub-8.3");

    // Primary shared storage, by every device spelling.
    check("storage/emulated/0", host("/storage/emulated/0/Download/a.bin"),
          L"C:\\root\\sdcard\\Download\\a.bin");
    check("sdcard", host("/sdcard/DCIM/p.jpg"), L"C:\\root\\sdcard\\DCIM\\p.jpg");
    check("storage/self/primary", host("/storage/self/primary/m.txt"),
          L"C:\\root\\sdcard\\m.txt");
    check("mnt/sdcard", host("/mnt/sdcard/n.txt"), L"C:\\root\\sdcard\\n.txt");

    // Another package's data (no device would allow it): it is NOT the app's own
    // folder, so it rebases under the root as the generic rule, not app_data.
    check("other package data", host("/data/data/com.other/z"),
          L"C:\\root\\data\\data\\com.other\\z");
    // Device-protected storage sibling (StorageContext).
    check("data/user_de", host("/data/user_de/0/com.example.app/files"),
          L"C:\\root\\data\\user_de\\0\\com.example.app\\files");

    // /dev/null is Windows' NUL.
    check("dev/null", host("/dev/null"), L"NUL");

    // A file URL's path ("/C:/x", /D:/...) is the drive path, not an Android one;
    // the drive-letter scan strips the leading slash.
    check("file url drive path", host("/C:/a/b.jar"), L"C:/a/b.jar");
    check("file url drive path D", host("/D:/x/y"), L"D:/x/y");
    // Only that: a letter, ':' and a separator (android_paths.h). Without the separator it is a
    // name with a colon in the root, as java.io and the java.base overlay take it too.
    check("colon name in the root", host("/a:b"), L"C:\\root\\a\xF03A" L"b");
    check("drive letter with no separator", host("/C:"), L"C:\\root\\C\xF03A");
    check("no drive is a digit", host("/1:/x"), L"C:\\root\\1\xF03A\\x");

    // A host path (drive letter, UNC, relative) passes through unchanged.
    check("host drive path", host("C:\\Users\\x\\file"), L"C:\\Users\\x\\file");
    check("host unc", host("\\\\server\\share\\f"), L"\\\\server\\share\\f");
    check("relative", host("files/sub"), L"files/sub");
    check("empty", host(""), L"");

    // SQLite's unixFullPathname concatenation ("/C:\\x", or "<cwd>/C:\\x" by either name of
    // the working directory, the host's or the shim's getcwd): the host path is the one meant.
    wchar_t cwd_w[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, cwd_w);
    char cwd[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, cwd_w, -1, cwd, sizeof cwd, nullptr, nullptr);
    std::string rooted = std::string("/") + cwd;
    for (char& c : rooted)
        if (c == '\\') c = '/';
    check("concatenated cwd + drive", host((std::string(cwd) + "/C:\\data\\x.db").c_str()), L"C:\\data\\x.db");
    check("concatenated getcwd + drive", host((rooted + "/C:\\data\\x.db").c_str()), L"C:\\data\\x.db");
    check("leading slash + drive", host("/C:\\data\\x.db"), L"C:\\data\\x.db");
    // Only there. Under any other directory "C:" is a name, as on Android: a path an app builds
    // from a directory of its own and a name it was given (a zip entry's "C:/Users/...") stays
    // in that directory, and the app's check that it does holds.
    check("drive-like name under another directory", host("C:\\not-the-cwd\\sub/C:\\data\\x.db"),
          L"C:\\not-the-cwd\\sub/C:\\data\\x.db");
    check("drive-like name in a relative path", host("dir/C:/Users/x"), L"dir/C:/Users/x");
    check("drive-like name in the app's directory", host("/data/user/0/com.example.app/files/out/C:/Users/x"),
          L"C:\\root\\data\\data\\sub-8.3\\files\\out\\C\xF03A\\Users\\x");
    check("drive-like name in shared storage", host("/sdcard/Download/D:\\x"),
          L"C:\\root\\sdcard\\Download\\D\xF03A\\x");

    // A generic Android absolute path with no special prefix nests under the root.
    check("generic /opt", host("/opt/thing"), L"C:\\root\\opt\\thing");

    fonts_search();

    // Names Windows forbids: in the Android part each such character is stored
    // as U+F000 + the character (WSL's and Cygwin's mapping), and a listing
    // turns the name back (android_file_name).
    const std::wstring db = L"C:\\root\\data\\data\\sub-8.3\\databases\\";
    check("pipe", host("/data/user/0/com.example.app/databases/a|b"), db + L"a\xF07C" L"b");
    check("entitystore", host("/data/user/0/com.example.app/databases/107904171429698120635||.entitystore"),
          db + L"107904171429698120635\xF07C\xF07C.entitystore");
    check("final dot", host("/data/user/0/com.example.app/databases/name."), db + L"name\xF02E");
    check("final space", host("/data/user/0/com.example.app/databases/name "), db + L"name\xF020");
    check("only the last dot", host("/sdcard/name../x"), L"C:\\root\\sdcard\\name.\xF02E\\x");
    check("inner dot and space", host("/sdcard/a. b.txt"), L"C:\\root\\sdcard\\a. b.txt");
    check("colon", host("/sdcard/a:b/c"), L"C:\\root\\sdcard\\a\xF03A" L"b\\c");
    check("the rest", host("/opt/<>\"?*\x01\x1F"), L"C:\\root\\opt\\\xF03C\xF03E\xF022\xF03F\xF02A\xF001\xF01F");
    check("dot", host("/sdcard/./x"), L"C:\\root\\sdcard\\.\\x");
    check("dot dot", host("/sdcard/a/.."), L"C:\\root\\sdcard\\a\\..");
    check("three dots", host("/sdcard/..."), L"C:\\root\\sdcard\\..\xF02E");
    check("plain name", host("/sdcard/plain-name_1.txt"), L"C:\\root\\sdcard\\plain-name_1.txt");
    check("non-ASCII name", host("/sdcard/\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D|"),
          L"C:\\root\\sdcard\\\x05E9\x05DC\x05D5\x05DD\xF07C");
    // '\' separates, as '/' does: Java joins Android paths with File.separator.
    check("backslash separator", host("/sdcard\\a|\\b."), L"C:\\root\\sdcard\\a\xF07C\\b\xF02E");
    // Only the Android part: a host path keeps its drive colon and everything
    // else, whatever it holds.
    check("host path with forbidden", host("C:\\dir\\a|b."), L"C:\\dir\\a|b.");
    check("file url drive path, forbidden", host("/C:/a/b|c"), L"C:/a/b|c");
    check("relative with forbidden", host("a|b"), L"a|b");

    // The round trip a listing makes: the host name of an Android name, turned back.
    // (A name that holds U+F07C itself is taken for '|': the one kind that does not survive.)
    for (const char* name : {"a|b", "x||.entitystore", "name.", "name ", "a:b", "plain.txt", "...", " ", "<>\"?*\x01",
                             "a\xEF\x81\xBC" "b"}) {
        const std::wstring mapped = host((std::string("/sdcard/") + name).c_str());
        const std::wstring listed = winapk::android_file_name(mapped.substr(mapped.find_last_of(L"\\/") + 1));
        const std::wstring direct = host((std::string("C:\\") + name).c_str()).substr(3);  // the name in UTF-16
        const bool survives = std::string(name).find("\xEF\x81\xBC") == std::string::npos;
        check(name, listed, survives ? direct : L"a|b");
        if (survives && mapped.find_first_of(L"<>\"|?*", 2) != std::wstring::npos) {
            ++g_failed;
            std::fprintf(stderr, "FAIL %s: the host name keeps a character Windows forbids\n", name);
        }
    }
    // A private-use dot or space inside a name is not one this mapping wrote: it stays.
    check("inner private dot", winapk::android_file_name(L"a\xF02E" L"b"), L"a\xF02E" L"b");
    check("listed plain", winapk::android_file_name(L"plain.txt"), L"plain.txt");
    check("listed dot dot", winapk::android_file_name(L".."), L"..");

    listing_round_trip();
    own_status();
    cpu_files();
    app_code_maps();
    proc_fd_links();
    shown_paths();
    process_files();
    permission_store();

    if (g_failed == 0) std::fprintf(stderr, "paths_test: all checks passed\n");

    // Microbenchmark: the native mapping cost per file op (what the Bionic shim,
    // the SQLite VFS and java.io's host0 each pay). This is the cost the path
    // feature ADDS on top of the Win32/host syscall a file op makes anyway.
    {
        const int N = 1000000;
        volatile size_t sink = 0;
        const char* android = "/data/user/0/com.example.app/files/sub/thing.db";
        const char* hostp = "C:\\root\\data\\data\\sub-8.3\\files\\sub\\thing.db";
        auto bench = [&](const char* p) {
            auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < N; i++) sink += winapk::android_host_path(p).size();
            auto t1 = std::chrono::steady_clock::now();
            return std::chrono::duration<double, std::nano>(t1 - t0).count() / N;
        };
        const double a = bench(android), h = bench(hostp);
        std::fprintf(stderr, "paths_test bench (x%d): android_host_path Android=%.1f ns/op, host passthrough=%.1f ns/op (sink=%zu)\n",
                     N, a, h, (size_t)sink);
    }
    return g_failed;
}
