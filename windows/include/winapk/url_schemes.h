// url_schemes.h -- the URL schemes installed apps take, registered with Windows for this user.
//
// On Android PackageManager indexes the BROWSABLE activities of every app, so a browser that meets
// "com.example.app:/oauth2redirect?code=..." starts the app that declares the scheme: how a sign-in in the
// browser gets back to the app. Windows' index is Software\Classes: a key named after the scheme, with a
// "URL Protocol" value and the command that takes the URL. The runtime writes an app's at its start
// (HostUrlIntake.registerAsync, NativeCocoa.setUrlSchemeDefault), as the command
//
//   "<install>\Win.apk.exe" --run "<the app's APK in the library>" --view "%1"
//
// and the launcher takes them away with the app, and all of them at the uninstall. A list of them
// (HKCU\Software\Win.apk\UrlSchemes, scheme -> APK) saves both a look through every class. A scheme another
// program has is never taken: Windows would then open that program's links in the app.
//
// Registry calls only, no lock: winapk-host-url-test runs the same code.

#pragma once

#include <string>
#include <vector>

#include <windows.h>
#include <shlobj.h>

namespace winapk::url_schemes {

inline constexpr const wchar_t* kIndex = L"Software\\Win.apk\\UrlSchemes";

enum class Owner { kNobody, kApp, kOther };

inline std::wstring read(HKEY root, const std::wstring& key, const wchar_t* value) {
    DWORD size = 0;
    if (RegGetValueW(root, key.c_str(), value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, nullptr,
                     &size) != ERROR_SUCCESS)
        return {};
    std::wstring out(size / sizeof(wchar_t) + 1, L'\0');
    size = static_cast<DWORD>(out.size() * sizeof(wchar_t));
    if (RegGetValueW(root, key.c_str(), value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, &out[0],
                     &size) != ERROR_SUCCESS)
        return {};
    out.resize(wcslen(out.c_str()));
    return out;
}

inline bool write(const std::wstring& key, const wchar_t* value, const std::wstring& text) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), value, REG_SZ, text.c_str(),
                           static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

inline std::wstring class_key(const std::wstring& scheme) { return L"Software\\Classes\\" + scheme; }

inline std::wstring run_part(const std::wstring& apk) { return L"--run \"" + apk + L"\" --view \"%1\""; }

// RFC 3986 section 3.1, which is also what makes it a key's name and nothing else.
inline bool valid(const std::wstring& scheme) {
    if (scheme.empty() || scheme.size() > 200) return false;
    for (size_t i = 0; i < scheme.size(); ++i) {
        const wchar_t c = scheme[i];
        const bool alpha = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
        if (!alpha && (i == 0 || !((c >= L'0' && c <= L'9') || c == L'+' || c == L'-' || c == L'.'))) return false;
    }
    return true;
}

// A URL of an app's own scheme, as Windows hands it to the command above: anyone may start that command, so
// nothing that could end an argument, and no web link (those are checked against the site: app_links.h). The
// app takes only what its manifest declares.
inline bool app_url(const std::wstring& url) {
    if (url.size() > 8192) return false;
    for (const wchar_t c : url)
        if (c <= L' ' || c == L'"' || c == L'\\' || c == 0x7f) return false;
    const size_t colon = url.find(L':');
    if (colon == std::wstring::npos) return false;
    const std::wstring scheme = url.substr(0, colon);
    return valid(scheme) && _wcsicmp(scheme.c_str(), L"http") != 0 && _wcsicmp(scheme.c_str(), L"https") != 0;
}

// Who takes the scheme's links now. `who`: an app's APK, or the other program's command (empty when it has none:
// a packaged app).
inline Owner owner(const std::wstring& scheme, std::wstring* who) {
    who->clear();
    const std::wstring apk = read(HKEY_CURRENT_USER, kIndex, scheme.c_str());
    const std::wstring own = read(HKEY_CURRENT_USER, class_key(scheme) + L"\\shell\\open\\command", nullptr);
    // The program the user chose for the scheme wins over the class.
    const std::wstring chosen =
        read(HKEY_CURRENT_USER,
             L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\" + scheme + L"\\UserChoice", L"ProgId");
    if (!chosen.empty() && _wcsicmp(chosen.c_str(), scheme.c_str()) != 0) {
        *who = read(HKEY_CLASSES_ROOT, chosen + L"\\shell\\open\\command", nullptr);
        return Owner::kOther;
    }
    if (!apk.empty() && own.find(run_part(apk)) != std::wstring::npos) {
        *who = apk;
        return Owner::kApp;
    }
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, class_key(scheme).c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS &&
        RegOpenKeyExW(HKEY_CLASSES_ROOT, scheme.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return Owner::kNobody;
    RegCloseKey(key);
    *who = !own.empty() ? own : read(HKEY_CLASSES_ROOT, scheme + L"\\shell\\open\\command", nullptr);
    return Owner::kOther;
}

// Gives the scheme's links to the app, unless another program has them. 0: it has them already, 1: given,
// -1: not given.
inline int give(const std::wstring& scheme, const std::wstring& launcher, const std::wstring& apk) {
    if (!valid(scheme) || launcher.empty() || apk.empty()) return -1;
    std::wstring who;
    const Owner now = owner(scheme, &who);
    if (now == Owner::kOther) return -1;
    const std::wstring key = class_key(scheme);
    const std::wstring command = L"\"" + launcher + L"\" " + run_part(apk);
    if (now == Owner::kApp && read(HKEY_CURRENT_USER, key + L"\\shell\\open\\command", nullptr) == command) return 0;
    // The list first: what a failure below leaves behind is then found and removed.
    if (!write(kIndex, scheme.c_str(), apk) || !write(key, nullptr, L"URL:" + scheme) ||
        !write(key, L"URL Protocol", L"") || !write(key + L"\\shell\\open\\command", nullptr, command))
        return -1;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return 1;
}

// Takes away the schemes the app has; an empty `apk`: every app's. A class that is no longer ours stays.
inline void take_away(const std::wstring& apk) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kIndex, 0, KEY_READ, &key) != ERROR_SUCCESS) return;
    std::vector<std::wstring> gone;
    for (DWORD i = 0;; ++i) {
        wchar_t name[256];
        DWORD n = 256;
        if (RegEnumValueW(key, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        const std::wstring has = read(HKEY_CURRENT_USER, kIndex, name);
        if (valid(name) && (apk.empty() || _wcsicmp(has.c_str(), apk.c_str()) == 0)) gone.emplace_back(name);
    }
    RegCloseKey(key);
    for (const std::wstring& scheme : gone) {
        const std::wstring has = read(HKEY_CURRENT_USER, kIndex, scheme.c_str());
        const std::wstring own = read(HKEY_CURRENT_USER, class_key(scheme) + L"\\shell\\open\\command", nullptr);
        if (own.empty() || own.find(run_part(has)) != std::wstring::npos)
            RegDeleteTreeW(HKEY_CURRENT_USER, class_key(scheme).c_str());
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kIndex, scheme.c_str());
    }
    if (!gone.empty()) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

}  // namespace winapk::url_schemes
