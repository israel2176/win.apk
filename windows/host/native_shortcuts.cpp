// native_shortcuts.cpp -- com.macapk.loader.ShortcutStore's native: an app's shortcuts as the jump list of its
// taskbar button and Start entry, the tasks (ICustomDestinationList) of its AppUserModelID. Each starts
// Win.apk.exe --run <app> --view winapk-shortcut:<id> (ShortcutStore.java).

#include "host_natives.h"

#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <objbase.h>

#include "jump_list.h"

namespace winapk::host {

namespace {

std::wstring wide(JNIEnv* env, jobjectArray a, jsize i) {
    auto s = static_cast<jstring>(env->GetObjectArrayElement(a, i));
    if (!s) return {};
    const jsize n = env->GetStringLength(s);
    std::wstring out(static_cast<size_t>(n), L'\0');
    env->GetStringRegion(s, 0, n, reinterpret_cast<jchar*>(out.data()));
    env->DeleteLocalRef(s);
    return out;
}

void JNICALL Shortcuts_publish(JNIEnv* env, jclass, jobjectArray urls, jobjectArray labels, jobjectArray icons) {
    wchar_t launcher[MAX_PATH * 4];
    const DWORD n = GetEnvironmentVariableW(L"MACAPK_INSTALLHELPER", launcher, MAX_PATH * 4);
    const std::wstring apk = library_apk();
    // An app of the library only: the entry is the launcher's command for it.
    if (apk.empty() || n == 0 || n >= MAX_PATH * 4) return;
    std::vector<jump_list::Entry> entries;
    for (jsize i = 0; i < env->GetArrayLength(urls); ++i) {
        entries.push_back({wide(env, urls, i), wide(env, labels, i), wide(env, icons, i)});
    }
    const std::wstring app_id = process_app_user_model_id(), exe = launcher;
    // The list wants a single-threaded apartment, which a Java thread may not be.
    std::thread([&] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const HRESULT hr = jump_list::publish(app_id, exe, apk, entries);
        if (FAILED(hr)) {
            std::fprintf(stderr, "[win.apk] shortcuts: the jump list was not made (0x%08lx)\n",
                         static_cast<unsigned long>(hr));
        } else if (!entries.empty()) {
            std::fprintf(stderr, "[win.apk] shortcuts: %zu in the jump list\n", entries.size());
        }
        if (SUCCEEDED(co)) CoUninitialize();
    }).join();
}

const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE("com.macapk.loader.ShortcutStore", "nativePublish",
                       "([Ljava/lang/String;[Ljava/lang/String;[Ljava/lang/String;)V", Shortcuts_publish),
};

}  // namespace

HostMethods native_shortcuts_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

}  // namespace winapk::host
