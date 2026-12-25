// jump_list_test.cpp -- winapk-jump-list-test: an app's shortcuts as its jump list (host/jump_list.h).
//
//   winapk-jump-list-test
//
// Publishes two tasks for an AppUserModelID of its own, finds their commands and labels in the file Windows
// keeps the list in, publishes one, then none, which takes the file away. Wine has no jump lists: skipped there.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

#include <shlobj.h>

#include "jump_list.h"

namespace fs = std::filesystem;
using winapk::host::jump_list::Entry;
using winapk::host::jump_list::publish;

namespace {

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

std::set<fs::path> lists() {
    std::set<fs::path> out;
    PWSTR recent = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Recent, 0, nullptr, &recent))) return out;
    std::error_code ec;
    for (fs::directory_iterator it(fs::path(recent) / L"CustomDestinations", ec), end; !ec && it != end;
         it.increment(ec))
        out.insert(it->path());
    CoTaskMemFree(recent);
    return out;
}

bool holds(const fs::path& file, const std::wstring& text) {
    std::ifstream f(file, std::ios::binary);
    const std::string all{std::istreambuf_iterator<char>(f), {}};
    return all.find(std::string(reinterpret_cast<const char*>(text.data()), text.size() * 2)) != std::string::npos;
}

}  // namespace

int main() {
    if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) {
        std::printf("  [SKIP] Wine has no jump lists\n");
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const std::wstring id = L"WinApk.Test.JumpList." + std::to_wstring(GetCurrentProcessId());
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring apk = L"C:\\a folder\\app.apk";
    const std::set<fs::path> before = lists();

    const HRESULT hr = publish(id, exe, apk,
                               {{L"winapk-shortcut:compose", L"Compose a message", L""},
                                {L"winapk-shortcut:a%20b", L"\u05D7\u05D3\u05E9", L""}});
    std::printf("  publish: 0x%08lx\n", static_cast<unsigned long>(hr));
    check("two tasks are published", SUCCEEDED(hr));
    fs::path made;
    for (const fs::path& p : lists())
        if (!before.count(p)) made = p;
    check("Windows keeps a list for the app", !made.empty());
    check("a task runs the app with the shortcut",
          holds(made, L"--run \"" + apk + L"\" --view \"winapk-shortcut:compose\"") &&
              holds(made, L"--view \"winapk-shortcut:a%20b\""));
    check("a task has its label", holds(made, L"Compose a message") && holds(made, L"\u05D7\u05D3\u05E9"));

    check("one task is published over them",
          SUCCEEDED(publish(id, exe, apk, {{L"winapk-shortcut:other", L"Other", L""}})));
    check("the earlier tasks are gone",
          holds(made, L"winapk-shortcut:other") && !holds(made, L"winapk-shortcut:compose"));

    check("no task takes the list away", SUCCEEDED(publish(id, exe, apk, {})));
    check("nothing of it is left", !holds(made, L"winapk-shortcut:"));
    CoUninitialize();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
