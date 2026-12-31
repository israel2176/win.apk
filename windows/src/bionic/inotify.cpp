// inotify.cpp -- inotify over ReadDirectoryChangesW: native code that watches a directory or a file
// (android.os.FileObserver is the Java side, over the JDK's WatchService).
//
// Each watch reads the changes of one directory: the watched one, or the one the watched file is in,
// whose other names are left out. Windows says what changed, not who did it or how, so of Linux's
// events there are IN_CREATE, IN_DELETE, IN_MODIFY, IN_MOVED_FROM and IN_MOVED_TO (a move out of the
// directory is IN_DELETE and one into it IN_CREATE), IN_DELETE_SELF, and IN_CLOSE_WRITE for the files
// this process's native code closes. IN_ACCESS, IN_OPEN, IN_CLOSE_NOWRITE, IN_ATTRIB and IN_MOVE_SELF
// never come.

#include "bionic_internal.h"

#include "winapk/mini_bionic.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <windows.h>

namespace winapk::bionic {

namespace {

constexpr uint32_t kModify = 0x2, kCloseWrite = 0x8, kMovedFrom = 0x40, kMovedTo = 0x80, kCreate = 0x100,
                   kDelete = 0x200, kDeleteSelf = 0x400, kAllEvents = 0xfff;
constexpr uint32_t kOverflow = 0x4000, kIgnored = 0x8000, kOnlyDir = 0x01000000, kMaskCreate = 0x10000000,
                   kMaskAdd = 0x20000000, kIsDir = 0x40000000, kOneShot = 0x80000000;
constexpr size_t kMaxQueued = 16384;  // /proc/sys/fs/inotify/max_queued_events
constexpr int kONonblock = 04000, kOCloexec = 02000000;

struct Event {  // struct inotify_event, and the name that follows it
    int32_t wd;
    uint32_t mask, cookie;
    std::string name;
    size_t size() const { return 16 + (name.empty() ? 0 : (name.size() + 1 + 15) / 16 * 16); }
};

std::wstring lower(std::wstring s) {
    for (wchar_t& c : s) c = c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c));
    return s;
}
std::string utf8(const std::wstring& s) {
    std::string out(s.size() * 3, '\0');
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0],
                                      static_cast<int>(out.size()), nullptr, nullptr);
    out.resize(n > 0 ? static_cast<size_t>(n) : 0);
    return out;
}
std::wstring name_of(const std::wstring& path) { return path.substr(path.find_last_of(L"\\/") + 1); }

class Inotify;
std::mutex g_instances_lock;
std::vector<Inotify*>& instances() {
    static auto* v = new std::vector<Inotify*>();
    return *v;
}
std::atomic<int> g_instance_count{0};

class Inotify final : public FdObject {
public:
    Inotify() {
        std::lock_guard<std::mutex> hold(g_instances_lock);
        instances().push_back(this);
        g_instance_count = static_cast<int>(instances().size());
    }
    ~Inotify() override {
        {
            std::lock_guard<std::mutex> hold(g_instances_lock);
            instances().erase(std::find(instances().begin(), instances().end(), this));
            g_instance_count = static_cast<int>(instances().size());
        }
        std::map<int, std::unique_ptr<Watch>> all;
        {
            std::lock_guard<std::mutex> hold(lock_);
            all.swap(watches_);
        }
        for (auto& [wd, w] : all) stop(*w);
    }

    int add(const std::wstring& given, uint32_t mask) {
        // The path as Windows spells it: one watch per file, however it was named.
        const HANDLE at = CreateFileW(given.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (at == INVALID_HANDLE_VALUE) return set_errno_from_win32(GetLastError()), -1;
        BY_HANDLE_FILE_INFORMATION info{};
        wchar_t full[MAX_PATH * 4];
        const DWORD n = GetFinalPathNameByHandleW(at, full, MAX_PATH * 4, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        const bool known = GetFileInformationByHandle(at, &info) && n > 0 && n < MAX_PATH * 4;
        CloseHandle(at);
        if (!known) return *guest_errno() = kEACCES, -1;
        const std::wstring path(full, n);
        const bool dir = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (!dir && (mask & kOnlyDir)) return *guest_errno() = kENOTDIR, -1;
        const std::wstring key = lower(path);

        std::lock_guard<std::mutex> adding(add_lock_);
        reap();
        {
            std::lock_guard<std::mutex> hold(lock_);
            for (auto& [wd, w] : watches_) {
                if (w->key != key || w->gone) continue;
                if (mask & kMaskCreate) return *guest_errno() = kEEXIST, -1;
                w->mask = (mask & kMaskAdd) ? w->mask | mask : mask;
                return wd;
            }
        }
        auto w = std::make_unique<Watch>();
        w->owner = this;
        w->key = key;
        w->mask = mask;
        w->dir = dir;
        const std::wstring folder = dir ? path : path.substr(0, path.find_last_of(L'\\') + 1);
        w->folder_key = lower(folder);
        if (!w->folder_key.empty() && w->folder_key.back() == L'\\') w->folder_key.pop_back();
        w->handle = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (w->handle == INVALID_HANDLE_VALUE) return set_errno_from_win32(GetLastError()), -1;
        w->io = CreateThreadpoolIo(w->handle, &Inotify::changed, w.get(), nullptr);
        if (!w->io) {
            CloseHandle(w->handle);
            return *guest_errno() = kENOMEM, -1;
        }
        if (dir) list_folders(*w, folder);
        Watch& watch = *w;
        int wd;
        {
            std::lock_guard<std::mutex> hold(lock_);
            wd = watch.wd = next_++;
            watches_[wd] = std::move(w);
        }
        if (!read_changes(watch)) {
            const DWORD error = GetLastError();
            std::unique_ptr<Watch> failed;
            {
                std::lock_guard<std::mutex> hold(lock_);
                failed = std::move(watches_[wd]);
                watches_.erase(wd);
            }
            stop(*failed);
            return set_errno_from_win32(error), -1;
        }
        return wd;
    }

    int remove(int wd) {
        std::lock_guard<std::mutex> adding(add_lock_);
        reap();
        std::unique_ptr<Watch> w;
        {
            std::lock_guard<std::mutex> hold(lock_);
            const auto it = watches_.find(wd);
            if (it == watches_.end() || it->second->gone) return *guest_errno() = kEINVAL, -1;
            w = std::move(it->second);
            watches_.erase(it);
            queue(wd, kIgnored, 0, {});
        }
        stop(*w);
        fd_notify();
        return 0;
    }

    // A file this process wrote to was closed.
    void closed(const std::wstring& key) {
        bool any = false;
        const std::wstring folder = key.substr(0, key.find_last_of(L'\\'));
        {
            std::lock_guard<std::mutex> hold(lock_);
            for (auto& [wd, w] : watches_) {
                if (w->gone || w->folder_key != folder) continue;
                if (w->dir) any |= event(*w, kCloseWrite, 0, name_of(key));
                else if (w->key == key) any |= event(*w, kCloseWrite, 0, {});
            }
        }
        if (any) fd_notify();
    }

    int64_t read(void* buf, size_t n) override {
        for (;;) {
            const uint32_t seen = fd_generation();
            {
                std::lock_guard<std::mutex> hold(lock_);
                if (!queued_.empty()) {
                    if (queued_.front().size() > n) return *guest_errno() = kEINVAL, -1;
                    auto* out = static_cast<char*>(buf);
                    size_t used = 0;
                    while (!queued_.empty() && used + queued_.front().size() <= n) {
                        const Event& e = queued_.front();
                        const uint32_t head[4] = {static_cast<uint32_t>(e.wd), e.mask, e.cookie,
                                                  static_cast<uint32_t>(e.size() - 16)};
                        std::memset(out + used, 0, e.size());
                        std::memcpy(out + used, head, sizeof(head));
                        std::memcpy(out + used + 16, e.name.data(), e.name.size());
                        used += e.size();
                        queued_.pop_front();
                    }
                    return static_cast<int64_t>(used);
                }
            }
            if (nonblocking) return *guest_errno() = kEAGAIN, -1;
            if (!fd_wait(seen)) return -1;
        }
    }
    short ready(short events) override {
        std::lock_guard<std::mutex> hold(lock_);
        return (events & 0x1) && !queued_.empty() ? 0x1 : 0;  // POLLIN
    }
    uint32_t in_edges() const override { return edges_.load(); }
    unsigned mode() const override { return 0600; }  // an anonymous inode: no file type
    int ioctl(int request, void* arg) override {
        if (request == 0x541B) {  // FIONREAD
            std::lock_guard<std::mutex> hold(lock_);
            size_t bytes = 0;
            for (const Event& e : queued_) bytes += e.size();
            *static_cast<int*>(arg) = static_cast<int>(bytes);
            return 0;
        }
        return FdObject::ioctl(request, arg);
    }

private:
    struct Watch {
        Inotify* owner = nullptr;
        int wd = 0;
        std::wstring key, folder_key;  // what is watched and the directory read, lower case
        uint32_t mask = 0;
        bool dir = false;
        bool gone = false;  // its file or directory is deleted, or it was IN_ONESHOT: reap() frees it
        HANDLE handle = INVALID_HANDLE_VALUE;
        PTP_IO io = nullptr;
        OVERLAPPED over{};
        uint32_t cookie = 0;
        bool failed = false;  // its last read ended in an error (changed)
        std::set<std::wstring> folders;  // the names in it that are directories (IN_ISDIR of a deleted one)
        alignas(8) char buffer[32 * 1024];
    };

    static void list_folders(Watch& w, const std::wstring& folder) {
        WIN32_FIND_DATAW data;
        const HANDLE find = FindFirstFileW((folder + (folder.back() == L'\\' ? L"*" : L"\\*")).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) return;
        do {
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) w.folders.insert(lower(data.cFileName));
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    static bool read_changes(Watch& w) {
        w.over = OVERLAPPED{};
        StartThreadpoolIo(w.io);
        if (ReadDirectoryChangesW(w.handle, w.buffer, sizeof(w.buffer), FALSE,
                                  FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                      FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                                  nullptr, &w.over, nullptr)) {
            return true;
        }
        const DWORD error = GetLastError();
        CancelThreadpoolIo(w.io);
        SetLastError(error);
        return false;
    }
    // Whether the directory a watch reads is deleted: its handle keeps it until the last one closes, marked
    // for deletion or with no name left.
    static bool folder_gone(const Watch& w) {
        FILE_STANDARD_INFO info{};
        return !GetFileInformationByHandleEx(w.handle, FileStandardInfo, &info, sizeof(info)) || info.DeletePending ||
               info.NumberOfLinks == 0;
    }
    // Ends a watch no longer in the table. Not from its own callback.
    static void stop(Watch& w) {
        {
            std::lock_guard<std::mutex> hold(w.owner->lock_);
            w.gone = true;  // a callback that is running now asks for no more changes
        }
        CancelIoEx(w.handle, nullptr);
        WaitForThreadpoolIoCallbacks(w.io, FALSE);
        CloseThreadpoolIo(w.io);
        CloseHandle(w.handle);
    }
    // Frees the watches that ended by themselves (their callbacks have returned or are about to).
    void reap() {
        std::vector<std::unique_ptr<Watch>> ended;
        {
            std::lock_guard<std::mutex> hold(lock_);
            for (auto it = watches_.begin(); it != watches_.end();) {
                if (it->second->gone) {
                    ended.push_back(std::move(it->second));
                    it = watches_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (auto& w : ended) stop(*w);
    }

    // The next three are called with lock_ held.
    void queue(int wd, uint32_t mask, uint32_t cookie, std::string name) {
        if (!queued_.empty()) {  // two alike in a row are one, as on Linux
            const Event& last = queued_.back();
            if (last.wd == wd && last.mask == mask && last.cookie == cookie && last.name == name) return;
        }
        if (queued_.size() > kMaxQueued) return;
        if (queued_.size() == kMaxQueued) queued_.push_back({-1, kOverflow, 0, {}});
        else queued_.push_back({wd, mask, cookie, std::move(name)});
        edges_.fetch_add(1);
    }
    bool event(Watch& w, uint32_t mask, uint32_t cookie, std::wstring name) {
        if (w.gone || !(w.mask & mask & kAllEvents)) return false;
        if (!name.empty()) android_name(&name[0]);
        queue(w.wd, mask, cookie, utf8(name));
        if (w.mask & kOneShot) end(w);
        return true;
    }
    void end(Watch& w) {
        if (w.gone) return;
        queue(w.wd, kIgnored, 0, {});
        w.gone = true;
    }

    void one_change(Watch& w, DWORD action, const std::wstring& name) {
        const std::wstring key = lower(name);
        if (!w.dir) {  // a watched file: only its own name in the directory
            if (w.folder_key + L"\\" + key != w.key) return;
            if (action == FILE_ACTION_MODIFIED) {
                event(w, kModify, 0, {});
            } else if (action == FILE_ACTION_REMOVED || action == FILE_ACTION_RENAMED_OLD_NAME) {
                event(w, kDeleteSelf, 0, {});
                end(w);
            }
            return;
        }
        uint32_t mask = 0, cookie = 0;
        switch (action) {
            case FILE_ACTION_ADDED: mask = kCreate; break;
            case FILE_ACTION_REMOVED: mask = kDelete; break;
            case FILE_ACTION_MODIFIED: mask = kModify; break;
            case FILE_ACTION_RENAMED_OLD_NAME: mask = kMovedFrom; cookie = w.cookie = next_cookie(); break;
            case FILE_ACTION_RENAMED_NEW_NAME: mask = kMovedTo; cookie = w.cookie; break;
            default: return;
        }
        bool folder = w.folders.count(key) != 0;
        if (mask == kCreate || mask == kMovedTo) {
            const DWORD attributes = GetFileAttributesW((w.folder_key + L"\\" + name).c_str());
            folder = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
            if (folder) w.folders.insert(key);
            else w.folders.erase(key);
        } else if (mask != kModify) {
            w.folders.erase(key);
        }
        if (folder && mask == kModify) return;  // something in it changed: no event of its parent's
        if (!(w.mask & mask)) return;
        if (folder) {
            std::wstring shown = name;
            android_name(&shown[0]);
            queue(w.wd, mask | kIsDir, cookie, utf8(shown));
            if (w.mask & kOneShot) end(w);
            return;
        }
        event(w, mask, cookie, name);
    }
    static uint32_t next_cookie() {
        static std::atomic<uint32_t> last{0};
        return ++last;
    }

    static VOID CALLBACK changed(PTP_CALLBACK_INSTANCE, PVOID context, PVOID, ULONG error, ULONG_PTR bytes, PTP_IO) {
        Watch& w = *static_cast<Watch*>(context);
        Inotify& me = *w.owner;
        if (error == ERROR_OPERATION_ABORTED) return;
        {
            std::lock_guard<std::mutex> hold(me.lock_);
            // A read that failed ends the watch only when its directory is gone, as a watch ends on Linux.
            // Otherwise changes were lost and it goes on: more of them than Windows keeps for a handle
            // (ERROR_NOTIFY_ENUM_DIR), or any other error once; a handle whose reads fail one after another
            // has no more to tell.
            const bool lost = error != NO_ERROR && !folder_gone(w) && (error == ERROR_NOTIFY_ENUM_DIR || !w.failed);
            w.failed = error != NO_ERROR && error != ERROR_NOTIFY_ENUM_DIR;
            if (error != NO_ERROR && !lost) {
                me.event(w, w.dir ? kDeleteSelf : 0, 0, {});
                me.end(w);
            } else if (lost || bytes == 0) {  // more changes than the buffer holds
                me.queue(-1, kOverflow, 0, {});
            } else {
                for (const char* at = w.buffer;;) {
                    const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(at);
                    me.one_change(w, info->Action, std::wstring(info->FileName, info->FileNameLength / sizeof(wchar_t)));
                    if (!info->NextEntryOffset) break;
                    at += info->NextEntryOffset;
                }
            }
            if (!w.gone && !read_changes(w)) {
                if (w.dir) me.event(w, kDeleteSelf, 0, {});
                me.end(w);
            }
        }
        fd_notify();
    }

    std::mutex add_lock_;  // inotify_add_watch and _rm_watch one at a time; taken before lock_
    std::mutex lock_;
    std::map<int, std::unique_ptr<Watch>> watches_;
    int next_ = 1;
    std::deque<Event> queued_;
    std::atomic<uint32_t> edges_{0};
};

WINAPK_GUEST_ABI int g_inotify_init1(int flags) {
    if (flags & ~(kONonblock | kOCloexec)) return *guest_errno() = kEINVAL, -1;
    auto i = std::make_shared<Inotify>();
    i->nonblocking = (flags & kONonblock) != 0;
    return fd_close_on_exec(fd_install(i), flags & kOCloexec);
}
WINAPK_GUEST_ABI int g_inotify_init() { return g_inotify_init1(0); }

std::shared_ptr<Inotify> inotify_of(int fd) {
    const auto o = fd_object(fd);
    auto i = std::dynamic_pointer_cast<Inotify>(o);
    if (!i) *guest_errno() = o ? kEINVAL : kEBADF;
    return i;
}
WINAPK_GUEST_ABI int g_inotify_add_watch(int fd, const char* path, uint32_t mask) {
    const auto i = inotify_of(fd);
    if (!i) return -1;
    if (!path) return *guest_errno() = kEFAULT, -1;
    if (!(mask & kAllEvents)) return *guest_errno() = kEINVAL, -1;
    return i->add(file_path(path), mask);
}
WINAPK_GUEST_ABI int g_inotify_rm_watch(int fd, int wd) {
    const auto i = inotify_of(fd);
    return i ? i->remove(wd) : -1;
}

const ShimSymbol kSymbols[] = {
    WINAPK_SHIM("inotify_init", g_inotify_init),
    WINAPK_SHIM("inotify_init1", g_inotify_init1),
    WINAPK_SHIM("inotify_add_watch", g_inotify_add_watch),
    WINAPK_SHIM("inotify_rm_watch", g_inotify_rm_watch),
};

}  // namespace

ShimTable inotify_symbols() { return WINAPK_SHIM_TABLE(kSymbols); }

bool inotify_in_use() { return g_instance_count.load(std::memory_order_relaxed) != 0; }
void inotify_closed(const std::wstring& host_path) {
    const std::wstring key = lower(host_path.rfind(L"\\\\?\\", 0) == 0 ? host_path : L"\\\\?\\" + host_path);
    std::lock_guard<std::mutex> hold(g_instances_lock);
    for (Inotify* i : instances()) i->closed(key);
}

}  // namespace winapk::bionic
