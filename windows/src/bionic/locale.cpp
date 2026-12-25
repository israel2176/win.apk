// locale.cpp -- <locale.h>, multibyte conversion and the wide-character
// functions beyond the basics in string.cpp, for guest code.
//
// Bionic has two locales, "C" and "C.UTF-8", and its multibyte functions are
// UTF-8 in both. libc++ (libc++_shared.so, linked into most NDK apps) builds
// its std::locale on newlocale/uselocale and the *_l functions, so those must
// exist, but they only need to describe that one locale. The *_l variants of
// the string.h and ctype.h functions are aliases in string.cpp: the locale
// argument comes last, so the plain function ignores it.
//
// wchar_t is 32 bits (UTF-32) for the guest, so none of this is the CRT's.

#include "bionic_internal.h"

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>

namespace winapk::bionic {

namespace {

using wchar32 = char32_t;

// ---- <locale.h> ---------------------------------------------------------------
// Bionic's two locales: "C" (or "POSIX") and "C.UTF-8" (or "en_US.UTF-8", or ""). They differ in
// MB_CUR_MAX alone, 1 and 4: the multibyte functions read UTF-8 in both. A locale_t is one of the
// two; LC_GLOBAL_LOCALE, (locale_t)-1, is the one setlocale chose.
struct GuestLocale {
    size_t mb_cur_max;
};
GuestLocale g_c_locale{1}, g_utf8_locale{4};
std::atomic<bool> g_global_utf8{true};
void* const kGlobalLocale = reinterpret_cast<void*>(-1);
thread_local void* t_locale = kGlobalLocale;
bool utf8_locale(const char* name) { return !*name || std::strstr(name, "UTF-8") || std::strstr(name, "utf8"); }

bool known_locale(const char* name) {
    return !name || !*name || !std::strcmp(name, "C") || !std::strcmp(name, "POSIX") ||
           !std::strcmp(name, "C.UTF-8") || !std::strcmp(name, "en_US.UTF-8") || !std::strcmp(name, "C.utf8");
}

WINAPK_GUEST_ABI char* g_setlocale(int category, const char* name) {
    static char utf8[] = "C.UTF-8", c[] = "C";
    if (category < 0 || category > 12) {
        *guest_errno() = kEINVAL;
        return nullptr;
    }
    if (!known_locale(name)) {
        *guest_errno() = kENOENT;
        return nullptr;
    }
    if (name) g_global_utf8 = utf8_locale(name);
    return g_global_utf8 ? utf8 : c;
}
WINAPK_GUEST_ABI void* g_newlocale(int mask, const char* name, void*) {
    if ((mask & ~0x1fff) != 0 || !name) {  // LC_ALL_MASK: the thirteen categories
        *guest_errno() = kEINVAL;
        return nullptr;
    }
    if (!known_locale(name)) {
        *guest_errno() = kENOENT;
        return nullptr;
    }
    return utf8_locale(name) ? &g_utf8_locale : &g_c_locale;
}
WINAPK_GUEST_ABI void* g_duplocale(void* loc) {
    if (loc == kGlobalLocale) return g_global_utf8 ? &g_utf8_locale : &g_c_locale;
    return loc;
}
WINAPK_GUEST_ABI void g_freelocale(void*) {}
WINAPK_GUEST_ABI void* g_uselocale(void* loc) {
    void* old = t_locale;
    if (loc) t_locale = loc;
    return old;
}

// Bionic's struct lconv, with the "C" locale's values (CHAR_MAX = "not
// available").
struct GuestLconv {
    char* decimal_point;
    char* thousands_sep;
    char* grouping;
    char* int_curr_symbol;
    char* currency_symbol;
    char* mon_decimal_point;
    char* mon_thousands_sep;
    char* mon_grouping;
    char* positive_sign;
    char* negative_sign;
    char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space,
        p_sign_posn, n_sign_posn, int_p_cs_precedes, int_p_sep_by_space, int_n_cs_precedes,
        int_n_sep_by_space, int_p_sign_posn, int_n_sign_posn;
};
WINAPK_GUEST_ABI GuestLconv* g_localeconv() {
    static char dot[] = ".", empty[] = "";
    static GuestLconv lc{dot,   empty, empty, empty, empty, empty, empty, empty, empty, empty,
                         CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
                         CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX};
    return &lc;
}
WINAPK_GUEST_ABI size_t g_ctype_get_mb_cur_max() {
    if (t_locale == kGlobalLocale) return g_global_utf8 ? 4 : 1;
    return static_cast<GuestLocale*>(t_locale)->mb_cur_max;
}

// ---- UTF-8 <-> UTF-32 ----------------------------------------------------------
// Bionic's mbstate_t is 4 bytes; a pending partial sequence is kept in it as
// up to 3 bytes plus their count in the last byte.
struct MbState {
    unsigned char seq[3];
    unsigned char count;
};
constexpr size_t kIllegal = static_cast<size_t>(-1);
constexpr size_t kIncomplete = static_cast<size_t>(-2);

size_t sequence_length(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xe0) == 0xc0) return c >= 0xc2 ? 2 : 0;
    if ((c & 0xf0) == 0xe0) return 3;
    if ((c & 0xf8) == 0xf0) return c <= 0xf4 ? 4 : 0;
    return 0;
}

// Decodes one character from `s` (at most `n` bytes), continuing the partial
// sequence in `st`. Returns the bytes consumed from `s`, 0 for NUL, or
// kIllegal / kIncomplete like mbrtowc.
size_t decode(wchar32* out, const char* s, size_t n, MbState* st) {
    unsigned char buf[4];
    size_t have = st->count;
    std::memcpy(buf, st->seq, have);
    size_t used = 0;
    if (have == 0) {
        if (n == 0) return kIncomplete;
        buf[0] = static_cast<unsigned char>(s[0]);
        have = used = 1;
    }
    const size_t len = sequence_length(buf[0]);
    if (len == 0) {
        st->count = 0;
        *guest_errno() = 84;  // EILSEQ
        return kIllegal;
    }
    while (have < len && used < n) {
        const unsigned char c = static_cast<unsigned char>(s[used]);
        if ((c & 0xc0) != 0x80) {
            st->count = 0;
            *guest_errno() = 84;
            return kIllegal;
        }
        buf[have++] = c;
        ++used;
    }
    if (have < len) {
        std::memcpy(st->seq, buf, have);
        st->count = static_cast<unsigned char>(have);
        return kIncomplete;
    }
    st->count = 0;
    char32_t c;
    switch (len) {
        case 1: c = buf[0]; break;
        case 2: c = ((buf[0] & 0x1f) << 6) | (buf[1] & 0x3f); break;
        case 3: c = ((buf[0] & 0x0f) << 12) | ((buf[1] & 0x3f) << 6) | (buf[2] & 0x3f); break;
        default:
            c = ((buf[0] & 0x07) << 18) | ((buf[1] & 0x3f) << 12) | ((buf[2] & 0x3f) << 6) | (buf[3] & 0x3f);
            break;
    }
    // Overlong forms, surrogates and values past U+10FFFF are illegal.
    if ((len == 3 && c < 0x800) || (len == 4 && (c < 0x10000 || c > 0x10ffff)) || (c >= 0xd800 && c <= 0xdfff)) {
        *guest_errno() = 84;
        return kIllegal;
    }
    if (out) *out = c;
    return c == 0 ? 0 : used;
}

// Encodes `c` into `s` (4 bytes of room). Returns the length or kIllegal.
size_t encode(char* s, wchar32 c) {
    if (c < 0x80) {
        s[0] = static_cast<char>(c);
        return 1;
    }
    if (c < 0x800) {
        s[0] = static_cast<char>(0xc0 | (c >> 6));
        s[1] = static_cast<char>(0x80 | (c & 0x3f));
        return 2;
    }
    if (c >= 0xd800 && c <= 0xdfff) {
        *guest_errno() = 84;
        return kIllegal;
    }
    if (c < 0x10000) {
        s[0] = static_cast<char>(0xe0 | (c >> 12));
        s[1] = static_cast<char>(0x80 | ((c >> 6) & 0x3f));
        s[2] = static_cast<char>(0x80 | (c & 0x3f));
        return 3;
    }
    if (c <= 0x10ffff) {
        s[0] = static_cast<char>(0xf0 | (c >> 18));
        s[1] = static_cast<char>(0x80 | ((c >> 12) & 0x3f));
        s[2] = static_cast<char>(0x80 | ((c >> 6) & 0x3f));
        s[3] = static_cast<char>(0x80 | (c & 0x3f));
        return 4;
    }
    *guest_errno() = 84;
    return kIllegal;
}

MbState* state_or(void* ps, MbState* fallback) { return ps ? static_cast<MbState*>(ps) : fallback; }

WINAPK_GUEST_ABI size_t g_mbrtowc(wchar32* pwc, const char* s, size_t n, void* ps) {
    static thread_local MbState internal;
    MbState* st = state_or(ps, &internal);
    if (!s) {  // resets the state, like mbrtowc(NULL, "", 1, ps)
        st->count = 0;
        return 0;
    }
    if (n == 0) return 0;  // Bionic's answer for no bytes at all, not "incomplete"
    return decode(pwc, s, n, st);
}
WINAPK_GUEST_ABI size_t g_mbrlen(const char* s, size_t n, void* ps) {
    static thread_local MbState internal;
    return g_mbrtowc(nullptr, s, n, state_or(ps, &internal));
}
WINAPK_GUEST_ABI int g_mbtowc(wchar32* pwc, const char* s, size_t n) {
    if (!s || n == 0) return 0;  // UTF-8 has no shift state; no bytes are no character
    MbState st{};
    const size_t r = decode(pwc, s, n, &st);
    if (r == kIllegal || r == kIncomplete) {
        *guest_errno() = 84;
        return -1;
    }
    return static_cast<int>(r);
}
WINAPK_GUEST_ABI int g_mblen(const char* s, size_t n) { return g_mbtowc(nullptr, s, n); }
WINAPK_GUEST_ABI int g_mbsinit(const void* ps) { return !ps || static_cast<const MbState*>(ps)->count == 0; }

// True, with EILSEQ, when `ps` holds the start of a character mbrtowc was reading: no wide character
// can be written from there.
bool mid_character(const void* ps) {
    if (!ps || static_cast<const MbState*>(ps)->count == 0) return false;
    *guest_errno() = kEILSEQ;
    return true;
}
WINAPK_GUEST_ABI size_t g_wcrtomb(char* s, wchar32 c, void* ps) {
    char buf[4];
    if (mid_character(ps)) return kIllegal;
    if (!s) return 1;  // resets the state
    const size_t n = encode(buf, c);
    if (n != kIllegal) std::memcpy(s, buf, n);
    return n;
}
// Without a character or for a NUL the state is the initial one again; a state that is mid-character
// otherwise is an error, and reset too.
WINAPK_GUEST_ABI size_t g_c32rtomb(char* s, wchar32 c, void* ps) {
    static thread_local MbState internal;
    MbState* st = state_or(ps, &internal);
    if (!s || c == 0) {
        *st = {};
        if (s) *s = '\0';
        return 1;
    }
    if (mid_character(st)) {
        *st = {};
        return kIllegal;
    }
    return g_wcrtomb(s, c, nullptr);
}
WINAPK_GUEST_ABI int g_wctomb(char* s, wchar32 c) {
    if (!s) return 0;
    const size_t n = g_wcrtomb(s, c, nullptr);
    return n == kIllegal ? -1 : static_cast<int>(n);
}
WINAPK_GUEST_ABI wchar32 g_btowc(int c) { return (c >= 0 && c < 0x80) ? static_cast<wchar32>(c) : 0xffffffffu; }
WINAPK_GUEST_ABI int g_wctob(wchar32 c) { return c < 0x80 ? static_cast<int>(c) : -1; }

// mbsnrtowcs: at most `nms` bytes of `*src`, at most `len` characters to `dst`
// (all of them if `dst` is null, then `*src` is not advanced).
WINAPK_GUEST_ABI size_t g_mbsnrtowcs(wchar32* dst, const char** src, size_t nms, size_t len, void* ps) {
    static thread_local MbState internal;
    MbState* st = state_or(ps, &internal);
    const char* s = *src;
    size_t out = 0;
    while (!dst || out < len) {
        wchar32 c;
        const size_t r = decode(&c, s, nms, st);
        if (r == kIllegal) {
            if (dst) *src = s;
            return kIllegal;
        }
        if (r == kIncomplete) {
            s += nms;
            break;
        }
        if (r == 0) {  // the terminating NUL
            if (dst) {
                dst[out] = 0;
                *src = nullptr;
            }
            return out;
        }
        if (dst) dst[out] = c;
        ++out;
        s += r;
        nms -= r;
    }
    if (dst) *src = s;
    return out;
}
WINAPK_GUEST_ABI size_t g_mbsrtowcs(wchar32* dst, const char** src, size_t len, void* ps) {
    return g_mbsnrtowcs(dst, src, SIZE_MAX, len, ps);
}
WINAPK_GUEST_ABI size_t g_mbstowcs(wchar32* dst, const char* src, size_t len) {
    MbState st{};
    return g_mbsnrtowcs(dst, &src, SIZE_MAX, len, &st);
}

// wcsnrtombs: at most `nwc` characters of `*src`, at most `len` bytes to `dst`
// (all of them if `dst` is null). A character that does not fit stops it.
WINAPK_GUEST_ABI size_t g_wcsnrtombs(char* dst, const wchar32** src, size_t nwc, size_t len, void* ps) {
    if (mid_character(ps)) return kIllegal;
    const wchar32* s = *src;
    size_t out = 0;
    for (; nwc > 0; ++s, --nwc) {
        char buf[4];
        if (*s == 0) {
            if (dst) {
                if (out >= len) break;
                dst[out] = 0;
                *src = nullptr;
            }
            return out;
        }
        const size_t n = encode(buf, *s);
        if (n == kIllegal) {
            if (dst) *src = s;
            return kIllegal;
        }
        if (dst) {
            if (out + n > len) break;
            std::memcpy(dst + out, buf, n);
        }
        out += n;
    }
    if (dst) *src = s;
    return out;
}
WINAPK_GUEST_ABI size_t g_wcsrtombs(char* dst, const wchar32** src, size_t len, void* ps) {
    return g_wcsnrtombs(dst, src, SIZE_MAX, len, ps);
}
WINAPK_GUEST_ABI size_t g_wcstombs(char* dst, const wchar32* src, size_t len) {
    return g_wcsnrtombs(dst, &src, SIZE_MAX, len, nullptr);
}

// ---- <wctype.h> ----------------------------------------------------------------
// As Bionic's (libc/bionic/wctype.cpp): ICU's properties of the character, in every locale. ICU is
// Windows' (icu.cpp). Without it, before Windows 10 1903, ASCII and Latin-1 are known, and any other
// character is a letter with no case.
bool latin1_letter(wchar32 c) { return c >= 0xc0 && c <= 0xff && c != 0xd7 && c != 0xf7; }
bool latin1_space(wchar32 c) {
    return c == ' ' || (c >= '\t' && c <= '\r') || c == 0x85 || c == 0xa0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}
bool latin1_control(wchar32 c) { return c < 0x20 || (c >= 0x7f && c < 0xa0) || c > 0x10ffff; }
bool latin1_upper(wchar32 c) { return (c >= 'A' && c <= 'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7); }
bool latin1_lower(wchar32 c) { return (c >= 'a' && c <= 'z') || (c >= 0xdf && c <= 0xff && c != 0xf7); }
bool latin1_digit(wchar32 c) { return c >= '0' && c <= '9'; }
bool latin1_alpha(wchar32 c) {
    return (c < 0x80 && (latin1_upper(c) || latin1_lower(c))) || latin1_letter(c) || (c > 0xff && c <= 0x10ffff);
}
bool latin1_graph(wchar32 c) { return !latin1_control(c) && !latin1_space(c); }

// A property of ICU's (UProperty) for a character past ASCII, whose classes need no lookup.
int property_or(wchar32 c, int32_t property, bool without_icu) {
    if (c < 0x80) return without_icu;
    using Fn = int8_t(WINAPK_GUEST_ABI*)(int32_t, int32_t);
    static const auto has = reinterpret_cast<Fn>(icu_resolve("u_hasBinaryProperty"));
    return has ? has(static_cast<int32_t>(c), property) : without_icu;
}
WINAPK_GUEST_ABI int g_iswalpha(wchar32 c) { return property_or(c, 0, latin1_alpha(c)); }
WINAPK_GUEST_ABI int g_iswlower(wchar32 c) { return property_or(c, 22, latin1_lower(c)); }
WINAPK_GUEST_ABI int g_iswupper(wchar32 c) { return property_or(c, 30, latin1_upper(c)); }
WINAPK_GUEST_ABI int g_iswspace(wchar32 c) { return property_or(c, 31, latin1_space(c)); }
WINAPK_GUEST_ABI int g_iswalnum(wchar32 c) { return property_or(c, 44, latin1_alpha(c) || latin1_digit(c)); }
WINAPK_GUEST_ABI int g_iswblank(wchar32 c) { return property_or(c, 45, c == ' ' || c == '\t'); }
WINAPK_GUEST_ABI int g_iswgraph(wchar32 c) { return property_or(c, 46, latin1_graph(c)); }
WINAPK_GUEST_ABI int g_iswprint(wchar32 c) { return property_or(c, 47, !latin1_control(c)); }
WINAPK_GUEST_ABI int g_iswxdigit(wchar32 c) {
    return property_or(c, 48, latin1_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
}
using CharacterTest = int8_t(WINAPK_GUEST_ABI*)(int32_t);
WINAPK_GUEST_ABI int g_iswcntrl(wchar32 c) {
    static const auto type = reinterpret_cast<CharacterTest>(icu_resolve("u_charType"));
    return c >= 0x80 && type ? type(static_cast<int32_t>(c)) == 15 : latin1_control(c);  // U_CONTROL_CHAR
}
WINAPK_GUEST_ABI int g_iswdigit(wchar32 c) {
    static const auto digit = reinterpret_cast<CharacterTest>(icu_resolve("u_isdigit"));
    return c >= 0x80 && digit ? digit(static_cast<int32_t>(c)) : latin1_digit(c);
}
WINAPK_GUEST_ABI int g_iswpunct(wchar32 c) {
    static const auto punct = reinterpret_cast<CharacterTest>(icu_resolve("u_ispunct"));
    if (c >= 0x80 && punct) return punct(static_cast<int32_t>(c));
    return latin1_graph(c) && !latin1_alpha(c) && !latin1_digit(c);
}
using CharacterMap = int32_t(WINAPK_GUEST_ABI*)(int32_t);
WINAPK_GUEST_ABI wchar32 g_towupper(wchar32 c) {
    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 0x20 : c;
    static const auto upper = reinterpret_cast<CharacterMap>(icu_resolve("u_toupper"));
    if (upper) return static_cast<wchar32>(upper(static_cast<int32_t>(c)));
    return c >= 0xe0 && c <= 0xfe && c != 0xf7 ? c - 0x20 : c;
}
WINAPK_GUEST_ABI wchar32 g_towlower(wchar32 c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 0x20 : c;
    static const auto lower = reinterpret_cast<CharacterMap>(icu_resolve("u_tolower"));
    if (lower) return static_cast<wchar32>(lower(static_cast<int32_t>(c)));
    return c >= 0xc0 && c <= 0xde && c != 0xd7 ? c + 0x20 : c;
}

// wctype/iswctype: Bionic's wctype_t values are 1 + the class index below.
const char* const kClasses[] = {"alnum", "alpha", "blank", "cntrl", "digit", "graph",
                                "lower", "print", "punct", "space", "upper", "xdigit"};
WINAPK_GUEST_ABI glong g_wctype(const char* name) {
    for (size_t i = 0; i < sizeof(kClasses) / sizeof(kClasses[0]); ++i) {
        if (!std::strcmp(name, kClasses[i])) return static_cast<glong>(i + 1);
    }
    return 0;
}
WINAPK_GUEST_ABI int g_iswctype(wchar32 c, glong type) {
    using F = int(WINAPK_GUEST_ABI*)(wchar32);
    static const F kTests[] = {g_iswalnum, g_iswalpha, g_iswblank, g_iswcntrl, g_iswdigit, g_iswgraph,
                               g_iswlower, g_iswprint, g_iswpunct, g_iswspace, g_iswupper, g_iswxdigit};
    if (type < 1 || type > 12) return 0;
    return kTests[type - 1](c);
}

// ---- more of <wchar.h> -----------------------------------------------------------
WINAPK_GUEST_ABI size_t g_wcsnlen(const wchar32* s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) ++i;
    return i;
}
WINAPK_GUEST_ABI int g_wcsncmp(const wchar32* a, const wchar32* b, size_t n) {
    for (; n > 0; ++a, ++b, --n) {
        if (*a != *b) return *a < *b ? -1 : 1;
        if (!*a) return 0;
    }
    return 0;
}
WINAPK_GUEST_ABI int g_wcscoll(const wchar32* a, const wchar32* b) { return g_wcsncmp(a, b, SIZE_MAX); }
// wcscasecmp and wcsncasecmp: the characters compared as towlower gives them, the difference of the
// first two that differ.
WINAPK_GUEST_ABI int g_wcsncasecmp(const wchar32* a, const wchar32* b, size_t n) {
    for (; n > 0; ++a, ++b, --n) {
        const wchar32 x = g_towlower(*a), y = g_towlower(*b);
        if (x != y) return static_cast<int>(x) - static_cast<int>(y);
        if (!x) return 0;
    }
    return 0;
}
WINAPK_GUEST_ABI int g_wcscasecmp(const wchar32* a, const wchar32* b) { return g_wcsncasecmp(a, b, SIZE_MAX); }
WINAPK_GUEST_ABI size_t g_wcsxfrm(wchar32* d, const wchar32* s, size_t n) {
    const size_t len = g_wcsnlen(s, SIZE_MAX);
    if (n > 0) {
        const size_t copy = len < n ? len : n - 1;
        std::memcpy(d, s, copy * sizeof(wchar32));
        d[copy] = 0;
    }
    return len;
}
WINAPK_GUEST_ABI wchar32* g_wcschr(const wchar32* s, wchar32 c) {
    for (;; ++s) {
        if (*s == c) return const_cast<wchar32*>(s);
        if (!*s) return nullptr;
    }
}
WINAPK_GUEST_ABI wchar32* g_wcsrchr(const wchar32* s, wchar32 c) {
    const wchar32* last = nullptr;
    for (;; ++s) {
        if (*s == c) last = s;
        if (!*s) return const_cast<wchar32*>(last);
    }
}
WINAPK_GUEST_ABI wchar32* g_wcsstr(const wchar32* h, const wchar32* n) {
    const size_t nl = g_wcsnlen(n, SIZE_MAX);
    if (nl == 0) return const_cast<wchar32*>(h);
    for (; *h; ++h) {
        if (g_wcsncmp(h, n, nl) == 0) return const_cast<wchar32*>(h);
    }
    return nullptr;
}
WINAPK_GUEST_ABI wchar32* g_wcsncpy(wchar32* d, const wchar32* s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; ++i) d[i] = s[i];
    for (; i < n; ++i) d[i] = 0;
    return d;
}
WINAPK_GUEST_ABI wchar32* g_wcscat(wchar32* d, const wchar32* s) {
    wchar32* end = d + g_wcsnlen(d, SIZE_MAX);
    while ((*end++ = *s++)) {}
    return d;
}
WINAPK_GUEST_ABI size_t g_wcslcpy(wchar32* d, const wchar32* s, size_t n) {
    const size_t len = g_wcsnlen(s, SIZE_MAX);
    if (n > 0) {
        const size_t copy = len < n ? len : n - 1;
        std::memcpy(d, s, copy * sizeof(wchar32));
        d[copy] = 0;
    }
    return len;
}
WINAPK_GUEST_ABI size_t g_wcslcat(wchar32* d, const wchar32* s, size_t n) {
    const size_t dl = g_wcsnlen(d, n);
    if (dl == n) return n + g_wcsnlen(s, SIZE_MAX);
    return dl + g_wcslcpy(d + dl, s, n - dl);
}

// wcsto*: the number is ASCII, so it is narrowed and handed to the CRT; the
// end pointer is mapped back by offset.
template <typename T, typename F>
T wide_number(const wchar32* s, wchar32** end, F convert) {
    std::string narrow;
    for (const wchar32* p = s; *p && *p < 0x80; ++p) narrow.push_back(static_cast<char>(*p));
    char* e = nullptr;
    errno = 0;
    T v = convert(narrow.c_str(), &e);
    if (errno) set_errno_from_crt(errno);
    if (end) *end = const_cast<wchar32*>(s + (e - narrow.c_str()));
    return v;
}
WINAPK_GUEST_ABI glong g_wcstol(const wchar32* s, wchar32** e, int b) {
    return wide_number<long long>(s, e, [b](const char* n, char** x) { return guest_strtoll(n, x, b); });
}
WINAPK_GUEST_ABI long long g_wcstoll(const wchar32* s, wchar32** e, int b) {
    return wide_number<long long>(s, e, [b](const char* n, char** x) { return guest_strtoll(n, x, b); });
}
WINAPK_GUEST_ABI gulong g_wcstoul(const wchar32* s, wchar32** e, int b) {
    return wide_number<unsigned long long>(s, e, [b](const char* n, char** x) { return guest_strtoull(n, x, b); });
}
WINAPK_GUEST_ABI unsigned long long g_wcstoull(const wchar32* s, wchar32** e, int b) {
    return wide_number<unsigned long long>(s, e, [b](const char* n, char** x) { return guest_strtoull(n, x, b); });
}
WINAPK_GUEST_ABI double g_wcstod(const wchar32* s, wchar32** e) {
    return wide_number<double>(s, e, [](const char* n, char** x) { return std::strtod(n, x); });
}
WINAPK_GUEST_ABI float g_wcstof(const wchar32* s, wchar32** e) {
    return wide_number<float>(s, e, [](const char* n, char** x) { return std::strtof(n, x); });
}
WINAPK_GUEST_ABI GuestQuad g_wcstold(const wchar32* s, wchar32** e) {
    return wide_number<GuestQuad>(s, e, [](const char* n, char** x) { return guest_strtold(n, x); });
}

// Bionic's _ctype_ (OpenBSD gen/ctype_.c): a pointer to a 1 + 256 entry class
// table indexed by c + 1. Guest code built against Bionic's <ctype.h> inlines
// it (isalnum is `_ctype_[c + 1] & (_U|_L|_N)`), so a zeroed stand-in is a null
// pointer and the first classified character faults. Upper 128 entries are 0.
constexpr char kCtU = 0x01, kCtL = 0x02, kCtN = 0x04, kCtS = 0x08, kCtP = 0x10, kCtC = 0x20, kCtX = 0x40,
               kCtB = static_cast<char>(0x80);
const char g_c_ctype[1 + 256] = {
    0,
    kCtC, kCtC, kCtC, kCtC, kCtC, kCtC, kCtC, kCtC,
    kCtC, kCtC | kCtS, kCtC | kCtS, kCtC | kCtS, kCtC | kCtS, kCtC | kCtS, kCtC, kCtC,
    kCtC, kCtC, kCtC, kCtC, kCtC, kCtC, kCtC, kCtC,
    kCtC, kCtC, kCtC, kCtC, kCtC, kCtC, kCtC, kCtC,
    kCtS | kCtB, kCtP, kCtP, kCtP, kCtP, kCtP, kCtP, kCtP,
    kCtP, kCtP, kCtP, kCtP, kCtP, kCtP, kCtP, kCtP,
    kCtN, kCtN, kCtN, kCtN, kCtN, kCtN, kCtN, kCtN,
    kCtN, kCtN, kCtP, kCtP, kCtP, kCtP, kCtP, kCtP,
    kCtP, kCtU | kCtX, kCtU | kCtX, kCtU | kCtX, kCtU | kCtX, kCtU | kCtX, kCtU | kCtX, kCtU,
    kCtU, kCtU, kCtU, kCtU, kCtU, kCtU, kCtU, kCtU,
    kCtU, kCtU, kCtU, kCtU, kCtU, kCtU, kCtU, kCtU,
    kCtU, kCtU, kCtU, kCtP, kCtP, kCtP, kCtP, kCtP,
    kCtP, kCtL | kCtX, kCtL | kCtX, kCtL | kCtX, kCtL | kCtX, kCtL | kCtX, kCtL | kCtX, kCtL,
    kCtL, kCtL, kCtL, kCtL, kCtL, kCtL, kCtL, kCtL,
    kCtL, kCtL, kCtL, kCtL, kCtL, kCtL, kCtL, kCtL,
    kCtL, kCtL, kCtL, kCtP, kCtP, kCtP, kCtP, kCtC,
};
const char* g_ctype = g_c_ctype;

// nl_langinfo, as Bionic answers it for its one locale (C.UTF-8); the items are <langinfo.h>'s, 1 to
// 55 in this order. Missing, it answered null through the loader's fallback, which callers hand
// straight to strcmp or iconv_open.
WINAPK_GUEST_ABI const char* g_nl_langinfo(int item) {
    static const char* const kItems[] = {
        "",  // 0 is no item
        "UTF-8", "%F %T %z", "%F", "%T", "%I:%M:%S %p", "AM", "PM",                      // CODESET .. PM_STR
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",     // DAY_1 .. DAY_7
        "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat",                                  // ABDAY_1 .. ABDAY_7
        "January", "February", "March", "April", "May", "June", "July", "August", "September", "October",
        "November", "December",                                                           // MON_1 .. MON_12
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",  // ABMON_1 .. ABMON_12
        "", "", "", "", "",                                 // ERA, ERA_D_FMT, ERA_D_T_FMT, ERA_T_FMT, ALT_DIGITS
        ".", "", "^[yY]", "^[nN]", "",                      // RADIXCHAR, THOUSEP, YESEXPR, NOEXPR, CRNCYSTR
    };
    const size_t count = sizeof(kItems) / sizeof(kItems[0]);
    return item > 0 && static_cast<size_t>(item) < count ? kItems[item] : "";
}

// ---- more of <wchar.h>, as OpenBSD's functions Bionic builds ---------------------------------
WINAPK_GUEST_ABI wchar32* g_wcpcpy(wchar32* d, const wchar32* s) {
    for (; (*d = *s) != 0; ++d, ++s) {
    }
    return d;
}
WINAPK_GUEST_ABI wchar32* g_wcpncpy(wchar32* d, const wchar32* s, size_t n) {
    for (; n > 0; --n, ++d, ++s) {
        if ((*d = *s) == 0) {
            wchar32* const end = d;
            while (--n > 0) *++d = 0;  // pads with zeros, and returns the first of them
            return end;
        }
    }
    return d;
}
WINAPK_GUEST_ABI wchar32* g_wcsncat(wchar32* d, const wchar32* s, size_t n) {
    wchar32* p = d;
    while (*p) ++p;
    for (; n > 0 && *s; --n) *p++ = *s++;
    *p = 0;
    return d;
}
WINAPK_GUEST_ABI size_t g_wcsspn(const wchar32* s, const wchar32* accept) {
    const wchar32* p = s;
    for (; *p; ++p) {
        const wchar32* a = accept;
        while (*a && *a != *p) ++a;
        if (!*a) break;
    }
    return static_cast<size_t>(p - s);
}
WINAPK_GUEST_ABI size_t g_wcscspn(const wchar32* s, const wchar32* reject) {
    const wchar32* p = s;
    for (; *p; ++p) {
        for (const wchar32* r = reject; *r; ++r) {
            if (*r == *p) return static_cast<size_t>(p - s);
        }
    }
    return static_cast<size_t>(p - s);
}
WINAPK_GUEST_ABI wchar32* g_wcspbrk(const wchar32* s, const wchar32* accept) {
    s += g_wcscspn(s, accept);
    return *s ? const_cast<wchar32*>(s) : nullptr;
}
WINAPK_GUEST_ABI wchar32* g_wcstok(wchar32* s, const wchar32* delim, wchar32** last) {
    if (!s && !(s = *last)) return nullptr;
    s += g_wcsspn(s, delim);
    if (!*s) {
        *last = nullptr;
        return nullptr;
    }
    wchar32* const token = s;
    s += g_wcscspn(s, delim);
    if (*s) {
        *s = 0;
        *last = s + 1;
    } else {
        *last = nullptr;
    }
    return token;
}
WINAPK_GUEST_ABI wchar32* g_wcsdup(const wchar32* s) {
    const size_t bytes = (g_wcsnlen(s, SIZE_MAX) + 1) * sizeof(wchar32);
    auto* copy = static_cast<wchar32*>(std::malloc(bytes));
    if (copy) std::memcpy(copy, s, bytes);
    return copy;
}
WINAPK_GUEST_ABI wchar32* g_wmempcpy(wchar32* d, const wchar32* s, size_t n) {
    std::memcpy(d, s, n * sizeof(wchar32));
    return d + n;
}
// <wctype.h>'s case mappings by name: Bionic's wctrans_t is 1 for "tolower" and 2 for "toupper".
WINAPK_GUEST_ABI uintptr_t g_wctrans(const char* name) {
    if (std::strcmp(name, "tolower") == 0) return 1;
    if (std::strcmp(name, "toupper") == 0) return 2;
    *guest_errno() = kEINVAL;
    return 0;
}
WINAPK_GUEST_ABI wchar32 g_towctrans(wchar32 c, uintptr_t mapping) {
    if (mapping == 1) return g_towlower(c);
    if (mapping == 2) return g_towupper(c);
    *guest_errno() = kEINVAL;
    return c;
}

// ---- <uchar.h> -------------------------------------------------------------------------------
// char32_t is wchar_t here, so mbrtoc32 and c32rtomb are mbrtowc and wcrtomb. A char16_t above the
// basic plane is two surrogates: the second waits in the state (count 0x80, mbrtoc16's low one;
// 0x81, c16rtomb's high one). Bionic's mbrtoc16 answers -3 for the first and the bytes read for the
// second.
WINAPK_GUEST_ABI size_t g_mbrtoc16(char16_t* pc16, const char* s, size_t n, void* ps) {
    static thread_local MbState internal;
    MbState* st = state_or(ps, &internal);
    if (st->count == 0x80) {
        if (pc16) *pc16 = static_cast<char16_t>(st->seq[0] | (st->seq[1] << 8));
        st->count = 0;
        return st->seq[2];
    }
    if (!s) {
        st->count = 0;
        return 0;
    }
    if (n == 0) return 0;
    wchar32 c = 0;
    const size_t r = decode(&c, s, n, st);
    if (r == kIllegal || r == kIncomplete) return r;
    if (c < 0x10000) {
        if (pc16) *pc16 = static_cast<char16_t>(c);
        return r;
    }
    const wchar32 v = c - 0x10000;
    const char16_t low = static_cast<char16_t>(0xdc00 | (v & 0x3ff));
    if (pc16) *pc16 = static_cast<char16_t>(0xd800 | (v >> 10));
    st->seq[0] = static_cast<unsigned char>(low & 0xff);
    st->seq[1] = static_cast<unsigned char>(low >> 8);
    st->seq[2] = static_cast<unsigned char>(r);
    st->count = 0x80;
    return static_cast<size_t>(-3);
}
WINAPK_GUEST_ABI size_t g_c16rtomb(char* s, char16_t c16, void* ps) {
    static thread_local MbState internal;
    MbState* st = state_or(ps, &internal);
    if (!s) {
        st->count = 0;
        return 1;
    }
    wchar32 c = c16;
    if (st->count == 0x81) {
        const wchar32 high = static_cast<wchar32>(st->seq[0] | (st->seq[1] << 8));
        st->count = 0;
        if (c16 < 0xdc00 || c16 > 0xdfff) return *guest_errno() = 84, kIllegal;
        c = 0x10000 + ((high - 0xd800) << 10) + (c16 - 0xdc00);
    } else if (c16 >= 0xd800 && c16 <= 0xdbff) {
        st->seq[0] = static_cast<unsigned char>(c16 & 0xff);
        st->seq[1] = static_cast<unsigned char>(c16 >> 8);
        st->count = 0x81;
        return 0;
    } else if (c16 >= 0xdc00 && c16 <= 0xdfff) {
        return *guest_errno() = 84, kIllegal;
    }
    return g_wcrtomb(s, c, nullptr);
}


// ---- <iconv.h> -------------------------------------------------------------------------------
// As Bionic's (libc/bionic/iconv.cpp): ASCII, UTF-8, UTF-16 and UTF-32 of either byte order and
// wchar_t, one character at a time, with GNU's //IGNORE and //TRANSLIT on the destination. Any
// other encoding is EINVAL from iconv_open, as on a device.
enum class IconvEncoding { ascii, utf8, utf16le, utf16be, utf32le, utf32be, wchar };
enum class IconvMode { error, ignore, translit };

// Unicode's charset alias matching (TR22): punctuation and case do not count, nor a 0 before a digit.
bool iconv_match(const char* lhs, const char* rhs) {
    while (*lhs && *rhs) {
        for (; *lhs; ++lhs) {
            const unsigned char c = static_cast<unsigned char>(*lhs), next = static_cast<unsigned char>(lhs[1]);
            if (std::isalnum(c) && (c != '0' || !std::isdigit(next))) break;
        }
        if (std::tolower(static_cast<unsigned char>(*lhs)) != std::tolower(static_cast<unsigned char>(*rhs))) break;
        ++lhs;
        ++rhs;
    }
    return (*lhs == '\0' || std::strstr(lhs, "//") == lhs) && *rhs == '\0';
}

bool iconv_parse(const char* s, IconvEncoding* encoding, IconvMode* mode) {
    if (!s) return false;
    if (const char* suffix = std::strstr(s, "//")) {
        if (!mode) return false;
        if (std::strcmp(suffix, "//IGNORE") == 0) *mode = IconvMode::ignore;
        else if (std::strcmp(suffix, "//TRANSLIT") == 0) *mode = IconvMode::translit;
        else return false;
    }
    static const struct { const char* name; IconvEncoding encoding; } kNames[] = {
        {"utf8", IconvEncoding::utf8},       {"ascii", IconvEncoding::ascii},     {"usascii", IconvEncoding::ascii},
        {"utf16le", IconvEncoding::utf16le}, {"utf16be", IconvEncoding::utf16be}, {"utf32le", IconvEncoding::utf32le},
        {"utf32be", IconvEncoding::utf32be}, {"wchart", IconvEncoding::wchar},
    };
    for (const auto& n : kNames) {
        if (iconv_match(s, n.name)) return *encoding = n.encoding, true;
    }
    return false;
}

struct IconvConverter {
    IconvEncoding src = IconvEncoding::ascii, dst = IconvEncoding::ascii;
    IconvMode mode = IconvMode::error;

    int64_t convert(char** src_buf0, size_t* src_left0, char** dst_buf0, size_t* dst_left0) {
        wc = 0;
        replacements = 0;
        ignored = false;
        src_buf = src_buf0, src_left = src_left0, dst_buf = dst_buf0, dst_left = dst_left0;
        while (*src_left > 0) {
            if (!get_next() || !put()) return -1;
        }
        if (mode == IconvMode::translit) return static_cast<int64_t>(replacements);
        if (ignored) return *guest_errno() = kEILSEQ, -1;
        return 0;
    }

private:
    char32_t wc = 0;
    char buf[16];
    size_t src_used = 0, dst_used = 0, replacements = 0;
    bool ignored = false;
    char** src_buf = nullptr;
    size_t* src_left = nullptr;
    char** dst_buf = nullptr;
    size_t* dst_left = nullptr;

    uint32_t in(const char* p, size_t bytes, bool big) {
        const auto* b = reinterpret_cast<const uint8_t*>(p);
        uint32_t v = 0;
        for (size_t i = 0; i < bytes; ++i) v |= static_cast<uint32_t>(b[i]) << 8 * (big ? bytes - 1 - i : i);
        src_used = bytes;
        return v;
    }
    void out(char* p, uint32_t v, size_t bytes, bool big) {
        for (size_t i = 0; i < bytes; ++i) p[i] = static_cast<char>(v >> 8 * (big ? bytes - 1 - i : i));
    }

    bool get_next() {
        int error = 0;
        switch (src) {
            case IconvEncoding::ascii:
                wc = static_cast<unsigned char>(**src_buf);
                src_used = 1;
                if (wc > 0x7f) error = kEILSEQ;
                break;
            case IconvEncoding::utf8: {
                MbState st{};
                wchar32 c = 0;
                src_used = decode(&c, *src_buf, *src_left, &st);
                wc = c;
                if (src_used == kIncomplete) return *guest_errno() = kEINVAL, false;
                if (src_used == kIllegal) error = kEILSEQ;
                break;
            }
            case IconvEncoding::utf16be:
            case IconvEncoding::utf16le: {
                if (*src_left < 2) return *guest_errno() = kEINVAL, false;
                const bool big = src == IconvEncoding::utf16be;
                wc = in(*src_buf, 2, big);
                if (wc >= 0xd800 && wc <= 0xdfff) {
                    if (wc >= 0xdc00) return *guest_errno() = kEILSEQ, false;  // a low surrogate first
                    if (*src_left < 4) return *guest_errno() = kEINVAL, false;
                    const uint32_t hi = wc, lo = in(*src_buf + 2, 2, big);
                    wc = 0x10000 + ((hi - 0xd800) << 10) + (lo - 0xdc00);
                    src_used = 4;
                }
                break;
            }
            case IconvEncoding::utf32be:
            case IconvEncoding::utf32le:
            case IconvEncoding::wchar:
                if (*src_left < 4) return *guest_errno() = kEINVAL, false;
                wc = in(*src_buf, 4, src == IconvEncoding::utf32be);
                break;
        }
        if (error == kEILSEQ) {
            *guest_errno() = kEILSEQ;
            switch (mode) {
                case IconvMode::error:
                    return false;
                case IconvMode::ignore:
                    *src_buf += src_used;
                    *src_left -= src_used;
                    ignored = true;
                    return *src_left > 0 ? get_next() : (*guest_errno() = kEILSEQ, false);
                case IconvMode::translit:
                    wc = '?';
                    ++replacements;
                    return true;
            }
        }
        return true;
    }

    bool put() {
        bool illegal = false;
        switch (dst) {
            case IconvEncoding::ascii:
                buf[0] = static_cast<char>(wc);
                dst_used = 1;
                illegal = wc > 0x7f;
                break;
            case IconvEncoding::utf8:
                dst_used = encode(buf, wc);
                illegal = dst_used == kIllegal;
                break;
            case IconvEncoding::utf16be:
            case IconvEncoding::utf16le: {
                const bool big = dst == IconvEncoding::utf16be;
                if (wc < 0x10000) {
                    out(buf, wc, 2, big);
                    dst_used = 2;
                } else {  // above the basic plane: a surrogate pair
                    const uint32_t v = wc - 0x10000;
                    out(buf, 0xd800 | (v >> 10), 2, big);
                    out(buf + 2, 0xdc00 | (v & 0x3ff), 2, big);
                    dst_used = 4;
                }
                break;
            }
            case IconvEncoding::utf32be:
            case IconvEncoding::utf32le:
            case IconvEncoding::wchar:
                out(buf, wc, 4, dst == IconvEncoding::utf32be);
                dst_used = 4;
                break;
        }
        if (illegal) {
            *guest_errno() = kEILSEQ;
            if (mode == IconvMode::ignore) {
                *src_buf += src_used;
                *src_left -= src_used;
                ignored = true;
                return true;
            }
            if (mode == IconvMode::translit) {
                wc = '?';
                ++replacements;
                return put();
            }
            return false;
        }
        if (dst_used > *dst_left) return *guest_errno() = 7 /* E2BIG */, false;
        std::memcpy(*dst_buf, buf, dst_used);
        *src_buf += src_used;
        *src_left -= src_used;
        *dst_buf += dst_used;
        *dst_left -= dst_used;
        return true;
    }
};

IconvConverter* const kNoIconv = reinterpret_cast<IconvConverter*>(~uintptr_t{0});

WINAPK_GUEST_ABI IconvConverter* g_iconv_open(const char* to, const char* from) {
    auto* c = new IconvConverter;
    if (!iconv_parse(from, &c->src, nullptr) || !iconv_parse(to, &c->dst, &c->mode)) {
        delete c;
        *guest_errno() = kEINVAL;
        return kNoIconv;
    }
    return c;
}
WINAPK_GUEST_ABI int64_t g_iconv(IconvConverter* c, char** src, size_t* src_left, char** dst, size_t* dst_left) {
    if (c == kNoIconv) return *guest_errno() = kEBADF, -1;
    if (!src) return 0;  // no encoding here has a shift state to flush
    return c->convert(src, src_left, dst, dst_left);
}
WINAPK_GUEST_ABI int g_iconv_close(IconvConverter* c) {
    if (c == kNoIconv) return *guest_errno() = kEBADF, -1;
    delete c;
    return 0;
}

const ShimSymbol kSymbols[] = {
    WINAPK_SHIM("nl_langinfo", g_nl_langinfo),
    WINAPK_SHIM("nl_langinfo_l", g_nl_langinfo),
    WINAPK_SHIM("setlocale", g_setlocale),
    WINAPK_SHIM("newlocale", g_newlocale),
    WINAPK_SHIM("duplocale", g_duplocale),
    WINAPK_SHIM("freelocale", g_freelocale),
    WINAPK_SHIM("uselocale", g_uselocale),
    WINAPK_SHIM("localeconv", g_localeconv),
    WINAPK_SHIM("__ctype_get_mb_cur_max", g_ctype_get_mb_cur_max),
    {"_ctype_", &g_ctype},
    WINAPK_SHIM("mbrtowc", g_mbrtowc),
    WINAPK_SHIM("mbrlen", g_mbrlen),
    WINAPK_SHIM("mbtowc", g_mbtowc),
    WINAPK_SHIM("mblen", g_mblen),
    WINAPK_SHIM("mbsinit", g_mbsinit),
    WINAPK_SHIM("wcrtomb", g_c32rtomb),
    WINAPK_SHIM("wctomb", g_wctomb),
    WINAPK_SHIM("btowc", g_btowc),
    WINAPK_SHIM("wctob", g_wctob),
    WINAPK_SHIM("mbsnrtowcs", g_mbsnrtowcs),
    WINAPK_SHIM("mbsrtowcs", g_mbsrtowcs),
    WINAPK_SHIM("mbstowcs", g_mbstowcs),
    WINAPK_SHIM("wcsnrtombs", g_wcsnrtombs),
    WINAPK_SHIM("wcsrtombs", g_wcsrtombs),
    WINAPK_SHIM("wcstombs", g_wcstombs),
    WINAPK_SHIM("iswupper", g_iswupper),
    WINAPK_SHIM("iswlower", g_iswlower),
    WINAPK_SHIM("iswalpha", g_iswalpha),
    WINAPK_SHIM("iswdigit", g_iswdigit),
    WINAPK_SHIM("iswxdigit", g_iswxdigit),
    WINAPK_SHIM("iswalnum", g_iswalnum),
    WINAPK_SHIM("iswspace", g_iswspace),
    WINAPK_SHIM("iswblank", g_iswblank),
    WINAPK_SHIM("iswcntrl", g_iswcntrl),
    WINAPK_SHIM("iswprint", g_iswprint),
    WINAPK_SHIM("iswgraph", g_iswgraph),
    WINAPK_SHIM("iswpunct", g_iswpunct),
    WINAPK_SHIM("towupper", g_towupper),
    WINAPK_SHIM("towlower", g_towlower),
    WINAPK_SHIM("wctype", g_wctype),
    WINAPK_SHIM("iswctype", g_iswctype),
    // The _l variants: the locale argument comes last and is ignored.
    WINAPK_SHIM("iswupper_l", g_iswupper),
    WINAPK_SHIM("iswlower_l", g_iswlower),
    WINAPK_SHIM("iswalpha_l", g_iswalpha),
    WINAPK_SHIM("iswdigit_l", g_iswdigit),
    WINAPK_SHIM("iswxdigit_l", g_iswxdigit),
    WINAPK_SHIM("iswalnum_l", g_iswalnum),
    WINAPK_SHIM("iswspace_l", g_iswspace),
    WINAPK_SHIM("iswblank_l", g_iswblank),
    WINAPK_SHIM("iswcntrl_l", g_iswcntrl),
    WINAPK_SHIM("iswprint_l", g_iswprint),
    WINAPK_SHIM("iswgraph_l", g_iswgraph),
    WINAPK_SHIM("iswpunct_l", g_iswpunct),
    WINAPK_SHIM("towupper_l", g_towupper),
    WINAPK_SHIM("towlower_l", g_towlower),
    WINAPK_SHIM("wctype_l", g_wctype),
    WINAPK_SHIM("iswctype_l", g_iswctype),
    WINAPK_SHIM("wcscoll_l", g_wcscoll),
    WINAPK_SHIM("wcsxfrm_l", g_wcsxfrm),
    WINAPK_SHIM("wcsnlen", g_wcsnlen),
    WINAPK_SHIM("wcsncmp", g_wcsncmp),
    WINAPK_SHIM("wcscasecmp", g_wcscasecmp),
    WINAPK_SHIM("wcsncasecmp", g_wcsncasecmp),
    WINAPK_SHIM("wcscasecmp_l", g_wcscasecmp),
    WINAPK_SHIM("wcsncasecmp_l", g_wcsncasecmp),
    WINAPK_SHIM("wcscoll", g_wcscoll),
    WINAPK_SHIM("wcsxfrm", g_wcsxfrm),
    WINAPK_SHIM("wcschr", g_wcschr),
    WINAPK_SHIM("wcsrchr", g_wcsrchr),
    WINAPK_SHIM("wcsstr", g_wcsstr),
    WINAPK_SHIM("wcsncpy", g_wcsncpy),
    WINAPK_SHIM("wcscat", g_wcscat),
    WINAPK_SHIM("wcslcpy", g_wcslcpy),
    WINAPK_SHIM("wcslcat", g_wcslcat),
    WINAPK_SHIM("wcstol", g_wcstol),
    WINAPK_SHIM("wcstoll", g_wcstoll),
    WINAPK_SHIM("wcstoul", g_wcstoul),
    WINAPK_SHIM("wcstoull", g_wcstoull),
    WINAPK_SHIM("wcstod", g_wcstod),
    WINAPK_SHIM("wcstof", g_wcstof),
    WINAPK_SHIM("wcstold", g_wcstold),
    WINAPK_SHIM("mbrtoc32", g_mbrtowc),
    WINAPK_SHIM("iconv_open", g_iconv_open),
    WINAPK_SHIM("iconv", g_iconv),
    WINAPK_SHIM("iconv_close", g_iconv_close),
    WINAPK_SHIM("c32rtomb", g_c32rtomb),
    WINAPK_SHIM("mbrtoc16", g_mbrtoc16),
    WINAPK_SHIM("c16rtomb", g_c16rtomb),
    WINAPK_SHIM("wcpcpy", g_wcpcpy),
    WINAPK_SHIM("wcpncpy", g_wcpncpy),
    WINAPK_SHIM("wcsncat", g_wcsncat),
    WINAPK_SHIM("wcsspn", g_wcsspn),
    WINAPK_SHIM("wcscspn", g_wcscspn),
    WINAPK_SHIM("wcspbrk", g_wcspbrk),
    WINAPK_SHIM("wcstok", g_wcstok),
    WINAPK_SHIM("wcsdup", g_wcsdup),
    WINAPK_SHIM("wmempcpy", g_wmempcpy),
    WINAPK_SHIM("wctrans", g_wctrans),
    WINAPK_SHIM("towctrans", g_towctrans),
    WINAPK_SHIM("wctrans_l", g_wctrans),
    WINAPK_SHIM("towctrans_l", g_towctrans),
    WINAPK_SHIM("wcstoimax", g_wcstoll),
    WINAPK_SHIM("wcstoumax", g_wcstoull),
    WINAPK_SHIM("wcstol_l", g_wcstol),
    WINAPK_SHIM("wcstoll_l", g_wcstoll),
    WINAPK_SHIM("wcstoul_l", g_wcstoul),
    WINAPK_SHIM("wcstoull_l", g_wcstoull),
    WINAPK_SHIM("wcstod_l", g_wcstod),
    WINAPK_SHIM("wcstof_l", g_wcstof),
    WINAPK_SHIM("wcstold_l", g_wcstold),
};

}  // namespace

bool utf8_to_wide(const std::string& utf8, std::u32string* out) {
    MbState st{};
    for (size_t at = 0; at < utf8.size();) {
        wchar32 c = 0;
        const size_t used = decode(&c, utf8.data() + at, utf8.size() - at, &st);
        if (used == kIncomplete) *guest_errno() = 84;  // EILSEQ: cut off inside a character
        if (used == kIllegal || used == kIncomplete) return false;
        out->push_back(c);
        at += used ? used : 1;  // 0: a NUL
    }
    return true;
}

ShimTable locale_symbols() { return WINAPK_SHIM_TABLE(kSymbols); }

}  // namespace winapk::bionic
