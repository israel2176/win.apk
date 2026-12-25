// printf.cpp -- the printf family and liblog's formatted entry points.
//
// A guest's variadic arguments arrive the System V way: integers and pointers
// in rdi..r9 and then on the stack, doubles in xmm0..xmm7 and then on the
// stack, long double always on the stack. The CRT's printf would read them the
// Microsoft way, so formatting cannot be handed to it whole. Instead the format
// string is parsed here, each argument is fetched from the guest's va_list by
// its real class (abi_thunk.h's SysVVaList), and each conversion is formatted
// on its own by the CRT's snprintf. Variadic functions get their va_list from
// make_sysv_variadic_entry; the v* forms receive the guest's own.
//
// Bionic's behaviour kept: arguments by number (%2$s), %b, C23's %w32d, %m
// prints strerror(errno), %p prints "0x..." (or "0x0"), %s of a null pointer prints "(null)", %ls and %lc take 32-bit
// characters, and a FORTIFY'd call aborts on overflow.

#include "bionic_internal.h"

#include "winapk/abi_thunk.h"
#include "winapk/mini_bionic.h"

#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace winapk::bionic {

namespace {

// Where formatted output goes: a bounded buffer, or a growing string.
struct Sink {
    char* buf = nullptr;     // bounded output, or nullptr
    size_t cap = 0;          // its size, including the terminator
    std::string* str = nullptr;
    bool wide = false;       // the wide functions: `str` is UTF-8, counts and widths are in characters
    size_t total = 0;        // characters produced, written or not

    void put(const char* s, size_t n) {
        if (str) str->append(s, n);
        if (buf && total < cap) {
            const size_t room = cap - 1 - total;
            std::memcpy(buf + total, s, n < room ? n : room);
        }
        total += wide ? characters(s, n) : n;
    }
    static size_t characters(const char* utf8, size_t n) {
        size_t c = 0;
        for (size_t i = 0; i < n; ++i) c += (utf8[i] & 0xc0) != 0x80;
        return c;
    }
    void finish() {
        if (buf && cap) buf[total < cap ? total : cap - 1] = '\0';
    }
};

// The arguments: from the va_list as they come, or, when the format numbers them (%2$s), read first in their
// order by the types it gives them (a first pass over it, `collecting`) and then taken by number.
class Args {
public:
    explicit Args(SysVVaList* va) : va_(va) {}
    uint64_t gp(int index) {
        if (Slot* s = slot(index, kGp)) return s->gp;
        return sysv_va_next_gp(va_);
    }
    double fp(int index) {
        if (Slot* s = slot(index, kFp)) return s->fp;
        return sysv_va_next_fp(va_);
    }
    GuestQuad quad(int index) {
        if (Slot* s = slot(index, kQuad)) return s->quad;
        return next_quad();
    }
    void collect() { collecting_ = true; }
    bool collecting() const { return collecting_; }
    void read() {
        collecting_ = false;
        for (Slot& s : slots_) {
            if (s.kind == kFp) s.fp = sysv_va_next_fp(va_);
            else if (s.kind == kQuad) s.quad = next_quad();
            else s.gp = sysv_va_next_gp(va_);
        }
    }

private:
    enum Kind { kGp, kFp, kQuad };
    struct Slot {
        Kind kind = kGp;
        uint64_t gp = 0;
        double fp = 0;
        GuestQuad quad{};
    };
    Slot* slot(int index, Kind kind) {
        if (index <= 0) {
            if (!collecting_) return nullptr;
            static thread_local Slot none;  // a number missing among the numbered: nothing to say of it
            return none = Slot{}, &none;
        }
        if (static_cast<size_t>(index) > slots_.size()) slots_.resize(static_cast<size_t>(index));
        Slot* s = &slots_[static_cast<size_t>(index) - 1];
        if (collecting_) s->kind = kind;
        return s;
    }
    // Android's x86_64 long double is IEEE binary128, which travels in one SSE register.
    GuestQuad next_quad() {
        GuestQuad v;
        if (va_->fp_offset < 176) {
            std::memcpy(&v, va_->reg_save_area + va_->fp_offset, sizeof v);
            va_->fp_offset += 16;
        } else {
            const auto p = (reinterpret_cast<uintptr_t>(va_->overflow_arg_area) + 15) & ~uintptr_t{15};
            std::memcpy(&v, reinterpret_cast<void*>(p), sizeof v);
            va_->overflow_arg_area = reinterpret_cast<uint8_t*>(p + 16);
        }
        return v;
    }
    SysVVaList* va_;
    bool collecting_ = false;
    std::vector<Slot> slots_;
};

void put_utf8(std::string* out, uint32_t c) {
    if (c < 0x80) {
        out->push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out->push_back(static_cast<char>(0xc0 | (c >> 6)));
        out->push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else if (c < 0x10000) {
        out->push_back(static_cast<char>(0xe0 | (c >> 12)));
        out->push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out->push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else {
        out->push_back(static_cast<char>(0xf0 | (c >> 18)));
        out->push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
        out->push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
        out->push_back(static_cast<char>(0x80 | (c & 0x3f)));
    }
}

// Formats one conversion with the CRT; `spec` is a complete host format.
template <typename T>
void emit(Sink& out, const std::string& spec, T value) {
    char small[128];
    const int n = std::snprintf(small, sizeof(small), spec.c_str(), value);
    if (n < 0) return;
    if (static_cast<size_t>(n) < sizeof(small)) {
        out.put(small, static_cast<size_t>(n));
        return;
    }
    std::string big(static_cast<size_t>(n) + 1, '\0');
    std::snprintf(&big[0], big.size(), spec.c_str(), value);
    out.put(big.data(), static_cast<size_t>(n));
}

// Text (%s, %c, %m) in its field, whose width the wide functions count in characters.
void emit_text(Sink& out, const std::string& flags, const std::string& width, const std::string& text) {
    const size_t field = width.empty() ? 0 : std::strtoull(width.c_str(), nullptr, 10);
    const size_t n = out.wide ? Sink::characters(text.data(), text.size()) : text.size();
    const bool left = flags.find('-') != std::string::npos;
    const std::string pad(field > n ? field - n : 0, !left && flags.find('0') != std::string::npos ? '0' : ' ');
    if (!left) out.put(pad.data(), pad.size());
    out.put(text.data(), text.size());
    if (left) out.put(pad.data(), pad.size());
}

// A number's digits, made here (%b, %La), with its sign and prefix: zeros go between those and the digits.
void emit_digits(Sink& out, const std::string& flags, const std::string& width, const std::string& prefix,
                 std::string digits) {
    const size_t field = width.empty() ? 0 : std::strtoull(width.c_str(), nullptr, 10);
    const size_t n = prefix.size() + digits.size();
    if (flags.find('0') != std::string::npos && flags.find('-') == std::string::npos && field > n) {
        digits.insert(0, field - n, '0');
    }
    std::string plain;
    if (flags.find('-') != std::string::npos) plain = "-";
    emit_text(out, plain, width, prefix + digits);
}

const char* sign_of(bool negative, const std::string& flags) {
    if (negative) return "-";
    return flags.find('+') != std::string::npos ? "+" : flags.find(' ') != std::string::npos ? " " : "";
}

// nan and inf, which no '0' flag fills with zeros, and whose sign a NaN has as well.
void emit_not_finite(Sink& out, std::string flags, const std::string& width, char conv, bool negative, bool nan) {
    const bool upper = conv >= 'A' && conv <= 'Z';
    const std::string text =
        std::string(sign_of(negative, flags)) + (nan ? upper ? "NAN" : "nan" : upper ? "INF" : "inf");
    flags = flags.find('-') != std::string::npos ? "-" : "";
    emit_text(out, flags, width, text);
}

// A finite double as the quad of the same value.
GuestQuad quad_of(double v) {
    int exponent = 0;
    const double fraction = std::frexp(std::fabs(v), &exponent);  // 0.5 to 1, or 0
    unsigned __int128 bits = 0;
    if (fraction != 0) {
        const auto mantissa = static_cast<uint64_t>(std::ldexp(fraction, 53));  // its top bit is the quad's hidden one
        bits = static_cast<unsigned __int128>(exponent - 1 + 16383) << 112 |
               static_cast<unsigned __int128>(mantissa & ((1ull << 52) - 1)) << 60;
    }
    if (std::signbit(v)) bits |= static_cast<unsigned __int128>(1) << 127;
    GuestQuad q;
    std::memcpy(&q, &bits, sizeof q);
    return q;
}

// %La: the quad's own 112 bits, which nothing here has a type for. %a goes the same way (quad_of): the C
// runtime writes a 0 as "0x0.0000000000000p+0".
void emit_quad_hex(Sink& out, const std::string& flags, const std::string& width, int precision, char conv,
                   GuestQuad q) {
    unsigned __int128 bits;
    std::memcpy(&bits, &q, sizeof bits);
    const bool negative = bits >> 127;
    int exponent = static_cast<int>(bits >> 112 & 0x7fff);
    unsigned __int128 fraction = bits << 16 >> 16;
    unsigned __int128 mantissa = fraction;
    if (exponent == 0 && fraction == 0) {
        exponent = 16383;
    } else if (exponent == 0) {  // a subnormal, its first digit made a 1
        exponent = 1;
        while (!(mantissa >> 112)) mantissa <<= 1, --exponent;
    } else {
        mantissa |= static_cast<unsigned __int128>(1) << 112;
    }
    int digits = 28;
    if (precision >= 0 && precision < 28) {  // to the nearest, a tie to the even
        const int drop = 4 * (28 - precision);
        const unsigned __int128 one = 1, rest = mantissa & ((one << drop) - 1), half = one << (drop - 1);
        mantissa >>= drop;
        if (rest > half || (rest == half && (mantissa & 1))) ++mantissa;
        digits = precision;
    }
    std::string text(static_cast<size_t>(digits), '0');
    for (int i = digits - 1; i >= 0; --i, mantissa >>= 4) {
        text[static_cast<size_t>(i)] = "0123456789abcdef"[static_cast<unsigned>(mantissa & 15)];
    }
    if (precision < 0) text.erase(text.find_last_not_of('0') + 1);
    else if (precision > digits) text.append(static_cast<size_t>(precision - digits), '0');
    std::string number = std::to_string(static_cast<int>(mantissa));
    if (!text.empty() || flags.find('#') != std::string::npos) number += "." + text;
    exponent -= 16383;
    number += (exponent < 0 ? "p-" : "p+") + std::to_string(std::abs(exponent));
    std::string prefix = std::string(sign_of(negative, flags)) + "0x";
    if (conv == 'A') {
        for (std::string* s : {&prefix, &number}) {
            for (char& c : *s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }
    emit_digits(out, flags, width, prefix, number);
}

// The first `n` characters of a string that need not end after them.
std::string first_characters(const char* utf8, size_t n) {
    const char* p = utf8;
    for (; *p; ++p) {
        if ((*p & 0xc0) != 0x80 && n-- == 0) break;
    }
    return std::string(utf8, p);
}

// The number in the format at `p`, -1 past INT_MAX.
int64_t read_number(const char*& p) {
    int64_t n = 0;
    for (; *p >= '0' && *p <= '9'; ++p) {
        if (n >= 0) n = n * 10 + (*p - '0');
        if (n > INT_MAX) n = -1;
    }
    return n;
}
// "<n>$" at `p`, passed over: n, else 0.
int argument_number(const char*& p) {
    const char* q = p;
    const int64_t n = read_number(q);
    if (q == p || *q != '$' || n <= 0 || n > 4096) return 0;  // NL_ARGMAX
    p = q + 1;
    return static_cast<int>(n);
}

int format_with(Sink& out, const char* fmt, Args& args) {
    const char* p = fmt;
    while (*p) {
        if (*p != '%') {
            const char* q = std::strchr(p, '%');
            const size_t n = q ? static_cast<size_t>(q - p) : std::strlen(p);
            out.put(p, n);
            p += n;
            continue;
        }
        ++p;
        if (*p == '%') {
            out.put("%", 1);
            ++p;
            continue;
        }
        // Its argument's number, flags, width, precision. A '*' takes an int argument.
        const int number = argument_number(p);
        std::string flags;
        while (*p && std::strchr("-+ #0'", *p)) {
            if (*p != '\'') flags.push_back(*p);  // grouping: not in the "C" locale
            ++p;
        }
        std::string width;
        if (*p == '*') {
            const int w = static_cast<int>(args.gp(argument_number(++p)));
            if (w < 0) flags.push_back('-');
            width = std::to_string(w < 0 ? -static_cast<int64_t>(w) : w);
        } else if (*p >= '1' && *p <= '9') {
            const int64_t w = read_number(p);
            if (w < 0) return *guest_errno() = kENOMEM, -1;
            width = std::to_string(w);
        }
        std::string precision;
        bool has_precision = false;
        if (*p == '.') {
            has_precision = true;
            ++p;
            if (*p == '*') {
                const int pr = static_cast<int>(args.gp(argument_number(++p)));
                if (pr >= 0) precision = std::to_string(pr);
                else has_precision = false;
            } else {
                const int64_t pr = read_number(p);
                if (pr < 0) return *guest_errno() = kENOMEM, -1;
                precision = std::to_string(pr);
            }
        }
        // Length: hh h l ll j z t q L.
        int len = 0;  // 0 int, 1 char, 2 short, 3 64-bit, 4 long double
        if (*p == 'h') {
            ++p;
            len = 2;
            if (*p == 'h') { ++p; len = 1; }
        } else if (*p == 'l') {
            ++p;
            len = 3;
            if (*p == 'l') ++p;
        } else if (*p == 'j' || *p == 'z' || *p == 't' || *p == 'q') {
            ++p;
            len = 3;
        } else if (*p == 'L') {
            ++p;
            len = 4;
        } else if (*p == 'w') {  // C23's w<bits> and wf<bits>
            const bool fast = *++p == 'f';
            if (fast) ++p;
            const int64_t bits = read_number(p);
            if (bits != 8 && bits != 16 && bits != 32 && bits != 64) {
                std::fprintf(stderr, "[win.apk] guest FORTIFY: %%w%s%lld is unsupported\n", fast ? "f" : "",
                             static_cast<long long>(bits));
                std::fflush(stderr);
                std::abort();
            }
            len = bits == 8 ? 1 : bits == 64 || fast ? 3 : bits == 16 ? 2 : 0;
        }
        char conv = *p ? *p++ : '\0';
        if (conv == 'C' || conv == 'S' || conv == 'D' || conv == 'O' || conv == 'U') {  // an l and the small letter
            len = 3;
            conv = static_cast<char>(conv + 32);
        }
        const std::string head = "%" + flags + width + (has_precision ? "." + precision : "");
        switch (conv) {
            case 'd': case 'i': {
                const uint64_t raw = args.gp(number);
                long long v = len == 3 ? static_cast<long long>(raw)
                            : len == 1 ? static_cast<signed char>(raw)
                            : len == 2 ? static_cast<short>(raw)
                                       : static_cast<int>(raw);
                emit(out, head + "ll" + conv, v);
                break;
            }
            case 'u': case 'o': case 'x': case 'X': {
                const uint64_t raw = args.gp(number);
                unsigned long long v = len == 3 ? raw
                                     : len == 1 ? static_cast<unsigned char>(raw)
                                     : len == 2 ? static_cast<unsigned short>(raw)
                                                : static_cast<unsigned int>(raw);
                emit(out, head + "ll" + conv, v);
                break;
            }
            case 'b': case 'B': {
                const uint64_t raw = args.gp(number);
                uint64_t v = len == 3 ? raw : len == 1 ? raw & 0xff : len == 2 ? raw & 0xffff : raw & 0xffffffff;
                std::string digits;
                for (uint64_t left = v; left; left >>= 1) digits.insert(digits.begin(), left & 1 ? '1' : '0');
                std::string flag = flags;
                if (has_precision) {  // the digits it asks for, and no zeros of the width's
                    const auto least = static_cast<size_t>(std::atoi(precision.c_str()));
                    if (digits.size() < least) digits.insert(0, least - digits.size(), '0');
                    if (const size_t z = flag.find('0'); z != std::string::npos) flag.erase(z);
                } else if (digits.empty()) {
                    digits = "0";
                }
                const bool prefixed = v && flags.find('#') != std::string::npos;
                emit_digits(out, flag, width, !prefixed ? "" : conv == 'b' ? "0b" : "0B", digits);
                break;
            }
            case 'c': {
                const uint32_t c = static_cast<uint32_t>(args.gp(number));
                std::string s;
                if (len == 3) put_utf8(&s, c);  // %lc: a 32-bit wint_t
                else s.push_back(static_cast<char>(c));
                emit_text(out, flags, width, s);
                break;
            }
            case 's': {
                const void* arg = reinterpret_cast<const void*>(args.gp(number));
                if (len == 3) {
                    // %ls: 32-bit wchar_t; the precision counts characters.
                    std::string s;
                    if (!arg) {
                        s = "(null)";
                    } else {
                        const auto* w = static_cast<const char32_t*>(arg);
                        const size_t limit = has_precision ? std::strtoull(precision.c_str(), nullptr, 10) : SIZE_MAX;
                        for (size_t i = 0; i < limit && w[i]; ++i) put_utf8(&s, static_cast<uint32_t>(w[i]));
                    }
                    emit_text(out, flags, width, s);
                } else if (out.wide) {
                    // A multibyte string; the precision counts characters here too.
                    const size_t limit = has_precision ? std::strtoull(precision.c_str(), nullptr, 10) : SIZE_MAX;
                    const char* text = arg ? static_cast<const char*>(arg) : "(null)";
                    emit_text(out, flags, width, first_characters(text, limit));
                } else {
                    const char* text = arg ? static_cast<const char*>(arg) : "(null)";
                    const size_t limit = has_precision ? std::strtoull(precision.c_str(), nullptr, 10) : SIZE_MAX;
                    emit_text(out, flags, width, std::string(text, strnlen(text, limit)));
                }
                break;
            }
            case 'p': {
                const uint64_t v = args.gp(number);
                emit(out, "%" + flags + width + "s", (std::string("0x") + [&] {
                    char b[24];
                    std::snprintf(b, sizeof(b), "%llx", static_cast<unsigned long long>(v));
                    return std::string(b);
                }()).c_str());
                break;
            }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
                if (len == 4) {
                    const GuestQuad q = args.quad(number);
                    const auto high = static_cast<uint64_t>(q[1]);
                    if ((high >> 48 & 0x7fff) == 0x7fff) {
                        emit_not_finite(out, flags, width, conv, high >> 63, (high << 16) != 0 || q[0] != 0);
                    } else if (conv == 'a' || conv == 'A') {
                        emit_quad_hex(out, flags, width, has_precision ? std::atoi(precision.c_str()) : -1, conv, q);
                    } else {  // through x86's 80 bits: 18 digits of a quad's 33
                        const long double v = guest_quad_to_ld(q);
                        const std::string spec = head + "L" + conv;
                        std::string text(static_cast<size_t>(__mingw_snprintf(nullptr, 0, spec.c_str(), v)) + 1, '\0');
                        __mingw_snprintf(text.data(), text.size(), spec.c_str(), v);
                        out.put(text.data(), text.size() - 1);
                    }
                    break;
                }
                const double v = args.fp(number);
                if (!std::isfinite(v)) {
                    emit_not_finite(out, flags, width, conv, std::signbit(v), std::isnan(v));
                } else if (conv == 'a' || conv == 'A') {
                    const int digits = has_precision ? std::atoi(precision.c_str()) : -1;
                    emit_quad_hex(out, flags, width, digits, conv, quad_of(v));
                } else {
                    emit(out, head + conv, v);
                }
                break;
            }
            case 'n': {
                void* where = reinterpret_cast<void*>(args.gp(number));
                if (where) {
                    if (len == 3) *static_cast<long long*>(where) = static_cast<long long>(out.total);
                    else if (len == 2) *static_cast<short*>(where) = static_cast<short>(out.total);
                    else if (len == 1) *static_cast<signed char*>(where) = static_cast<signed char>(out.total);
                    else *static_cast<int*>(where) = static_cast<int>(out.total);
                }
                break;
            }
            case 'm': {
                // Not through strerror's buffer, whose text the guest may hold.
                const int error = *guest_errno();
                static const auto text = reinterpret_cast<WINAPK_GUEST_ABI int (*)(int, char*, size_t)>(
                    mini_bionic_resolve("strerror_r"));
                char buf[128];
                text(error, buf, sizeof buf);
                emit_text(out, flags, width, buf);
                break;
            }
            case '\0':
                return static_cast<int>(out.total);
            default:  // no conversion: the letter itself
                emit_text(out, flags, width, std::string(1, conv));
                break;
        }
    }
    return static_cast<int>(out.total);
}

int format(Sink& out, const char* fmt, SysVVaList* va) {
    if (!fmt) return -1;
    Args args(va);
    if (std::strchr(fmt, '$')) {
        args.collect();
        std::string nowhere;
        Sink none;
        none.str = &nowhere;
        if (format_with(none, fmt, args) < 0) return -1;
        args.read();
    }
    return format_with(out, fmt, args);
}

int format_bounded(char* buf, size_t cap, const char* fmt, SysVVaList* va) {
    Sink s;
    s.buf = buf;
    s.cap = cap;
    const int n = format(s, fmt, va);
    s.finish();
    return n;
}

std::string format_string(const char* fmt, SysVVaList* va, bool* failed = nullptr) {
    std::string str;
    Sink s;
    s.str = &str;
    const bool bad = format(s, fmt, va) < 0;
    if (failed) *failed = bad;
    return str;
}

// The wide functions: the same engine on the format in UTF-8. Returns the characters produced.
int format_wide(std::string* utf8, const char32_t* fmt, SysVVaList* va) {
    if (!fmt) return -1;
    std::string narrow;
    for (; *fmt; ++fmt) put_utf8(&narrow, static_cast<uint32_t>(*fmt));
    Sink s;
    s.str = utf8;
    s.wide = true;
    return format(s, narrow.c_str(), va);
}

[[noreturn]] void fortify_fail(const char* what) {
    std::fprintf(stderr, "[win.apk] guest FORTIFY: %s: prevented buffer overflow\n", what);
    std::fflush(stderr);
    std::abort();
}

// ---- the v* forms: the guest passes its own va_list --------------------------
WINAPK_GUEST_ABI int g_vsnprintf(char* buf, size_t n, const char* fmt, SysVVaList* va) {
    return format_bounded(buf, n, fmt, va);
}
WINAPK_GUEST_ABI int g_vsprintf(char* buf, const char* fmt, SysVVaList* va) {
    return format_bounded(buf, SIZE_MAX, fmt, va);
}
WINAPK_GUEST_ABI int g_vasprintf(char** out, const char* fmt, SysVVaList* va) {
    bool failed;
    const std::string s = format_string(fmt, va, &failed);
    if (failed) return *out = nullptr, -1;
    *out = static_cast<char*>(std::malloc(s.size() + 1));
    if (!*out) return -1;
    std::memcpy(*out, s.c_str(), s.size() + 1);
    return static_cast<int>(s.size());
}
WINAPK_GUEST_ABI int g_vfprintf(void* file, const char* fmt, SysVVaList* va) {
    bool failed;
    const std::string s = format_string(fmt, va, &failed);
    return file_write(file, s.data(), s.size()) == s.size() && !failed ? static_cast<int>(s.size()) : -1;
}
WINAPK_GUEST_ABI int g_vprintf(const char* fmt, SysVVaList* va) { return g_vfprintf(guest_stdout(), fmt, va); }
// Bionic's vswprintf: unlike vsnprintf, a buffer too small is an error (EOVERFLOW), its
// contents cut and terminated.
WINAPK_GUEST_ABI int g_vswprintf(char32_t* buf, size_t n, const char32_t* fmt, SysVVaList* va) {
    if (n == 0) {
        *guest_errno() = kEINVAL;
        return -1;
    }
    std::string utf8;
    std::u32string text;
    if (format_wide(&utf8, fmt, va) < 0 || !utf8_to_wide(utf8, &text)) {
        buf[0] = 0;
        return -1;
    }
    const size_t copied = text.size() < n ? text.size() : n - 1;
    std::memcpy(buf, text.data(), copied * sizeof(char32_t));
    buf[copied] = 0;
    if (copied < text.size()) {
        *guest_errno() = kEOVERFLOW;
        return -1;
    }
    return static_cast<int>(copied);
}
WINAPK_GUEST_ABI int g_vfwprintf(void* file, const char32_t* fmt, SysVVaList* va) {
    std::string utf8;
    const int n = format_wide(&utf8, fmt, va);
    return n >= 0 && file_write(file, utf8.data(), utf8.size()) == utf8.size() ? n : -1;
}
WINAPK_GUEST_ABI int g_vwprintf(const char32_t* fmt, SysVVaList* va) { return g_vfwprintf(guest_stdout(), fmt, va); }
WINAPK_GUEST_ABI int g_vdprintf(int fd, const char* fmt, SysVVaList* va) {
    const std::string s = format_string(fmt, va);
    return fd_write(fd, s.data(), s.size()) < 0 ? -1 : static_cast<int>(s.size());
}
WINAPK_GUEST_ABI int g_vsprintf_chk(char* buf, int, size_t dn, const char* fmt, SysVVaList* va) {
    const int n = format_bounded(buf, dn, fmt, va);
    if (n >= 0 && static_cast<size_t>(n) >= dn) fortify_fail("vsprintf");
    return n;
}
WINAPK_GUEST_ABI int g_vsnprintf_chk(char* buf, size_t n, int, size_t dn, const char* fmt, SysVVaList* va) {
    if (n > dn) fortify_fail("vsnprintf");
    return format_bounded(buf, n, fmt, va);
}

// liblog.
WINAPK_GUEST_ABI int g_android_log_vprint(int prio, const char* tag, const char* fmt, SysVVaList* va) {
    log_line(prio, tag, format_string(fmt, va).c_str());
    return 1;
}

// syslog(3), Bionic's: a line of the log under openlog's tag, else the program's name, its priority one of the
// log's.
std::atomic<const char*> g_syslog_tag{nullptr};
std::atomic<int> g_syslog_mask{0xff};
WINAPK_GUEST_ABI void g_openlog(const char* tag, int, int) { g_syslog_tag = tag; }
WINAPK_GUEST_ABI void g_closelog() { g_syslog_tag = nullptr; }
WINAPK_GUEST_ABI int g_setlogmask(int mask) { return mask != 0 ? g_syslog_mask.exchange(mask) : g_syslog_mask.load(); }
WINAPK_GUEST_ABI void g_vsyslog(int priority, const char* fmt, SysVVaList* va) {
    priority &= 7;
    if (!(g_syslog_mask & 1 << priority)) return;
    const char* tag = g_syslog_tag;
    const int log = priority <= 3 ? 6 : priority == 4 ? 5 : priority <= 6 ? 4 : 3;
    log_line(log, tag ? tag : program_name(), format_string(fmt, va).c_str());
}

// ---- the variadic forms: make_sysv_variadic_entry hands over the va_list -----
WINAPK_GUEST_ABI int h_printf(const char* fmt, SysVVaList* va) { return g_vprintf(fmt, va); }
WINAPK_GUEST_ABI int h_fprintf(void* f, const char* fmt, SysVVaList* va) { return g_vfprintf(f, fmt, va); }
WINAPK_GUEST_ABI int h_dprintf(int fd, const char* fmt, SysVVaList* va) { return g_vdprintf(fd, fmt, va); }
WINAPK_GUEST_ABI int h_sprintf(char* b, const char* fmt, SysVVaList* va) { return g_vsprintf(b, fmt, va); }
WINAPK_GUEST_ABI int h_snprintf(char* b, size_t n, const char* fmt, SysVVaList* va) {
    return g_vsnprintf(b, n, fmt, va);
}
WINAPK_GUEST_ABI int h_swprintf(char32_t* b, size_t n, const char32_t* fmt, SysVVaList* va) {
    return g_vswprintf(b, n, fmt, va);
}
WINAPK_GUEST_ABI int h_fwprintf(void* f, const char32_t* fmt, SysVVaList* va) { return g_vfwprintf(f, fmt, va); }
WINAPK_GUEST_ABI int h_wprintf(const char32_t* fmt, SysVVaList* va) { return g_vwprintf(fmt, va); }
WINAPK_GUEST_ABI int h_asprintf(char** o, const char* fmt, SysVVaList* va) { return g_vasprintf(o, fmt, va); }
WINAPK_GUEST_ABI int h_sprintf_chk(char* b, int fl, size_t dn, const char* fmt, SysVVaList* va) {
    return g_vsprintf_chk(b, fl, dn, fmt, va);
}
WINAPK_GUEST_ABI int h_snprintf_chk(char* b, size_t n, int fl, size_t dn, const char* fmt, SysVVaList* va) {
    return g_vsnprintf_chk(b, n, fl, dn, fmt, va);
}
WINAPK_GUEST_ABI int h_android_log_print(int prio, const char* tag, const char* fmt, SysVVaList* va) {
    return g_android_log_vprint(prio, tag, fmt, va);
}
WINAPK_GUEST_ABI void h_syslog(int priority, const char* fmt, SysVVaList* va) { g_vsyslog(priority, fmt, va); }
// The forms that name a log buffer (main, radio, events, system, crash): one log here. Missing,
// they answered 0 and the line was lost; Unity and the Facebook apps log through them.
WINAPK_GUEST_ABI int g_android_log_buf_write(int, int prio, const char* tag, const char* text) {
    log_line(prio, tag, text);
    return 1;
}
WINAPK_GUEST_ABI int h_android_log_buf_print(int, int prio, const char* tag, const char* fmt, SysVVaList* va) {
    return g_android_log_vprint(prio, tag, fmt, va);
}
[[noreturn]] WINAPK_GUEST_ABI void h_android_log_assert(const char* cond, const char* tag, const char* fmt,
                                                         SysVVaList* va) {
    const std::string text = fmt ? format_string(fmt, va) : std::string("assertion failed: ") + (cond ? cond : "");
    log_line(7, tag, text.c_str());
    std::fprintf(stderr, "[win.apk] guest called __android_log_assert; aborting\n");
    std::fflush(stderr);
    std::abort();
}

}  // namespace

std::string format_va(const char* fmt, SysVVaList* va) { return format_string(fmt, va); }

ShimTable printf_symbols() {
    static const std::vector<ShimSymbol> symbols = [] {
        auto variadic = [](int named, auto handler) {
            return make_sysv_variadic_entry(named, reinterpret_cast<void*>(handler));
        };
        return std::vector<ShimSymbol>{
            WINAPK_SHIM("vsnprintf", g_vsnprintf),
            WINAPK_SHIM("vsprintf", g_vsprintf),
            WINAPK_SHIM("vasprintf", g_vasprintf),
            WINAPK_SHIM("vfprintf", g_vfprintf),
            WINAPK_SHIM("vprintf", g_vprintf),
            WINAPK_SHIM("vdprintf", g_vdprintf),
            WINAPK_SHIM("vswprintf", g_vswprintf),
            WINAPK_SHIM("vfwprintf", g_vfwprintf),
            WINAPK_SHIM("vwprintf", g_vwprintf),
            WINAPK_SHIM("__vsprintf_chk", g_vsprintf_chk),
            WINAPK_SHIM("__vsnprintf_chk", g_vsnprintf_chk),
            WINAPK_SHIM("__android_log_vprint", g_android_log_vprint),
            {"printf", variadic(1, &h_printf)},
            {"fprintf", variadic(2, &h_fprintf)},
            {"dprintf", variadic(2, &h_dprintf)},
            {"sprintf", variadic(2, &h_sprintf)},
            {"snprintf", variadic(3, &h_snprintf)},
            {"asprintf", variadic(2, &h_asprintf)},
            {"swprintf", variadic(3, &h_swprintf)},
            {"fwprintf", variadic(2, &h_fwprintf)},
            {"wprintf", variadic(1, &h_wprintf)},
            {"__sprintf_chk", variadic(4, &h_sprintf_chk)},
            {"__snprintf_chk", variadic(5, &h_snprintf_chk)},
            WINAPK_SHIM("openlog", g_openlog),
            WINAPK_SHIM("closelog", g_closelog),
            WINAPK_SHIM("setlogmask", g_setlogmask),
            WINAPK_SHIM("vsyslog", g_vsyslog),
            {"syslog", variadic(2, &h_syslog)},
            {"__android_log_print", variadic(3, &h_android_log_print)},
            WINAPK_SHIM("__android_log_buf_write", g_android_log_buf_write),
            {"__android_log_buf_print", variadic(4, &h_android_log_buf_print)},
            {"__android_log_assert", variadic(3, &h_android_log_assert)},
        };
    }();
    return ShimTable{symbols.data(), symbols.size()};
}

}  // namespace winapk::bionic
