// host_url_test.cpp -- winapk-host-url-test: which URLs the runtime hands to Windows to open (host/host_url.h),
// and an app's URL schemes registered with Windows and taken away (winapk/url_schemes.h), on schemes of the
// test's own under HKCU. No window.
//
//   winapk-host-url-test

#include <cstdio>
#include <string>

#include "host_url.h"
#include "winapk/url_schemes.h"

namespace {

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

using winapk::host::may_open_on_host;
namespace us = winapk::url_schemes;

void test_url_schemes() {
    std::printf("an app's URL schemes\n");
    const std::wstring pid = std::to_wstring(GetCurrentProcessId());
    const std::wstring a = L"com.winapk.test-a" + pid, b = L"com.winapk.test-b" + pid, other = L"winapk.test-o" + pid;
    const std::wstring exe = L"C:\\Program Files\\Win.apk\\Win.apk.exe";
    const std::wstring one = L"C:\\test " + pid + L"\\library\\one.apk", two = L"C:\\test " + pid + L"\\library\\two.apk";
    std::wstring who;
    check("a scheme is a scheme", us::valid(L"com.example-1.app+x") && !us::valid(L"1a") && !us::valid(L"a\\b") &&
                                      !us::valid(L"a b") && !us::valid(L""));
    check("a redirect is an app's URL", us::app_url(L"com.example.app:/oauth2redirect?code=4/0A-b&state=1") &&
                                            us::app_url(L"myapp://callback#t=1"));
    check("a web link, a path, a quote, a space or a control character is not",
          !us::app_url(L"https://example.com/") && !us::app_url(L"HTTP://example.com/") && !us::app_url(L"myapp:\\\\s\\x") &&
              !us::app_url(L"myapp:/a\" --b") && !us::app_url(L"myapp:/a b") && !us::app_url(L"myapp:/a\n") &&
              !us::app_url(L"no scheme") && !us::app_url(L":/x"));
    check("nobody has it", us::owner(a, &who) == us::Owner::kNobody && who.empty());
    check("given", us::give(a, exe, one) == 1 && us::give(b, exe, one) == 1);
    check("the app has it", us::owner(a, &who) == us::Owner::kApp && who == one);
    check("Windows' command", us::read(HKEY_CURRENT_USER, us::class_key(a) + L"\\shell\\open\\command", nullptr) ==
                                  L"\"" + exe + L"\" --run \"" + one + L"\" --view \"%1\"");
    check("given again: nothing to do", us::give(a, exe, one) == 0);
    check("another app takes it", us::give(a, exe, two) == 1 && us::owner(a, &who) == us::Owner::kApp && who == two);
    us::write(us::class_key(other) + L"\\shell\\open\\command", nullptr, L"other.exe \"%1\"");
    check("another program's is left to it", us::give(other, exe, one) == -1 &&
                                                 us::owner(other, &who) == us::Owner::kOther && who == L"other.exe \"%1\"");
    us::take_away(one);
    check("the app removed: its scheme goes, the other app's stays",
          us::owner(b, &who) == us::Owner::kNobody && us::owner(a, &who) == us::Owner::kApp);
    us::write(us::class_key(a) + L"\\shell\\open\\command", nullptr, L"other.exe \"%1\"");
    us::take_away(two);
    check("a scheme another program has taken since stays",
          us::owner(a, &who) == us::Owner::kOther && us::read(HKEY_CURRENT_USER, us::kIndex, a.c_str()).empty());
    RegDeleteTreeW(HKEY_CURRENT_USER, us::class_key(a).c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, us::class_key(other).c_str());
}

}  // namespace

int main() {
    std::printf("the schemes with a host action\n");
    check("https", may_open_on_host(L"https://example.com/a?b=c#d"));
    check("http, any case", may_open_on_host(L"HTTP://example.com/"));
    check("mailto with a subject and body", may_open_on_host(L"mailto:a@example.com?subject=Hi&body=x%20y"));
    check("tel", may_open_on_host(L"tel:+972-3-555-0000"));
    check("geo", may_open_on_host(L"geo:32.08,34.78?q=Tel+Aviv"));
    check("the location settings page", may_open_on_host(L"ms-settings:privacy-location"));

    std::printf("Windows' other protocol handlers\n");
    check("search-ms", !may_open_on_host(L"search-ms:query=x&crumb=location:\\\\203.0.113.5\\share"));
    check("ms-msdt", !may_open_on_host(L"ms-msdt:/id PCWDiagnostic /skip force"));
    check("ms-officecmd", !may_open_on_host(L"ms-officecmd:{\"id\":1}"));
    check("shell", !may_open_on_host(L"shell:startup"));
    check("an app's own scheme", !may_open_on_host(L"myapp://callback?code=1"));
    check("javascript", !may_open_on_host(L"javascript:alert(1)"));

    std::printf("files and paths\n");
    check("file:", !may_open_on_host(L"file:///C:/Windows/System32/calc.exe"));
    check("FILE: in capitals", !may_open_on_host(L"FILE://server/share/x.exe"));
    check("a drive path", !may_open_on_host(L"C:\\Windows\\System32\\calc.exe"));
    check("a share", !may_open_on_host(L"\\\\server\\share\\x.exe"));
    check("a relative name", !may_open_on_host(L"calc.exe"));
    check("http without //", !may_open_on_host(L"http:calc.exe"));

    std::printf("malformed\n");
    check("empty", !may_open_on_host(L""));
    check("no scheme", !may_open_on_host(L":x"));
    check("a scheme starting with a digit", !may_open_on_host(L"1http://x"));
    check("a space in the scheme", !may_open_on_host(L"ht tp://x"));
    check("a non-ASCII letter in the scheme", !may_open_on_host(L"htt\x0440://x"));
    check("a control character", !may_open_on_host(L"https://example.com/\nx"));

    test_url_schemes();

    if (g_failures) {
        std::printf("%d FAILED\n", g_failures);
        return 1;
    }
    std::printf("ALL PASSED\n");
    return 0;
}
