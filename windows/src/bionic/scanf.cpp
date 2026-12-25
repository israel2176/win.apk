// scanf.cpp -- the scanf family for guest code, narrow and wide, from text and from streams.
//
// Bionic's conversions (AOSP 14, libc/stdio/vfscanf.cpp and vfwscanf.cpp): what each takes from the input, what it
// puts back, and which end is EOF and which a count. Beside C's, %m allocates and %b reads binary. The arguments are
// all pointers, in the guest's System V va_list; Android's long is 64 bits, its wchar_t 32 and its long double 128.

#include "streams.h"

#include "bionic_internal.h"
#include "winapk/abi_thunk.h"
#include "winapk/mini_bionic.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace winapk::bionic {

namespace {

template <class F>
F* libc(const char* name) {
    return reinterpret_cast<F*>(mini_bionic_resolve(name));
}

bool is_space(int64_t c) {
    if (c < 0x80) return c == ' ' || (c >= '\t' && c <= '\r');
    static const auto iswspace = libc<WINAPK_GUEST_ABI int(uint32_t)>("iswspace");
    return c > 0xff && iswspace(static_cast<uint32_t>(c));
}

// The input a character at a time: a stream's bytes, or for the wide functions its characters.
class Input {
public:
    Input(Stream* s, bool wide) : stream_(s), wide_(wide) {}
    ~Input() { give_back(); }
    // The next one, which stays; -1 at the end or an error.
    int64_t peek() {
        if (!have_) {
            next_ = get();
            have_ = true;
        }
        return next_;
    }
    int64_t take() {
        const int64_t c = peek();
        have_ = false;
        if (c >= 0) ++taken_;
        return c;
    }
    void untake(int64_t c) {
        give_back();
        put_back(c);
        --taken_;
    }
    // The next character whole, from a stream of bytes too: -1 at the end, -2 for bytes that are none.
    int64_t take_character() {
        if (wide_) return take();
        const int64_t c = peek();
        if (c < 0) return -1;
        give_back();
        const uint32_t wc = stream_get_wide(stream_);
        if (wc == 0xffffffffu) return -2;
        taken_ += length(wc);
        return wc;
    }
    void untake_character(int64_t wc) {
        if (wide_) return untake(wc);
        give_back();
        stream_unget_wide(stream_, static_cast<uint32_t>(wc));
        taken_ -= length(static_cast<uint32_t>(wc));
    }
    bool wide() const { return wide_; }
    int64_t taken() const { return taken_; }

private:
    static int length(uint32_t wc) { return wc < 0x80 ? 1 : wc < 0x800 ? 2 : wc < 0x10000 ? 3 : 4; }
    int64_t get() {
        if (!wide_) return stream_get(stream_);
        const uint32_t wc = stream_get_wide(stream_);
        return wc == 0xffffffffu ? -1 : static_cast<int64_t>(wc);
    }
    void put_back(int64_t c) {
        if (wide_) stream_unget_wide(stream_, static_cast<uint32_t>(c));
        else stream_unget(stream_, static_cast<int>(c));
    }
    void give_back() {
        const bool eof = stream_->eof;
        if (have_ && next_ >= 0) put_back(next_);
        if (have_ && next_ < 0) stream_->eof = eof;
        have_ = false;
    }

    Stream* stream_;
    bool wide_;
    bool have_ = false;
    int64_t next_ = 0;
    int64_t taken_ = 0;
};

// The characters of %s, %c and %[: which are taken, and where they go.
struct Set {
    bool all = false, negated = false;
    std::vector<std::pair<int64_t, int64_t>> ranges;
    bool has(int64_t c) const {
        if (all) return true;
        for (const auto& [from, to] : ranges) {
            if (c >= from && c <= to) return !negated;
        }
        return negated;
    }
};
// "abc]", "^]a-z]": after the '['. A '-' at an end, or with a smaller character after it, is itself.
template <class C>
const C* parse_set(const C* p, Set* set) {
    const auto unit = [](C c) { return static_cast<int64_t>(static_cast<std::make_unsigned_t<C>>(c)); };
    if (*p == '^') set->negated = true, ++p;
    bool first = true;
    while (*p && (first || *p != ']')) {
        first = false;
        const int64_t from = unit(*p++);
        int64_t to = from;
        while (*p == '-' && p[1] && p[1] != ']' && unit(p[1]) >= to) {  // [a-c-e] is a to e
            to = unit(p[1]);
            p += 2;
        }
        set->ranges.emplace_back(from, to);
    }
    return *p ? p + 1 : p;
}

// The guest's memory for one of them: its own, or %m's.
class Output {
public:
    Output(void* to, bool wide, bool allocate) : at_(static_cast<uint8_t*>(to)), wide_(wide), allocate_(allocate) {}
    ~Output() {
        static const auto free = libc<WINAPK_GUEST_ABI void(void*)>("free");
        if (memory_) free(memory_);
    }
    bool add(int64_t c, bool byte) {
        if (wide_) return add_bytes(&c, 4);
        if (byte || c < 0x80) return add_bytes(&c, 1);
        std::string utf8;
        const auto wc = static_cast<uint32_t>(c);
        if (wc >= 0x10000) {
            utf8 = {static_cast<char>(0xf0 | wc >> 18), static_cast<char>(0x80 | (wc >> 12 & 0x3f)),
                    static_cast<char>(0x80 | (wc >> 6 & 0x3f)), static_cast<char>(0x80 | (wc & 0x3f))};
        } else if (wc >= 0x800) {
            utf8 = {static_cast<char>(0xe0 | wc >> 12), static_cast<char>(0x80 | (wc >> 6 & 0x3f)),
                    static_cast<char>(0x80 | (wc & 0x3f))};
        } else {
            utf8 = {static_cast<char>(0xc0 | wc >> 6), static_cast<char>(0x80 | (wc & 0x3f))};
        }
        return add_bytes(utf8.data(), utf8.size());
    }
    void* release() { return std::exchange(memory_, nullptr); }

private:
    bool add_bytes(const void* from, size_t n) {
        if (!allocate_) {
            if (at_) std::memcpy(at_, from, n), at_ += n;
            return true;
        }
        if (used_ + n > capacity_) {
            static const auto realloc = libc<WINAPK_GUEST_ABI void*(void*, size_t)>("realloc");
            void* grown = realloc(memory_, capacity_ ? capacity_ * 2 : 32);
            if (!grown) return false;
            memory_ = grown;
            capacity_ = capacity_ ? capacity_ * 2 : 32;
        }
        std::memcpy(static_cast<uint8_t*>(memory_) + used_, from, n);
        used_ += n;
        return true;
    }
    uint8_t* at_;  // null for a suppressed one
    bool wide_, allocate_;
    void* memory_ = nullptr;
    size_t used_ = 0, capacity_ = 0;
};

enum class Length { kNone, kChar, kShort, kLong, kLongDouble };

void store_int(void* to, uint64_t v, Length length) {
    switch (length) {
        case Length::kChar: *static_cast<uint8_t*>(to) = static_cast<uint8_t>(v); break;
        case Length::kShort: *static_cast<uint16_t*>(to) = static_cast<uint16_t>(v); break;
        case Length::kNone: *static_cast<uint32_t*>(to) = static_cast<uint32_t>(v); break;
        default: *static_cast<uint64_t*>(to) = v; break;  // l, ll, j, t, z: all 64 bits
    }
}

int digit_of(int64_t c) {
    if (c >= '0' && c <= '9') return static_cast<int>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<int>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<int>(c - 'A' + 10);
    return 99;
}

// An integer as strtoimax or strtoumax reads one, of `width` characters at most. "0x" with no digit after it is a 0,
// its x put back.
bool scan_int(Input& in, size_t width, int base, bool is_unsigned, bool binary_prefix, uint64_t* out) {
    size_t used = 0;
    const auto more = [&] { return used < width; };
    const auto take = [&] { return ++used, in.take(); };
    int64_t sign = 0;
    if (in.peek() == '+' || in.peek() == '-') sign = take();
    uint64_t value = 0;
    bool digits = false, overflow = false;
    if (more() && in.peek() == '0') {
        take();
        digits = true;
        const int64_t c = more() ? in.peek() : -1;
        const bool hex = (c == 'x' || c == 'X') && (base == 0 || base == 16);
        const bool binary = (c == 'b' || c == 'B') && (base == 0 || (base == 2 && binary_prefix));
        if (hex || binary) {
            take();
            if (more() && digit_of(in.peek()) < (hex ? 16 : 2)) {
                base = hex ? 16 : 2;
            } else {
                in.untake(c);
                width = used;  // the 0 is all there is
            }
        }
        if (base == 0) base = 8;
    }
    if (base == 0) base = 10;
    while (more() && digit_of(in.peek()) < base) {
        const auto d = static_cast<uint64_t>(digit_of(take()));
        digits = true;
        overflow |= __builtin_mul_overflow(value, static_cast<uint64_t>(base), &value);
        overflow |= __builtin_add_overflow(value, d, &value);
    }
    if (!digits) {
        if (sign) in.untake(sign);
        return false;
    }
    const uint64_t limit = is_unsigned ? UINT64_MAX : sign == '-' ? uint64_t{1} << 63 : INT64_MAX;
    if (overflow || value > limit) {
        *guest_errno() = kERANGE;
        value = limit;
        if (is_unsigned) sign = 0;
    }
    *out = sign == '-' ? 0 - value : value;
    return true;
}

// The longest start of the input that begins a number strtod reads whole; what was read past it goes back.
std::string scan_float(Input& in, size_t width) {
    std::vector<int64_t> text;
    size_t good = 0;
    const auto next = [&]() -> int64_t { return text.size() < width ? in.peek() : -1; };
    const auto take = [&] { text.push_back(in.take()); };
    const auto lower = [](int64_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; };
    const auto word = [&](const char* rest) {  // the letters of one, as far as they go
        for (; *rest && lower(next()) == *rest; ++rest) take();
        return !*rest;
    };
    if (next() == '+' || next() == '-') take();
    if (lower(next()) == 'i') {
        if (word("inf")) {
            good = text.size();
            if (word("inity")) good = text.size();
        }
    } else if (lower(next()) == 'n') {
        if (word("nan")) {
            good = text.size();
            if (next() == '(') {
                take();
                while (digit_of(next()) < 99 || next() == '_' || (lower(next()) >= 'g' && lower(next()) <= 'z')) take();
                if (next() == ')') take(), good = text.size();
            }
        }
    } else {
        bool hex = false, digits = false;
        if (next() == '0') {
            take();
            digits = true;
            good = text.size();
            if (lower(next()) == 'x') {
                take();
                hex = true;
                digits = false;
            }
        }
        const auto run = [&] {
            while (digit_of(next()) < (hex ? 16 : 10)) {
                take();
                digits = true;
                good = text.size();
            }
        };
        run();
        if (next() == '.') {
            take();
            if (digits) good = text.size();
            run();
        }
        if (digits && lower(next()) == (hex ? 'p' : 'e')) {
            take();
            if (next() == '+' || next() == '-') take();
            while (next() >= '0' && next() <= '9') {
                take();
                good = text.size();
            }
        }
    }
    while (text.size() > good) {
        in.untake(text.back());
        text.pop_back();
    }
    return {text.begin(), text.end()};
}

template <class C>
int scan(Stream* s, const C* fmt, SysVVaList* va, bool wide) {
    Input in(s, wide);
    int assigned = 0;
    const auto next_pointer = [va] { return reinterpret_cast<void*>(sysv_va_next_gp(va)); };
    const auto input_failure = [&assigned] { return assigned ? assigned : EOF; };
    for (;;) {
        int64_t c = static_cast<int64_t>(static_cast<std::make_unsigned_t<C>>(*fmt++));
        if (c == 0) return assigned;
        if (is_space(c)) {
            while (in.peek() >= 0 && is_space(in.peek())) in.take();
            continue;
        }
        if (c != '%' || *fmt == '%') {
            if (c == '%') ++fmt;
            if (in.peek() < 0) return input_failure();
            if (in.peek() != c) return assigned;
            in.take();
            continue;
        }
        bool suppress = false, allocate = false;
        size_t width = 0;
        Length length = Length::kNone;
        for (;; ++fmt) {
            c = static_cast<int64_t>(*fmt);
            if (c == '*') suppress = true;
            else if (c == 'm') allocate = true;
            else if (c >= '0' && c <= '9') width = width * 10 + static_cast<size_t>(c - '0');
            else if (c == 'h') length = length == Length::kShort ? Length::kChar : Length::kShort;
            else if (c == 'l' || c == 'j' || c == 't' || c == 'z' || c == 'q') length = Length::kLong;
            else if (c == 'L') length = Length::kLongDouble;
            else break;
        }
        if (c == 0) return EOF;
        ++fmt;
        if (c == 'n') {
            if (!suppress) store_int(next_pointer(), static_cast<uint64_t>(in.taken()), length);
            continue;
        }
        const bool text = c == 's' || c == 'S' || c == 'c' || c == 'C' || c == '[';
        if (allocate && (!text || suppress)) {
            std::fprintf(stderr, "[win.apk] guest FORTIFY: scanf 'm' only works with %%c/%%s/%%[ and without '*'\n");
            std::fflush(stderr);
            std::abort();
        }
        Set set;
        if (c == '[') fmt = parse_set(fmt, &set);
        if (in.peek() < 0) return input_failure();
        if (c != '[' && c != 'c' && c != 'C') {
            while (in.peek() >= 0 && is_space(in.peek())) in.take();
            if (in.peek() < 0) return input_failure();
        }
        if (text) {
            const bool to_wide = length == Length::kLong || c == 'S' || c == 'C';
            const bool one = c == 'c' || c == 'C';
            if (width == 0) width = one ? 1 : SIZE_MAX;
            set.all = c != '[';
            void* pointer = suppress ? nullptr : next_pointer();
            Output out(allocate ? nullptr : pointer, to_wide, allocate);
            size_t count = 0;
            for (; count < width; ++count) {
                if (in.peek() < 0) break;
                const bool character = to_wide && !in.wide();
                const int64_t unit = character ? in.take_character() : in.take();
                if (unit < 0) return input_failure();
                if (!one && (!set.has(unit) || (c != '[' && is_space(unit)))) {
                    character ? in.untake_character(unit) : in.untake(unit);
                    break;
                }
                if (!suppress && !out.add(unit, !in.wide())) return input_failure();
            }
            if (s->error) return input_failure();
            if (c == '[' && count == 0) return assigned;
            if (suppress) continue;
            if (!one && !out.add(0, true)) return input_failure();
            if (allocate) *static_cast<void**>(pointer) = out.release();
            ++assigned;
            continue;
        }
        if (std::strchr("eEfFgGaA", static_cast<int>(c)) && c < 0x80) {
            const std::string number = scan_float(in, width ? width : 512);
            if (number.empty()) return assigned;
            if (suppress) continue;
            void* to = next_pointer();
            if (length == Length::kLongDouble) {
                const GuestQuad v = guest_strtold(number.c_str(), nullptr);
                std::memcpy(to, &v, 16);
            } else if (length == Length::kLong) {
                static const auto strtod = libc<WINAPK_GUEST_ABI double(const char*, char**)>("strtod");
                *static_cast<double*>(to) = strtod(number.c_str(), nullptr);
            } else {
                static const auto strtof = libc<WINAPK_GUEST_ABI float(const char*, char**)>("strtof");
                *static_cast<float*>(to) = strtof(number.c_str(), nullptr);
            }
            ++assigned;
            continue;
        }
        int base = 10;
        bool is_unsigned = false;
        switch (c) {
            case 'b': base = 2; break;
            case 'i': base = 0; break;
            case 'O': length = Length::kLong; [[fallthrough]];
            case 'o': base = 8, is_unsigned = true; break;
            case 'u': is_unsigned = true; break;
            case 'p': length = Length::kLong; [[fallthrough]];
            case 'x': case 'X': base = 16, is_unsigned = true; break;
            default:
                if (c >= 'A' && c <= 'Z') length = Length::kLong;  // D, and what nobody knows
        }
        uint64_t value;
        if (!scan_int(in, width ? width : 512, base, is_unsigned, true, &value)) return assigned;
        if (suppress) continue;
        store_int(next_pointer(), value, length);
        ++assigned;
    }
}

WINAPK_GUEST_ABI int g_vsscanf(const char* text, const char* fmt, SysVVaList* va) {
    Stream s;
    stream_over(&s, text, std::strlen(text));
    return scan(&s, fmt, va, false);
}
WINAPK_GUEST_ABI int g_vfscanf(void* f, const char* fmt, SysVVaList* va) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = -1;
    return scan(s, fmt, va, false);
}
WINAPK_GUEST_ABI int g_vscanf(const char* fmt, SysVVaList* va) { return g_vfscanf(guest_stdin(), fmt, va); }
WINAPK_GUEST_ABI int g_vswscanf(const char32_t* text, const char32_t* fmt, SysVVaList* va) {
    static const auto wcstombs = libc<WINAPK_GUEST_ABI size_t(char*, const char32_t*, size_t)>("wcstombs");
    const size_t n = wcstombs(nullptr, text, 0);
    if (n == SIZE_MAX) return EOF;
    std::string utf8(n, '\0');
    wcstombs(utf8.data(), text, n);
    Stream s;
    stream_over(&s, utf8.data(), n);
    return scan(&s, fmt, va, true);
}
WINAPK_GUEST_ABI int g_vfwscanf(void* f, const char32_t* fmt, SysVVaList* va) {
    Stream* s = stream_of(f);
    StreamLock hold(s);
    if (s->wide == 0) s->wide = 1;
    return scan(s, fmt, va, true);
}
WINAPK_GUEST_ABI int g_vwscanf(const char32_t* fmt, SysVVaList* va) { return g_vfwscanf(guest_stdin(), fmt, va); }

}  // namespace

ShimTable scanf_symbols() {
    static const std::vector<ShimSymbol> symbols = [] {
        const auto variadic = [](int named, auto handler) {
            return make_sysv_variadic_entry(named, reinterpret_cast<void*>(handler));
        };
        return std::vector<ShimSymbol>{
            WINAPK_SHIM("vsscanf", g_vsscanf),
            WINAPK_SHIM("vfscanf", g_vfscanf),
            WINAPK_SHIM("vscanf", g_vscanf),
            WINAPK_SHIM("vswscanf", g_vswscanf),
            WINAPK_SHIM("vfwscanf", g_vfwscanf),
            WINAPK_SHIM("vwscanf", g_vwscanf),
            {"sscanf", variadic(2, &g_vsscanf)},
            {"fscanf", variadic(2, &g_vfscanf)},
            {"scanf", variadic(1, &g_vscanf)},
            {"swscanf", variadic(2, &g_vswscanf)},
            {"fwscanf", variadic(2, &g_vfwscanf)},
            {"wscanf", variadic(1, &g_vwscanf)},
        };
    }();
    return ShimTable{symbols.data(), symbols.size()};
}

}  // namespace winapk::bionic
