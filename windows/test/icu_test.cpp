// icu_test.cpp -- libicu.so, libicuuc.so and libicui18n.so for guest code (src/bionic/icu.cpp),
// called as .NET's libSystem.Globalization.Native calls them: by name, System V.
//
// Prints ALL PASSED and exits 0 when every check passes. A Windows without
// icu.dll (before Windows 10 1903, Wine) has nothing to check: SKIPPED, exit 0.

#include "winapk/guest_abi.h"
#include "winapk/mini_bionic.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <windows.h>

#include "../src/bionic/icu_ndk.inc"

namespace {

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

template <class Sig>
struct Guest;
template <class R, class... A>
struct Guest<R(A...)> {
    using Fn = R(WINAPK_GUEST_ABI*)(A...);
};

template <class Sig>
typename Guest<Sig>::Fn icu(const char* name) {
    auto fn = reinterpret_cast<typename Guest<Sig>::Fn>(winapk::mini_bionic_resolve(name));
    if (!fn) {
        std::printf("FAIL %s not found\n", name);
        std::exit(1);
    }
    return fn;
}

}  // namespace

int main() {
    if (!LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        std::printf("SKIPPED: no icu.dll in this Windows\n");
        return 0;
    }
    check("u_strlen_72 is u_strlen",
          winapk::mini_bionic_resolve("u_strlen_72") == winapk::mini_bionic_resolve("u_strlen"));
    check("a name that is not ICU's is not found", !winapk::mini_bionic_resolve("u_no_such_function"));
    check("u_strlen", icu<int32_t(const char16_t*)>("u_strlen")(u"abc") == 3);
    check("u_toupper", icu<int32_t(int32_t)>("u_toupper")('q') == 'Q');

    // The NDK's libicu.so: every name of it Windows' icu.dll has, and a few of each kind called.
    int found = 0, absent = 0;
#define WINAPK_ICU_FIND(name, sig)                    \
    if (winapk::mini_bionic_resolve(#name)) ++found;  \
    else std::printf("     icu.dll has no %s\n", #name), ++absent;
    WINAPK_ICU_NDK_FUNCTIONS(WINAPK_ICU_FIND)
#undef WINAPK_ICU_FIND
    std::printf("     libicu.so: %d functions, %d absent\n", found, absent);
    check("libicu.so: the NDK's functions are there", found > 250);
    check("u_isalpha, u_charDirection: a Hebrew letter",
          icu<int8_t(int32_t)>("u_isalpha")(0x5d0) && icu<int32_t(int32_t)>("u_charDirection")(0x5d0) == 1);
    check("u_getNumericValue: one half", icu<double(int32_t)>("u_getNumericValue")(0xbd) == 0.5);
    {
        int32_t e = 0;
        void* bidi = icu<void*()>("ubidi_open")();
        icu<void(void*, const char16_t*, int32_t, uint8_t, uint8_t*, int32_t*)>("ubidi_setPara")(
            bidi, u"\u05d0\u05d1 ab", 5, 0xfe, nullptr, &e);
        check("ubidi: a paragraph that starts in Hebrew is right to left, its Latin run level 2",
              e <= 0 && icu<uint8_t(void*)>("ubidi_getParaLevel")(bidi) == 1 &&
                  icu<uint8_t(void*, int32_t)>("ubidi_getLevelAt")(bidi, 4) == 2 &&
                  icu<int32_t(void*, int32_t*)>("ubidi_countRuns")(bidi, &e) == 2);
        icu<void(void*)>("ubidi_close")(bidi);
        char16_t out[16] = {};
        void* t = icu<void*(const char16_t*, int32_t, int32_t, const char16_t*, int32_t, void*, int32_t*)>(
            "utrans_openU")(u"Any-Upper", -1, 0, nullptr, 0, nullptr, &e);
        std::u16string text = u"abc";
        text.resize(16);
        int32_t length = 3, limit = 3;
        icu<void(void*, char16_t*, int32_t*, int32_t, int32_t, int32_t*, int32_t*)>("utrans_transUChars")(
            t, &text[0], &length, 16, 0, &limit, &e);
        check("utrans_transUChars: seven arguments", e <= 0 && length == 3 && text.substr(0, 3) == u"ABC");
        icu<void(void*)>("utrans_close")(t);
        check("u_strToUpper", icu<int32_t(char16_t*, int32_t, const char16_t*, int32_t, const char*, int32_t*)>(
                                  "u_strToUpper")(out, 16, u"stra\u00dfe", -1, "de", &e) == 7 && out[5] == u'S');
    }

    int32_t err = 0;
    void* coll = icu<void*(const char*, int32_t*)>("ucol_open")("en_US", &err);
    check("ucol_open", coll && err <= 0);
    auto strcoll = icu<int32_t(void*, const char16_t*, int32_t, const char16_t*, int32_t)>("ucol_strcoll");
    check("ucol_strcoll: a < B", strcoll(coll, u"a", 1, u"B", 1) == -1);
    check("ucol_strcoll: b > a", strcoll(coll, u"b", 1, u"a", 1) == 1);

    // Seven arguments, the last on the stack: the first match of "cd" in "abcd".
    void* search = icu<void*(const char16_t*, int32_t, const char16_t*, int32_t, void*, void*, int32_t*)>(
        "usearch_openFromCollator")(u"cd", 2, u"abcd", 4, coll, nullptr, &err);
    check("usearch_openFromCollator", search && err <= 0);
    check("usearch_first", icu<int32_t(void*, int32_t*)>("usearch_first")(search, &err) == 2);
    icu<void(void*)>("usearch_close")(search);
    icu<void(void*)>("ucol_close")(coll);

    // A double in, and eight arguments: 2001-09-09T01:46:40Z.
    const std::u16string pattern = u"yyyy-MM-dd HH:mm";
    void* fmt = icu<void*(int32_t, int32_t, const char*, const char16_t*, int32_t, const char16_t*, int32_t, int32_t*)>(
        "udat_open")(-2, -2, "en_US", u"UTC", -1, pattern.c_str(), static_cast<int32_t>(pattern.size()), &err);
    check("udat_open", fmt && err <= 0);
    char16_t text[64] = {};
    const int32_t n = icu<int32_t(void*, double, char16_t*, int32_t, void*, int32_t*)>("udat_format")(
        fmt, 1000000000000.0, text, 64, nullptr, &err);
    check("udat_format", n == 16 && std::u16string(text) == u"2001-09-09 01:46");
    icu<void(void*)>("udat_close")(fmt);

    // A double out.
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const double now =
        static_cast<double>((static_cast<uint64_t>(ft.dwHighDateTime) << 32 | ft.dwLowDateTime) / 10000) - 11644473600000.0;
    const double got = icu<double()>("ucal_getNow")();
    check("ucal_getNow", got > now - 5000 && got < now + 5000);

    std::printf(g_failures ? "%d FAILED\n" : "ALL PASSED\n", g_failures);
    return g_failures ? 1 : 0;
}
