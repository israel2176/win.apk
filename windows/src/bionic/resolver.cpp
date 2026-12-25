// resolver.cpp -- <resolv.h>, <arpa/nameser.h> and the NDK's android_res_* for guest code.
//
// getaddrinfo is Windows' (socket.cpp). An app that asks DNS itself, for a SRV or a TXT record say, builds a query
// (res_mkquery), sends it (res_send, or both with res_query) and takes the answer apart (ns_parserr, dn_expand). The
// first and last are plain work on a DNS message, here as Bionic's own code does it (BIND's libbind: which byte is
// escaped, what each call returns at a message cut short). Sending goes to the name servers of the PC's default
// network, over UDP and, for an answer that says it was cut, TCP: on a device netd does the same with its default
// network's. What Windows adds on top for its own lookups (its cache, the hosts file, DNS over HTTPS) a raw query does
// not go through.
//
// android_res_nquery and _nsend answer a descriptor that becomes readable with the answer, which android_res_nresult
// reads: a stream socket pair whose other end the query's thread writes.

#include <winsock2.h>
#include <ws2tcpip.h>
// after winsock2.h
#include <iphlpapi.h>
#include <windows.h>

#include "bionic_internal.h"
#include "winapk/guest_abi.h"
#include "winapk/mini_bionic.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace winapk::bionic {

namespace {

constexpr int kENODEV = 19, kEMSGSIZE = 90, kECONNREFUSED = 111, kENETUNREACH = 101;
constexpr int kMaxName = 1025, kMaxCdName = 255, kMaxLabel = 63, kHeader = 12;
// h_errno
constexpr int kHostNotFound = 1, kTryAgain = 2, kNoRecovery = 3, kNoData = 4;

using Bytes = const uint8_t*;

template <class T>
T fail(int error, T value) {
    *guest_errno() = error;
    return value;
}

unsigned get16(Bytes p) { return static_cast<unsigned>(p[0] << 8 | p[1]); }
uint32_t get32(Bytes p) { return static_cast<uint32_t>(get16(p)) << 16 | get16(p + 2); }
void put16(unsigned v, uint8_t* p) { p[0] = static_cast<uint8_t>(v >> 8), p[1] = static_cast<uint8_t>(v); }
void put32(uint32_t v, uint8_t* p) { put16(v >> 16, p), put16(v & 0xffff, p + 2); }

// ---- names: text, wire (a length before each label), compressed (a pointer to one before) ------

bool is_print(uint8_t c) { return c > 0x20 && c < 0x7f; }
uint8_t lower(uint8_t c) { return c >= 'A' && c <= 'Z' ? static_cast<uint8_t>(c + 32) : c; }

// ns_name_ntop: the length of the text, or -1 (EMSGSIZE).
int name_to_text(Bytes src, char* dst, size_t size) {
    std::string out;
    while (const unsigned n = *src++) {
        if (n > kMaxLabel) return fail(kEMSGSIZE, -1);
        if (!out.empty()) out += '.';
        for (unsigned i = 0; i < n; ++i) {
            const uint8_t c = *src++;
            if (std::strchr("\".;\\()@$", c) && c) {
                out += '\\', out += static_cast<char>(c);
            } else if (is_print(c)) {
                out += static_cast<char>(c);
            } else {
                char octets[5];
                std::snprintf(octets, sizeof octets, "\\%03d", c);
                out += octets;
            }
        }
    }
    if (out.empty()) out = ".";
    if (out.size() + 1 > size) return fail(kEMSGSIZE, -1);
    std::memcpy(dst, out.c_str(), out.size() + 1);
    return static_cast<int>(out.size());
}

// ns_name_pton: 1 for a name that ends in a dot, 0 for one that does not, -1 (EMSGSIZE).
int name_from_text(const char* src, uint8_t* dst, size_t size) {
    std::vector<uint8_t> out{0};
    size_t label = 0;  // where the current label's length is
    bool dot = false;
    const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
    for (; *src; ++src) {
        if (dot) {  // one more label after the dot
            out[label] = static_cast<uint8_t>(out.size() - label - 1);
            label = out.size();
            out.push_back(0);
            dot = false;
        }
        int c = static_cast<uint8_t>(*src);
        if (c == '.') {
            if (out.size() == label + 1) {  // an empty label: the root alone
                if (label != 0 || src[1]) return fail(kEMSGSIZE, -1);
                if (size < 1) return fail(kEMSGSIZE, -1);
                dst[0] = 0;
                return 1;
            }
            dot = true;
            continue;
        }
        if (c == '\\') {
            if (!*++src) return fail(kEMSGSIZE, -1);
            c = static_cast<uint8_t>(*src);
            if (is_digit(*src)) {
                if (!is_digit(src[1]) || !is_digit(src[2])) return fail(kEMSGSIZE, -1);
                c = (src[0] - '0') * 100 + (src[1] - '0') * 10 + (src[2] - '0');
                if (c > 255) return fail(kEMSGSIZE, -1);
                src += 2;
            }
        }
        out.push_back(static_cast<uint8_t>(c));
        if (out.size() - label - 1 > kMaxLabel) return fail(kEMSGSIZE, -1);
    }
    out[label] = static_cast<uint8_t>(out.size() - label - 1);
    if (out[label]) out.push_back(0);
    if (out.size() > kMaxCdName || out.size() > size) return fail(kEMSGSIZE, -1);
    std::memcpy(dst, out.data(), out.size());
    return dot ? 1 : 0;
}

// ns_name_unpack: the name at `src` of a message without its pointers; how many bytes it takes there.
int name_unpack(Bytes msg, Bytes eom, Bytes src, uint8_t* dst, size_t size) {
    if (src < msg || src >= eom) return fail(kEMSGSIZE, -1);
    int taken = -1;
    int64_t checked = 0;  // a name that goes round never gets to the message's length
    size_t used = 0;
    Bytes p = src;
    while (const unsigned n = *p++) {
        if ((n & 0xc0) == 0xc0) {
            if (p >= eom) return fail(kEMSGSIZE, -1);
            if (taken < 0) taken = static_cast<int>(p + 1 - src);
            p = msg + ((n & 0x3f) << 8 | *p);
            checked += 2;
            if (p >= eom || checked >= eom - msg) return fail(kEMSGSIZE, -1);
            continue;
        }
        if (n > kMaxLabel || p + n >= eom || used + n + 1 >= size) return fail(kEMSGSIZE, -1);
        dst[used++] = static_cast<uint8_t>(n);
        std::memcpy(dst + used, p, n);
        used += n;
        p += n;
        checked += n + 1;
    }
    if (used >= size) return fail(kEMSGSIZE, -1);
    dst[used] = 0;
    return taken < 0 ? static_cast<int>(p - src) : taken;
}

size_t wire_length(Bytes name) {
    Bytes p = name;
    while (*p) p += *p + 1;
    return static_cast<size_t>(p + 1 - name);
}

bool same_wire(Bytes a, Bytes b) {
    const size_t n = wire_length(a);
    return n == wire_length(b) && std::equal(a, a + n, b, [](uint8_t x, uint8_t y) { return lower(x) == lower(y); });
}

// ns_name_pack: `src` at `dst`, its end a pointer to the same labels of a name before (dnptrs: the message, then
// the names in it, null last), which this one joins.
int name_pack(Bytes src, uint8_t* dst, int size, Bytes* dnptrs, Bytes* last) {
    const Bytes msg = dnptrs ? *dnptrs : nullptr;
    Bytes* end = dnptrs;
    if (msg) {
        while (*end) ++end;
    }
    uint8_t* out = dst;
    uint8_t* const limit = dst + size;
    bool first = true;
    const auto rollback = [&] {
        if (msg && last && end < last) *end = nullptr;
        return fail(kEMSGSIZE, -1);
    };
    for (Bytes p = src; *p; p += *p + 1) {
        if (*p > kMaxLabel) return rollback();
        if (msg) {
            for (Bytes* known = dnptrs + 1; known < end; ++known) {
                // Each label the known name starts one of its tails with.
                for (Bytes at = *known; *at && (*at & 0xc0) == 0; at += *at + 1) {
                    uint8_t whole[kMaxCdName + 1];
                    if (at - msg >= 0x4000 || name_unpack(msg, out + 1, at, whole, sizeof whole) < 0) break;
                    if (!same_wire(whole, p)) continue;
                    if (out + 2 > limit) return rollback();
                    put16(static_cast<unsigned>(at - msg) | 0xc000, out);
                    return static_cast<int>(out + 2 - dst);
                }
            }
            if (first && last && end < last - 1 && out - msg < 0x4000) {
                end[0] = out;
                end[1] = nullptr;
                first = false;
            }
        }
        if (out + *p + 1 > limit) return rollback();
        std::memcpy(out, p, *p + 1u);
        out += *p + 1;
    }
    if (out >= limit) return rollback();
    *out++ = 0;
    return static_cast<int>(out - dst);
}

int name_uncompress(Bytes msg, Bytes eom, Bytes src, char* dst, size_t size) {
    uint8_t wire[kMaxCdName + 1];
    const int n = name_unpack(msg, eom, src, wire, sizeof wire);
    return n < 0 || name_to_text(wire, dst, size) < 0 ? -1 : n;
}
int name_compress(const char* src, uint8_t* dst, size_t size, Bytes* dnptrs, Bytes* last) {
    uint8_t wire[kMaxCdName + 1];
    if (name_from_text(src, wire, sizeof wire) < 0) return -1;
    return name_pack(wire, dst, static_cast<int>(size), dnptrs, last);
}
int name_skip(Bytes* at, Bytes eom) {
    Bytes p = *at;
    while (p < eom) {
        const unsigned n = *p++;
        if (n == 0) return *at = p, 0;
        if ((n & 0xc0) == 0xc0) {
            if (++p > eom) break;
            return *at = p, 0;
        }
        if (n & 0xc0) break;
        p += n;
    }
    return fail(kEMSGSIZE, -1);
}

WINAPK_GUEST_ABI int g_ns_name_ntop(Bytes src, char* dst, size_t size) { return name_to_text(src, dst, size); }
WINAPK_GUEST_ABI int g_ns_name_pton(const char* src, uint8_t* dst, size_t size) {
    return name_from_text(src, dst, size);
}
WINAPK_GUEST_ABI int g_ns_name_ntol(Bytes src, uint8_t* dst, size_t size) {
    size_t used = 0;
    for (;;) {
        const unsigned n = *src++;
        if (n > kMaxLabel || used + n + 1 > size) return fail(kEMSGSIZE, -1);
        dst[used++] = static_cast<uint8_t>(n);
        if (n == 0) return static_cast<int>(used);
        for (unsigned i = 0; i < n; ++i) dst[used++] = lower(*src++);
    }
}
WINAPK_GUEST_ABI int g_ns_name_unpack(Bytes msg, Bytes eom, Bytes src, uint8_t* dst, size_t size) {
    return name_unpack(msg, eom, src, dst, size);
}
WINAPK_GUEST_ABI int g_ns_name_pack(Bytes src, uint8_t* dst, int size, Bytes* dnptrs, Bytes* last) {
    return name_pack(src, dst, size, dnptrs, last);
}
WINAPK_GUEST_ABI int g_ns_name_uncompress(Bytes msg, Bytes eom, Bytes src, char* dst, size_t size) {
    return name_uncompress(msg, eom, src, dst, size);
}
WINAPK_GUEST_ABI int g_ns_name_compress(const char* src, uint8_t* dst, size_t size, Bytes* dnptrs, Bytes* last) {
    return name_compress(src, dst, size, dnptrs, last);
}
WINAPK_GUEST_ABI int g_ns_name_skip(Bytes* at, Bytes eom) { return name_skip(at, eom); }
WINAPK_GUEST_ABI void g_ns_name_rollback(Bytes src, Bytes* dnptrs, Bytes* last) {
    for (; dnptrs < last && *dnptrs; ++dnptrs) {
        if (*dnptrs >= src) {
            *dnptrs = nullptr;
            return;
        }
    }
}
int makecanon(const char* src, char* dst, size_t size) {
    size_t n = std::strlen(src);
    if (n + 2 > size) return fail(kEMSGSIZE, -1);
    std::memcpy(dst, src, n + 1);
    while (n >= 1 && dst[n - 1] == '.' && !(n >= 2 && dst[n - 2] == '\\' && !(n >= 3 && dst[n - 3] == '\\'))) {
        dst[--n] = '\0';
    }
    dst[n] = '.', dst[n + 1] = '\0';
    return 0;
}
WINAPK_GUEST_ABI int g_ns_makecanon(const char* src, char* dst, size_t size) { return makecanon(src, dst, size); }
int samename(const char* a, const char* b) {
    char x[kMaxName], y[kMaxName];
    if (makecanon(a, x, sizeof x) < 0 || makecanon(b, y, sizeof y) < 0) return -1;
    return _stricmp(x, y) == 0 ? 1 : 0;
}
WINAPK_GUEST_ABI int g_ns_samename(const char* a, const char* b) { return samename(a, b); }

WINAPK_GUEST_ABI int g_dn_expand(Bytes msg, Bytes eom, Bytes src, char* dst, int size) {
    const int n = name_uncompress(msg, eom, src, dst, static_cast<size_t>(size));
    if (n > 0 && dst[0] == '.') dst[0] = '\0';
    return n;
}
WINAPK_GUEST_ABI int g_dn_comp(const char* src, uint8_t* dst, int size, Bytes* dnptrs, Bytes* last) {
    return name_compress(src, dst, static_cast<size_t>(size), dnptrs, last);
}
WINAPK_GUEST_ABI int g_dn_skipname(Bytes at, Bytes eom) {
    Bytes p = at;
    return name_skip(&p, eom) < 0 ? -1 : static_cast<int>(p - at);
}
WINAPK_GUEST_ABI int g_dn_count_labels(const char* name) {
    int count = 0;
    const size_t n = std::strlen(name);
    for (size_t i = 0; i < n; ++i) count += name[i] == '.' ? 1 : 0;
    if (count && name[0] == '*') --count;
    if (n && name[n - 1] != '.') ++count;
    return count;
}

WINAPK_GUEST_ABI uint16_t g_ns_get16(Bytes p) { return static_cast<uint16_t>(get16(p)); }
WINAPK_GUEST_ABI uint32_t g_ns_get32(Bytes p) { return get32(p); }
WINAPK_GUEST_ABI void g_ns_put16(uint16_t v, uint8_t* p) { put16(v, p); }
WINAPK_GUEST_ABI void g_ns_put32(uint32_t v, uint8_t* p) { put32(v, p); }

// ns_format_ttl: "1W2D3H4M5S", in small letters when there is more than one unit but no seconds, as BIND writes it.
WINAPK_GUEST_ABI int g_ns_format_ttl(uint64_t ttl, char* dst, size_t size) {
    static const struct {
        uint64_t seconds, wrap;
        char unit;
    } kUnits[] = {{604800, 0, 'W'}, {86400, 7, 'D'}, {3600, 24, 'H'}, {60, 60, 'M'}, {1, 60, 'S'}};
    std::string out;
    int units = 0;
    bool seconds = false;
    for (const auto& u : kUnits) {
        const uint64_t n = u.wrap ? ttl / u.seconds % u.wrap : ttl / u.seconds;
        if (n == 0 && !(u.unit == 'S' && units == 0)) continue;
        out += std::to_string(n) + u.unit;
        ++units;
        seconds = u.unit == 'S';
    }
    if (units > 1 && !seconds) std::transform(out.begin(), out.end(), out.begin(), [](char c) {
        return static_cast<char>(lower(static_cast<uint8_t>(c)));
    });
    if (out.size() + 1 > size) return -1;
    std::memcpy(dst, out.c_str(), out.size() + 1);
    return static_cast<int>(out.size());
}

// ---- a message, record by record ---------------------------------------------------------------

struct GuestMsg {  // ns_msg
    Bytes msg, eom;
    uint16_t id, flags, counts[4];
    Bytes sections[4];
    int32_t section, rr;
    Bytes at;
};
static_assert(sizeof(GuestMsg) == 80);
struct GuestRr {  // ns_rr
    char name[kMaxName];
    uint16_t type, rr_class;
    uint32_t ttl;
    uint16_t length;
    Bytes data;
};
static_assert(offsetof(GuestRr, data) == 1040);

int skip_records(Bytes at, Bytes eom, int section, int count) {
    Bytes p = at;
    for (; count > 0; --count) {
        if (name_skip(&p, eom) < 0) return -1;
        if (section == 0) {
            p += 4;
        } else {
            if (p + 10 > eom) return fail(kEMSGSIZE, -1);
            p += 10 + get16(p + 8);
        }
        if (p > eom) return fail(kEMSGSIZE, -1);
    }
    return static_cast<int>(p - at);
}
WINAPK_GUEST_ABI int g_ns_skiprr(Bytes at, Bytes eom, int section, int count) {
    return skip_records(at, eom, section, count);
}

void set_section(GuestMsg* m, int section) {
    m->section = section;
    m->rr = section == 4 ? -1 : 0;
    m->at = section == 4 ? nullptr : m->sections[section];
}

WINAPK_GUEST_ABI int g_ns_initparse(Bytes msg, int size, GuestMsg* m) {
    *m = {};
    m->msg = msg;
    m->eom = msg + size;
    if (size < kHeader) return fail(kEMSGSIZE, -1);
    m->id = static_cast<uint16_t>(get16(msg));
    m->flags = static_cast<uint16_t>(get16(msg + 2));
    for (int i = 0; i < 4; ++i) m->counts[i] = static_cast<uint16_t>(get16(msg + 4 + i * 2));
    Bytes p = msg + kHeader;
    for (int i = 0; i < 4; ++i) {
        if (m->counts[i] == 0) continue;
        const int n = skip_records(p, m->eom, i, m->counts[i]);
        if (n < 0) return -1;
        m->sections[i] = p;
        p += n;
    }
    if (p != m->eom) return fail(kEMSGSIZE, -1);
    set_section(m, 4);
    return 0;
}

WINAPK_GUEST_ABI int g_ns_parserr(GuestMsg* m, int section, int rr, GuestRr* out) {
    if (section < 0 || section >= 4) return fail(kENODEV, -1);
    if (section != m->section) set_section(m, section);
    if (rr == -1) rr = m->rr;
    if (rr < 0 || rr >= m->counts[section]) return fail(kENODEV, -1);
    if (rr < m->rr) set_section(m, section);
    if (rr > m->rr) {
        const int n = skip_records(m->at, m->eom, section, rr - m->rr);
        if (n < 0) return -1;
        m->at += n;
        m->rr = rr;
    }
    const int n = g_dn_expand(m->msg, m->eom, m->at, out->name, kMaxName);
    if (n < 0) return -1;
    m->at += n;
    if (m->at + 4 > m->eom) return fail(kEMSGSIZE, -1);
    out->type = static_cast<uint16_t>(get16(m->at));
    out->rr_class = static_cast<uint16_t>(get16(m->at + 2));
    m->at += 4;
    out->ttl = 0, out->length = 0, out->data = nullptr;
    if (section != 0) {
        if (m->at + 6 > m->eom) return fail(kEMSGSIZE, -1);
        out->ttl = get32(m->at);
        out->length = static_cast<uint16_t>(get16(m->at + 4));
        m->at += 6;
        if (m->at + out->length > m->eom) return fail(kEMSGSIZE, -1);
        out->data = m->at;
        m->at += out->length;
    }
    if (++m->rr > m->counts[section]) set_section(m, section + 1);
    return 0;
}

int message_flag(const GuestMsg* m, int flag) {
    static const struct {
        uint16_t mask;
        int shift;
    } kFlags[] = {{0x8000, 15}, {0x7800, 11}, {0x0400, 10}, {0x0200, 9}, {0x0100, 8},
                  {0x0080, 7},  {0x0040, 6},  {0x0020, 5},  {0x0010, 4}, {0x000f, 0}};
    return flag < 0 || flag > 9 ? 0 : (m->flags & kFlags[flag].mask) >> kFlags[flag].shift;
}
WINAPK_GUEST_ABI int g_ns_msg_getflag(GuestMsg m, int flag) { return message_flag(&m, flag); }

const char* symbol(int value, char* unknown, const char* prefix, std::initializer_list<std::pair<int, const char*>> l) {
    for (const auto& [n, name] : l) {
        if (n == value) return name;
    }
    std::snprintf(unknown, 20, "%s%d", prefix, value);
    return unknown;
}
WINAPK_GUEST_ABI const char* g_p_class(int value) {
    static thread_local char unknown[20];
    return symbol(value, unknown, "CLASS",
                  {{1, "IN"}, {3, "CHAOS"}, {4, "HS"}, {254, "NONE"}, {255, "ANY"}});
}
WINAPK_GUEST_ABI const char* g_p_type(int value) {
    static thread_local char unknown[20];
    return symbol(value, unknown, "TYPE",
                  {{1, "A"},       {2, "NS"},      {3, "MD"},     {4, "MF"},     {5, "CNAME"},   {6, "SOA"},
                   {7, "MB"},      {8, "MG"},      {9, "MR"},     {10, "NULL"},  {11, "WKS"},    {12, "PTR"},
                   {13, "HINFO"},  {14, "MINFO"},  {15, "MX"},    {16, "TXT"},   {17, "RP"},     {18, "AFSDB"},
                   {19, "X25"},    {20, "ISDN"},   {21, "RT"},    {22, "NSAP"},  {23, "NSAP_PTR"}, {24, "SIG"},
                   {25, "KEY"},    {26, "PX"},     {27, "GPOS"},  {28, "AAAA"},  {29, "LOC"},    {30, "NXT"},
                   {31, "EID"},    {32, "NIMLOC"}, {33, "SRV"},   {34, "ATMA"},  {35, "NAPTR"},  {36, "KX"},
                   {37, "CERT"},   {38, "A6"},     {39, "DNAME"}, {40, "SINK"},  {41, "OPT"},    {42, "APL"},
                   {43, "DS"},     {44, "SSHFP"},  {45, "IPSECKEY"}, {46, "RRSIG"}, {47, "NSEC"}, {48, "DNSKEY"},
                   {49, "DHCID"},  {50, "NSEC3"},  {51, "NSEC3PARAM"}, {55, "HIP"}, {99, "SPF"}, {249, "TKEY"},
                   {250, "TSIG"},  {251, "IXFR"},  {252, "AXFR"}, {253, "MAILB"}, {254, "MAILA"}, {255, "ANY"}});
}
WINAPK_GUEST_ABI const char* g_p_rcode(int value) {
    static thread_local char unknown[20];
    return symbol(value, unknown, "",
                  {{0, "NOERROR"}, {1, "FORMERR"}, {2, "SERVFAIL"}, {3, "NXDOMAIN"}, {4, "NOTIMP"}, {5, "REFUSED"},
                   {6, "YXDOMAIN"}, {7, "YXRRSET"}, {8, "NXRRSET"}, {9, "NOTAUTH"}, {10, "ZONEERR"}});
}

// ---- what a name may be ------------------------------------------------------------------------

bool border_char(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool hostname_ok(const char* name) {
    char before = '.';
    for (const char* p = name; *p; ++p) {
        const char c = *p, after = p[1];
        const bool border = before == '.' || after == '.' || after == '\0';
        if (c != '.' && !(border ? border_char(c) || c == '_' : border_char(c) || c == '-' || c == '_')) return false;
        before = c;
    }
    return true;
}
WINAPK_GUEST_ABI int g_res_hnok(const char* name) { return hostname_ok(name); }
WINAPK_GUEST_ABI int g_res_ownok(const char* name) {
    return hostname_ok(name[0] == '*' && (name[1] == '.' || !name[1]) ? name + (name[1] ? 2 : 1) : name);
}
WINAPK_GUEST_ABI int g_res_dnok(const char* name) {
    return std::all_of(name, name + std::strlen(name), [](char c) { return is_print(static_cast<uint8_t>(c)); });
}
WINAPK_GUEST_ABI int g_res_mailok(const char* name) {
    if (!*name) return 1;
    bool escaped = false;
    const char* p = name;
    for (; *p && (*p != '.' || escaped); ++p) {
        if (!is_print(static_cast<uint8_t>(*p))) return 0;
        escaped = !escaped && *p == '\\';
    }
    return *p ? hostname_ok(p + 1) : 0;
}

// ---- queries -----------------------------------------------------------------------------------

unsigned random_id() {
    static thread_local std::random_device random;
    return random() & 0xffff;
}
WINAPK_GUEST_ABI unsigned g_res_randomid() { return random_id(); }

int make_query(int opcode, const char* name, int cls, int type, const uint8_t* data, uint8_t* buf, int size) {
    if (!buf || size < kHeader) return -1;
    std::memset(buf, 0, kHeader);
    put16(random_id(), buf);
    buf[2] = static_cast<uint8_t>((opcode & 0xf) << 3 | 1);  // RD: the server asks the others
    if (opcode == 1) {  // IQUERY, from before PTR
        return data ? -1 : fail(kEINVAL, -1);
    }
    if (opcode != 0 && opcode != 4) return -1;  // QUERY, NOTIFY
    const Bytes pointers[20] = {buf};
    const int n = name_compress(name, buf + kHeader, static_cast<size_t>(size - kHeader), const_cast<Bytes*>(pointers),
                                const_cast<Bytes*>(pointers + 20));
    if (n < 0 || kHeader + n + 4 > size) return n < 0 ? -1 : fail(kEMSGSIZE, -1);
    put16(static_cast<unsigned>(type), buf + kHeader + n);
    put16(static_cast<unsigned>(cls), buf + kHeader + n + 2);
    put16(1, buf + 4);
    return kHeader + n + 4;
}
WINAPK_GUEST_ABI int g_res_mkquery(int opcode, const char* name, int cls, int type, const uint8_t* data, int,
                                   const uint8_t*, uint8_t* buf, int size) {
    return make_query(opcode, name, cls, type, data, buf, size);
}
WINAPK_GUEST_ABI int g_res_nmkquery(void*, int opcode, const char* name, int cls, int type, const uint8_t* data, int,
                                    const uint8_t*, uint8_t* buf, int size) {
    return make_query(opcode, name, cls, type, data, buf, size);
}

int name_in_query(const char* name, int type, int cls, Bytes buf, Bytes eom) {
    if (buf + kHeader > eom) return -1;
    Bytes p = buf + kHeader;
    for (unsigned n = get16(buf + 4); n > 0; --n) {
        char asked[kMaxName];
        const int taken = g_dn_expand(buf, eom, p, asked, sizeof asked);
        if (taken < 0 || p + taken + 4 > eom) return -1;
        p += taken + 4;
        if (static_cast<int>(get16(p - 4)) == type && static_cast<int>(get16(p - 2)) == cls &&
            samename(asked, name) == 1) {
            return 1;
        }
    }
    return 0;
}
WINAPK_GUEST_ABI int g_res_nameinquery(const char* name, int type, int cls, Bytes buf, Bytes eom) {
    return name_in_query(name, type, cls, buf, eom);
}
int queries_match(Bytes a, Bytes a_end, Bytes b, Bytes b_end) {
    if (a + kHeader > a_end || b + kHeader > b_end) return -1;
    if (get16(a + 4) != get16(b + 4)) return 0;
    Bytes p = a + kHeader;
    for (unsigned n = get16(a + 4); n > 0; --n) {
        char name[kMaxName];
        const int taken = g_dn_expand(a, a_end, p, name, sizeof name);
        if (taken < 0 || p + taken + 4 > a_end) return -1;
        p += taken + 4;
        if (!name_in_query(name, static_cast<int>(get16(p - 4)), static_cast<int>(get16(p - 2)), b, b_end)) return 0;
    }
    return 1;
}
WINAPK_GUEST_ABI int g_res_queriesmatch(Bytes a, Bytes a_end, Bytes b, Bytes b_end) {
    return queries_match(a, a_end, b, b_end);
}

// ---- the name servers --------------------------------------------------------------------------

struct Network {
    std::vector<sockaddr_storage> servers;
    std::string suffix;  // the search domain
};

std::vector<sockaddr_storage>& test_servers() {
    static std::vector<sockaddr_storage> servers;
    return servers;
}

// The default network's: of the adapters that are up and have a gateway, the one Windows sends by (the lowest
// metric). None has one: any that names a server.
Network default_network() {
    Network out;
    if (!test_servers().empty()) {
        out.servers = test_servers();
        out.suffix = "test";
        return out;
    }
    ULONG size = 32 * 1024;
    std::vector<char> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 3 && rc == ERROR_BUFFER_OVERFLOW; ++tries) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_UNSPEC,
                                  GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_FRIENDLY_NAME |
                                      GAA_FLAG_INCLUDE_GATEWAYS,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (rc != NO_ERROR) return out;
    const IP_ADAPTER_ADDRESSES* best = nullptr;
    const auto metric = [](const IP_ADAPTER_ADDRESSES* a) {
        return std::pair(a->FirstGatewayAddress ? 0 : 1, a->Ipv4Metric);
    };
    for (auto* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || !a->FirstDnsServerAddress) continue;
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        if (!best || metric(a) < metric(best)) best = a;
    }
    if (!best) return out;
    for (const auto* d = best->FirstDnsServerAddress; d; d = d->Next) {
        const SOCKET_ADDRESS& at = d->Address;
        if (at.lpSockaddr->sa_family == AF_INET6) {
            // fec0:0:0:ffff::1 to 3: what Windows lists for an adapter with no IPv6 server.
            const auto& a6 = reinterpret_cast<const sockaddr_in6*>(at.lpSockaddr)->sin6_addr;
            if (a6.u.Byte[0] == 0xfe && (a6.u.Byte[1] & 0xc0) == 0xc0) continue;
        }
        sockaddr_storage s{};
        std::memcpy(&s, at.lpSockaddr, std::min<size_t>(sizeof s, static_cast<size_t>(at.iSockaddrLength)));
        reinterpret_cast<sockaddr_in*>(&s)->sin_port = htons(53);  // at the same place in a sockaddr_in6
        out.servers.push_back(s);
    }
    for (const wchar_t* c = best->DnsSuffix; c && *c && *c < 0x80; ++c) out.suffix += static_cast<char>(*c);
    return out;
}

int address_length(const sockaddr_storage& s) {
    return s.ss_family == AF_INET6 ? static_cast<int>(sizeof(sockaddr_in6)) : static_cast<int>(sizeof(sockaddr_in));
}

bool wait_for(SOCKET s, bool write, int ms) {
    WSAPOLLFD p{s, static_cast<SHORT>(write ? POLLWRNORM : POLLRDNORM), 0};
    return ms > 0 && WSAPoll(&p, 1, ms) == 1;
}

SOCKET connect_to(const sockaddr_storage& server, int type, int ms) {
    const SOCKET s = ::socket(server.ss_family, type, 0);
    if (s == INVALID_SOCKET) return s;
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
    int error = 0, n = sizeof error;
    if (::connect(s, reinterpret_cast<const sockaddr*>(&server), address_length(server)) == 0 ||
        (WSAGetLastError() == WSAEWOULDBLOCK && wait_for(s, true, ms) &&
         getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &n) == 0 && error == 0)) {
        return s;
    }
    closesocket(s);
    return INVALID_SOCKET;
}

// Whether `answer` is one to `query`: its id, a response, the same questions.
bool answers(const std::vector<uint8_t>& answer, const std::vector<uint8_t>& query) {
    return answer.size() >= kHeader && query.size() >= kHeader && get16(answer.data()) == get16(query.data()) &&
           (answer[2] & 0x80) && (get16(answer.data() + 4) == 0 ||
                                  queries_match(query.data(), query.data() + query.size(), answer.data(),
                                                answer.data() + answer.size()) == 1);
}

bool ask_udp(const sockaddr_storage& server, const std::vector<uint8_t>& query, int ms, std::vector<uint8_t>* answer) {
    const SOCKET s = connect_to(server, SOCK_DGRAM, ms);
    if (s == INVALID_SOCKET) return false;
    bool ok = false;
    if (::send(s, reinterpret_cast<const char*>(query.data()), static_cast<int>(query.size()), 0) > 0) {
        const ULONGLONG until = GetTickCount64() + static_cast<ULONGLONG>(ms);
        while (!ok) {
            const ULONGLONG now = GetTickCount64();
            if (now >= until || !wait_for(s, false, static_cast<int>(until - now))) break;
            answer->resize(65535);
            const int n = ::recv(s, reinterpret_cast<char*>(answer->data()), 65535, 0);
            if (n < 0) break;  // nobody listens at the port
            answer->resize(static_cast<size_t>(n));
            ok = answers(*answer, query);
        }
    }
    closesocket(s);
    return ok;
}

bool ask_tcp(const sockaddr_storage& server, const std::vector<uint8_t>& query, int ms, std::vector<uint8_t>* answer) {
    const SOCKET s = connect_to(server, SOCK_STREAM, ms);
    if (s == INVALID_SOCKET) return false;
    std::vector<uint8_t> framed(query.size() + 2);
    put16(static_cast<unsigned>(query.size()), framed.data());
    std::copy(query.begin(), query.end(), framed.begin() + 2);
    bool ok = ::send(s, reinterpret_cast<const char*>(framed.data()), static_cast<int>(framed.size()), 0) ==
              static_cast<int>(framed.size());
    const auto take = [&](uint8_t* to, size_t n) {
        while (n > 0) {
            const int got =
                wait_for(s, false, ms) ? ::recv(s, reinterpret_cast<char*>(to), static_cast<int>(n), 0) : -1;
            if (got <= 0) return false;
            to += got, n -= static_cast<size_t>(got);
        }
        return true;
    };
    uint8_t length[2];
    if (ok && (ok = take(length, 2))) {
        answer->resize(get16(length));
        ok = take(answer->data(), answer->size()) && answers(*answer, query);
    }
    closesocket(s);
    return ok;
}

// Bionic's res_nsend: each server in turn, twice, five seconds the first time. 0 or a Linux errno.
int send_query(const std::vector<uint8_t>& query, bool retry, std::vector<uint8_t>* answer) {
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!started) return kENETUNREACH;
    const Network network = default_network();
    if (network.servers.empty()) return kENETUNREACH;
    const ULONGLONG start = GetTickCount64();
    for (int round = 0; round < (retry ? 2 : 1); ++round) {
        const int ms = round == 0 ? 5000 : std::max<int>(1000, 10000 / static_cast<int>(network.servers.size()));
        for (const sockaddr_storage& server : network.servers) {
            if (!ask_udp(server, query, ms, answer)) continue;
            const int rcode = (*answer)[3] & 0xf;
            const bool more = &server != &network.servers.back();
            if ((rcode == 2 || rcode == 4 || rcode == 5) && more) continue;  // SERVFAIL, NOTIMP, REFUSED: ask the next
            if ((*answer)[2] & 0x02) {  // TC
                std::vector<uint8_t> whole;
                if (ask_tcp(server, query, ms, &whole)) *answer = std::move(whole);
            }
            return 0;
        }
    }
    return GetTickCount64() - start < 1000 ? kECONNREFUSED : kETIMEDOUT;
}

int send_into(const uint8_t* msg, int length, uint8_t* answer, int size) {
    if (size < kHeader) return fail(kEINVAL, -1);
    std::vector<uint8_t> got;
    if (const int error = send_query({msg, msg + length}, true, &got)) return fail(error, -1);
    std::memcpy(answer, got.data(), std::min(got.size(), static_cast<size_t>(size)));
    return static_cast<int>(got.size());
}
WINAPK_GUEST_ABI int g_res_send(const uint8_t* msg, int length, uint8_t* answer, int size) {
    return send_into(msg, length, answer, size);
}
WINAPK_GUEST_ABI int g_res_nsend(void*, const uint8_t* msg, int length, uint8_t* answer, int size) {
    return send_into(msg, length, answer, size);
}

int* h_errno_here() {
    static const auto at = reinterpret_cast<WINAPK_GUEST_ABI int* (*)()>(mini_bionic_resolve("__get_h_errno"));
    return at();
}

int query(const char* name, int cls, int type, uint8_t* answer, int size) {
    std::vector<uint8_t> asked(1024);
    const int n = make_query(0, name, cls, type, nullptr, asked.data(), static_cast<int>(asked.size()));
    if (n <= 0) return *h_errno_here() = kNoRecovery, n;
    asked.resize(static_cast<size_t>(n));
    const int got = send_into(asked.data(), n, answer, size);
    if (got < 0) return *h_errno_here() = kTryAgain, got;
    const int rcode = answer[3] & 0xf;
    if (rcode == 0 && get16(answer + 6) != 0) return got;
    *h_errno_here() = rcode == 0 ? kNoData : rcode == 3 ? kHostNotFound : rcode == 2 ? kTryAgain : kNoRecovery;
    return -1;
}
int query_domain(const char* name, const char* domain, int cls, int type, uint8_t* answer, int size) {
    std::string whole = name;
    if (domain) {
        whole += std::string(".") + domain;
    } else if (!whole.empty() && whole.back() == '.') {
        whole.pop_back();
    }
    if (whole.size() >= kMaxName) return *h_errno_here() = kNoRecovery, -1;
    return query(whole.c_str(), cls, type, answer, size);
}
// A name with a dot as it is and then in the network's search domain, one without the other way round.
int search(const char* name, int cls, int type, uint8_t* answer, int size) {
    *h_errno_here() = kHostNotFound;
    const size_t length = std::strlen(name);
    const bool dots = std::strchr(name, '.') != nullptr;
    if (length && name[length - 1] == '.') return query_domain(name, nullptr, cls, type, answer, size);
    const std::string suffix = default_network().suffix;
    int first_error = 0;
    if (dots) {
        const int n = query_domain(name, nullptr, cls, type, answer, size);
        if (n > 0) return n;
        first_error = *h_errno_here();
        if (first_error == kTryAgain && *guest_errno() == kECONNREFUSED) return -1;
    }
    bool no_data = false;
    if (!suffix.empty()) {
        const int n = query_domain(name, suffix.c_str(), cls, type, answer, size);
        if (n > 0) return n;
        no_data = *h_errno_here() == kNoData;
    }
    if (!dots) {
        const int n = query_domain(name, nullptr, cls, type, answer, size);
        if (n > 0) return n;
    }
    if (first_error) *h_errno_here() = first_error;
    else if (no_data) *h_errno_here() = kNoData;
    return -1;
}
WINAPK_GUEST_ABI int g_res_query(const char* name, int cls, int type, uint8_t* answer, int size) {
    return query(name, cls, type, answer, size);
}
WINAPK_GUEST_ABI int g_res_nquery(void*, const char* name, int cls, int type, uint8_t* answer, int size) {
    return query(name, cls, type, answer, size);
}
WINAPK_GUEST_ABI int g_res_querydomain(const char* name, const char* domain, int cls, int type, uint8_t* answer,
                                       int size) {
    return query_domain(name, domain, cls, type, answer, size);
}
WINAPK_GUEST_ABI int g_res_nquerydomain(void*, const char* name, const char* domain, int cls, int type,
                                        uint8_t* answer, int size) {
    return query_domain(name, domain, cls, type, answer, size);
}
WINAPK_GUEST_ABI int g_res_search(const char* name, int cls, int type, uint8_t* answer, int size) {
    return search(name, cls, type, answer, size);
}
WINAPK_GUEST_ABI int g_res_nsearch(void*, const char* name, int cls, int type, uint8_t* answer, int size) {
    return search(name, cls, type, answer, size);
}

// A resolver's state is the network's, asked for at each query: there is none to make or to close. Nor are there
// host aliases, or a server to compare an address with.
WINAPK_GUEST_ABI int g_res_init() { return 0; }
WINAPK_GUEST_ABI int g_res_ninit(void*) { return 0; }
WINAPK_GUEST_ABI void g_res_close() {}
WINAPK_GUEST_ABI void g_res_nclose(void*) {}
WINAPK_GUEST_ABI const char* g_res_hostalias(const char*) { return nullptr; }
WINAPK_GUEST_ABI const char* g_res_nhostalias(void*, const char*, char*, size_t) { return nullptr; }
WINAPK_GUEST_ABI int g_res_isourserver(const void*) { return 0; }
WINAPK_GUEST_ABI void g_res_set_hook(void*) {}  // a hook sees the state's servers, which it has none of

// ---- the NDK's asynchronous queries ------------------------------------------------------------

template <class F>
F shim(const char* name) {
    return reinterpret_cast<F>(mini_bionic_resolve(name));
}

int close_guest(int fd) {
    static const auto close = shim<WINAPK_GUEST_ABI int (*)(int)>("close");
    return close(fd);
}

// The descriptor the answer comes on, or -errno.
int ask_later(std::vector<uint8_t> asked, uint32_t flags) {
    int ends[2];
    const int error_before = *guest_errno();
    if (shim<WINAPK_GUEST_ABI int (*)(int, int, int, int*)>("socketpair")(1, 1 /* SOCK_STREAM */, 0, ends) < 0) {
        const int error = *guest_errno();
        *guest_errno() = error_before;
        return -error;
    }
    std::thread([asked = std::move(asked), flags, to = ends[1]] {
        std::vector<uint8_t> answer;
        const int error = send_query(asked, (flags & 1) == 0 /* ANDROID_RESOLV_NO_RETRY */, &answer);
        uint8_t head[8];
        put32(static_cast<uint32_t>(error), head);
        put32(static_cast<uint32_t>(error ? 0 : answer.size()), head + 4);
        answer.insert(answer.begin(), head, head + 8);
        fd_write(to, answer.data(), error ? 8 : answer.size());
        close_guest(to);
    }).detach();
    return ends[0];
}

WINAPK_GUEST_ABI int g_android_res_nsend(uint64_t, const uint8_t* msg, size_t length, uint32_t flags) {
    if (!msg || length > 8192) return -kEMSGSIZE;
    if (length < kHeader) return -kEINVAL;
    return ask_later({msg, msg + length}, flags);
}
WINAPK_GUEST_ABI int g_android_res_nquery(uint64_t, const char* name, int cls, int type, uint32_t flags) {
    std::vector<uint8_t> asked(1024);
    const int n = make_query(0, name, cls, type, nullptr, asked.data(), static_cast<int>(asked.size()));
    if (n < 0) return -kEMSGSIZE;
    asked.resize(static_cast<size_t>(n));
    return ask_later(std::move(asked), flags);
}
WINAPK_GUEST_ABI int g_android_res_nresult(int fd, int* rcode, uint8_t* answer, size_t size) {
    const auto read_guest = shim<WINAPK_GUEST_ABI int64_t (*)(int, void*, size_t)>("read");
    const auto take = [&](uint8_t* to, size_t n) {
        while (n > 0) {
            const int64_t got = read_guest(fd, to, n);
            if (got < 0 && *guest_errno() == kEINTR) continue;
            if (got <= 0) return false;
            to += got, n -= static_cast<size_t>(got);
        }
        return true;
    };
    uint8_t head[8];
    int result;
    std::vector<uint8_t> got;
    if (!take(head, 8)) {
        result = -kEBADF;
    } else if (const auto error = static_cast<int>(get32(head))) {
        result = -error;
    } else {
        got.resize(get32(head + 4));
        if (!take(got.data(), got.size()) || got.size() < kHeader) {
            result = -kEBADF;
        } else if (got.size() > size) {
            result = -kEMSGSIZE;
        } else {
            std::memcpy(answer, got.data(), got.size());
            if (rcode) *rcode = got[3] & 0xf;
            result = static_cast<int>(got.size());
        }
    }
    close_guest(fd);
    return result;
}
WINAPK_GUEST_ABI void g_android_res_cancel(int fd) { close_guest(fd); }

// ---- base64, which <resolv.h> has too ----------------------------------------------------------

constexpr char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

WINAPK_GUEST_ABI int g_b64_ntop(const uint8_t* src, size_t n, char* dst, size_t size) {
    std::string out;
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = static_cast<uint32_t>(src[i]) << 16 | (i + 1 < n ? src[i + 1] : 0) << 8 |
                           (i + 2 < n ? src[i + 2] : 0);
        out += kBase64[v >> 18];
        out += kBase64[v >> 12 & 63];
        out += i + 1 < n ? kBase64[v >> 6 & 63] : '=';
        out += i + 2 < n ? kBase64[v & 63] : '=';
    }
    if (out.size() >= size) return -1;
    std::memcpy(dst, out.c_str(), out.size() + 1);
    return static_cast<int>(out.size());
}
WINAPK_GUEST_ABI int g_b64_pton(const char* src, uint8_t* dst, size_t size) {
    const auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
    uint32_t bits = 0;
    int digits = 0;
    size_t used = 0;
    for (; *src && *src != '='; ++src) {
        if (space(*src)) continue;
        const char* at = std::strchr(kBase64, *src);
        if (!at) return -1;
        bits = bits << 6 | static_cast<uint32_t>(at - kBase64);
        if (++digits % 4 == 1) continue;
        const int left = digits % 4 ? 8 - digits % 4 * 2 : 0;  // 4, 2, 0 bits not of this byte
        if (dst) {
            if (used >= size) return -1;
            dst[used] = static_cast<uint8_t>(bits >> left);
        }
        ++used;
    }
    int pad = 0;
    for (; *src; ++src) {
        if (*src == '=') ++pad;
        else if (!space(*src)) return -1;
    }
    const int rest = digits % 4;
    if (rest == 1 || pad != (rest ? 4 - rest : 0)) return -1;
    if (rest && (bits & (rest == 2 ? 0xf : 0x3))) return -1;  // bits that say nothing are zero
    return static_cast<int>(used);
}

const ShimSymbol kSymbols[] = {
    WINAPK_SHIM("dn_expand", g_dn_expand),
    WINAPK_SHIM("__dn_expand", g_dn_expand),
    WINAPK_SHIM("__dn_comp", g_dn_comp),
    WINAPK_SHIM("__dn_skipname", g_dn_skipname),
    WINAPK_SHIM("__dn_count_labels", g_dn_count_labels),
    WINAPK_SHIM("__p_class", g_p_class),
    WINAPK_SHIM("__p_type", g_p_type),
    WINAPK_SHIM("__p_rcode", g_p_rcode),
    WINAPK_SHIM("__b64_ntop", g_b64_ntop),
    WINAPK_SHIM("__b64_pton", g_b64_pton),
    WINAPK_SHIM("res_init", g_res_init),
    WINAPK_SHIM("res_mkquery", g_res_mkquery),
    WINAPK_SHIM("res_query", g_res_query),
    WINAPK_SHIM("res_search", g_res_search),
    WINAPK_SHIM("__res_ninit", g_res_ninit),
    WINAPK_SHIM("__res_close", g_res_close),
    WINAPK_SHIM("__res_nclose", g_res_nclose),
    WINAPK_SHIM("__hostalias", g_res_hostalias),
    WINAPK_SHIM("__res_hostalias", g_res_nhostalias),
    WINAPK_SHIM("__res_isourserver", g_res_isourserver),
    WINAPK_SHIM("__res_send_setqhook", g_res_set_hook),
    WINAPK_SHIM("__res_send_setrhook", g_res_set_hook),
    WINAPK_SHIM("__res_hnok", g_res_hnok),
    WINAPK_SHIM("__res_ownok", g_res_ownok),
    WINAPK_SHIM("__res_dnok", g_res_dnok),
    WINAPK_SHIM("__res_mailok", g_res_mailok),
    WINAPK_SHIM("__res_randomid", g_res_randomid),
    WINAPK_SHIM("__res_nmkquery", g_res_nmkquery),
    WINAPK_SHIM("__res_nameinquery", g_res_nameinquery),
    WINAPK_SHIM("__res_queriesmatch", g_res_queriesmatch),
    WINAPK_SHIM("__res_send", g_res_send),
    WINAPK_SHIM("__res_nsend", g_res_nsend),
    WINAPK_SHIM("__res_nquery", g_res_nquery),
    WINAPK_SHIM("__res_nsearch", g_res_nsearch),
    WINAPK_SHIM("__res_querydomain", g_res_querydomain),
    WINAPK_SHIM("__res_nquerydomain", g_res_nquerydomain),
    WINAPK_SHIM("ns_get16", g_ns_get16),
    WINAPK_SHIM("ns_get32", g_ns_get32),
    WINAPK_SHIM("ns_put16", g_ns_put16),
    WINAPK_SHIM("ns_put32", g_ns_put32),
    WINAPK_SHIM("_getshort", g_ns_get16),
    WINAPK_SHIM("_getlong", g_ns_get32),
    WINAPK_SHIM("__putshort", g_ns_put16),
    WINAPK_SHIM("__putlong", g_ns_put32),
    WINAPK_SHIM("ns_format_ttl", g_ns_format_ttl),
    WINAPK_SHIM("ns_initparse", g_ns_initparse),
    WINAPK_SHIM("ns_parserr", g_ns_parserr),
    WINAPK_SHIM("ns_skiprr", g_ns_skiprr),
    WINAPK_SHIM("ns_msg_getflag", g_ns_msg_getflag),
    WINAPK_SHIM("ns_name_ntol", g_ns_name_ntol),
    WINAPK_SHIM("ns_name_ntop", g_ns_name_ntop),
    WINAPK_SHIM("ns_name_pton", g_ns_name_pton),
    WINAPK_SHIM("ns_name_unpack", g_ns_name_unpack),
    WINAPK_SHIM("ns_name_pack", g_ns_name_pack),
    WINAPK_SHIM("ns_name_uncompress", g_ns_name_uncompress),
    WINAPK_SHIM("ns_name_compress", g_ns_name_compress),
    WINAPK_SHIM("ns_name_skip", g_ns_name_skip),
    WINAPK_SHIM("ns_name_rollback", g_ns_name_rollback),
    WINAPK_SHIM("ns_makecanon", g_ns_makecanon),
    WINAPK_SHIM("ns_samename", g_ns_samename),
    WINAPK_SHIM("android_res_nquery", g_android_res_nquery),
    WINAPK_SHIM("android_res_nsend", g_android_res_nsend),
    WINAPK_SHIM("android_res_nresult", g_android_res_nresult),
    WINAPK_SHIM("android_res_cancel", g_android_res_cancel),
};

}  // namespace

int resolver_message_flag(const void* msg, int flag) { return message_flag(static_cast<const GuestMsg*>(msg), flag); }

void resolver_set_test_servers(const void* sockaddrs, size_t count) {
    const auto* s = static_cast<const sockaddr_storage*>(sockaddrs);
    test_servers().assign(s, s + count);
}

ShimTable resolver_symbols() { return WINAPK_SHIM_TABLE(kSymbols); }

}  // namespace winapk::bionic
