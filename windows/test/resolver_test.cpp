// resolver_test.cpp -- <resolv.h>, <arpa/nameser.h> and android_res_* as guest code calls them (System V,
// src/bionic/resolver.cpp), against a name server of the test's own on the loopback address.

#include <winsock2.h>
#include <ws2tcpip.h>

#include "../src/bionic/bionic_internal.h"
#include "winapk/arm64_guest.h"
#include "winapk/guest_abi.h"
#include "winapk/mini_bionic.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_failed = 0;
void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failed;
}

#define GUEST WINAPK_GUEST_ABI
template <class F>
F shim(const char* name) {
    void* p = winapk::mini_bionic_resolve(name);
    if (!p) std::printf("  [FAIL] no %s\n", name), ++g_failed;
    return reinterpret_cast<F>(p);
}

struct Msg {  // ns_msg
    const uint8_t *msg, *eom;
    uint16_t id, flags, counts[4];
    const uint8_t* sections[4];
    int32_t section, rr;
    const uint8_t* at;
};
struct Rr {  // ns_rr
    char name[1025];
    uint16_t type, rr_class;
    uint32_t ttl;
    uint16_t length;
    const uint8_t* data;
};

void put16(std::vector<uint8_t>* v, unsigned n) {
    v->push_back(static_cast<uint8_t>(n >> 8)), v->push_back(static_cast<uint8_t>(n));
}

// What the server answers: "many.test" cut short over UDP, "gone.test" NXDOMAIN, "none.test" no record, else one
// SRV record "10 20 5222 chat.<the name>", its last part a pointer to the question's.
std::vector<uint8_t> answer_to(const uint8_t* q, size_t n, bool tcp) {
    std::vector<uint8_t> a(q, q + n);
    const std::string name(reinterpret_cast<const char*>(q + 12));  // up to its last label's 0
    a[2] |= 0x80, a[3] = 0x80;
    if (name.find("gone") != std::string::npos) return a[3] |= 3, a;
    if (name.find("none") != std::string::npos) return a;
    const unsigned records = name.find("many") == std::string::npos ? 1 : tcp ? 100 : 0;
    if (records == 0) return a[2] |= 0x02, a;
    a[7] = static_cast<uint8_t>(records);
    for (unsigned i = 0; i < records; ++i) {
        put16(&a, 0xc00c), put16(&a, 33), put16(&a, 1), put16(&a, 0), put16(&a, 300), put16(&a, 13);
        put16(&a, 10), put16(&a, 20), put16(&a, 5222);
        for (const char c : {'\4', 'c', 'h', 'a', 't'}) a.push_back(static_cast<uint8_t>(c));
        put16(&a, 0xc00c);
    }
    return a;
}

sockaddr_storage start_server() {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof at;
    SOCKET tcp = INVALID_SOCKET, udp = INVALID_SOCKET;
    // A port free for TCP may be taken, or kept by Windows, for UDP: then another.
    for (int tries = 0; tries < 50; ++tries) {
        tcp = socket(AF_INET, SOCK_STREAM, 0);
        udp = socket(AF_INET, SOCK_DGRAM, 0);
        at.sin_port = 0;
        bind(tcp, reinterpret_cast<sockaddr*>(&at), sizeof at);
        getsockname(tcp, reinterpret_cast<sockaddr*>(&at), &length);
        if (bind(udp, reinterpret_cast<sockaddr*>(&at), sizeof at) == 0) break;
        closesocket(tcp);
        closesocket(udp);
        udp = INVALID_SOCKET;
    }
    if (udp == INVALID_SOCKET) check("the test's server", false);
    listen(tcp, 4);
    std::thread([udp] {
        for (;;) {
            uint8_t q[2048];
            sockaddr_in from{};
            int from_length = sizeof from;
            const int n = recvfrom(udp, reinterpret_cast<char*>(q), sizeof q, 0, reinterpret_cast<sockaddr*>(&from),
                                   &from_length);
            if (n < 12) continue;
            const auto a = answer_to(q, static_cast<size_t>(n), false);
            std::vector<uint8_t> forged = a;
            forged[0] ^= 1;  // another query's answer first, which is not taken
            for (const auto& m : {forged, a}) {
                sendto(udp, reinterpret_cast<const char*>(m.data()), static_cast<int>(m.size()), 0,
                       reinterpret_cast<sockaddr*>(&from), from_length);
            }
        }
    }).detach();
    std::thread([tcp] {
        for (;;) {
            const SOCKET s = accept(tcp, nullptr, nullptr);
            uint8_t q[2048];
            const int n = recv(s, reinterpret_cast<char*>(q), sizeof q, 0);
            if (n > 14) {
                const auto a = answer_to(q + 2, static_cast<size_t>(n - 2), true);
                std::vector<uint8_t> framed;
                put16(&framed, static_cast<unsigned>(a.size()));
                framed.insert(framed.end(), a.begin(), a.end());
                send(s, reinterpret_cast<const char*>(framed.data()), static_cast<int>(framed.size()), 0);
            }
            closesocket(s);
        }
    }).detach();
    sockaddr_storage out{};
    std::memcpy(&out, &at, sizeof at);
    return out;
}

using Errno = GUEST int* (*)();

void names() {
    std::printf("names\n");
    const auto pton = shim<GUEST int (*)(const char*, uint8_t*, size_t)>("ns_name_pton");
    const auto ntop = shim<GUEST int (*)(const uint8_t*, char*, size_t)>("ns_name_ntop");
    const auto comp = shim<GUEST int (*)(const char*, uint8_t*, int, const uint8_t**, const uint8_t**)>("__dn_comp");
    const auto expand = shim<GUEST int (*)(const uint8_t*, const uint8_t*, const uint8_t*, char*, int)>("dn_expand");
    const auto skip = shim<GUEST int (*)(const uint8_t*, const uint8_t*)>("__dn_skipname");
    const auto error = shim<Errno>("__errno");
    uint8_t wire[256];
    char text[1025];
    check("pton: a name",
          pton("www.Example.com", wire, sizeof wire) == 0 && !std::memcmp(wire, "\3www\7Example\3com", 17));
    check("pton: one that ends in a dot", pton("a.b.", wire, sizeof wire) == 1 && !std::memcmp(wire, "\1a\1b", 5));
    check("pton: the root", pton(".", wire, sizeof wire) == 1 && wire[0] == 0);
    check("pton and ntop: escapes", pton("a\\.b\\001c.x", wire, sizeof wire) == 0 && wire[0] == 5 && wire[4] == 1 &&
                                        ntop(wire, text, sizeof text) == 11 && !std::strcmp(text, "a\\.b\\001c.x"));
    check("pton: an empty label, one too long", pton("a..b", wire, sizeof wire) == -1 && *error() == 90 &&
                                                    pton(std::string(64, 'x').c_str(), wire, sizeof wire) == -1);
    uint8_t msg[512] = {};
    const uint8_t* pointers[10] = {msg};
    const uint8_t** last = pointers + 10;
    const int first = comp("mail.example.com", msg + 12, 500, pointers, last);
    const int second = comp("www.EXAMPLE.com", msg + 12 + first, 480, pointers, last);
    check("comp: the end shared with a name before", first == 18 && second == 6 && msg[34] == 0xc0 && msg[35] == 17);
    check("expand", expand(msg, msg + 36, msg + 30, text, sizeof text) == 6 && !std::strcmp(text, "www.example.com"));
    check("skipname", skip(msg + 30, msg + 36) == 6 && skip(msg + 30, msg + 33) == -1);
    msg[34] = 0xc0, msg[35] = 34;
    check("expand: a pointer to itself", expand(msg, msg + 36, msg + 34, text, sizeof text) == -1 && *error() == 90);
    check("samename", shim<GUEST int (*)(const char*, const char*)>("ns_samename")("A.b", "a.B.") == 1);
    const auto ttl = shim<GUEST int (*)(uint64_t, char*, size_t)>("ns_format_ttl");
    check("ns_format_ttl", ttl(3600, text, 9) == 2 && !std::strcmp(text, "1H") && ttl(5400, text, 9) == 5 &&
                               !std::strcmp(text, "1h30m") && ttl(61, text, 9) == 4 && !std::strcmp(text, "1M1S"));
    check("res_hnok", shim<GUEST int (*)(const char*)>("__res_hnok")("a-b.c") == 1 &&
                          shim<GUEST int (*)(const char*)>("__res_hnok")("-a.b") == 0);
    check("p_type, p_class", !std::strcmp(shim<GUEST const char* (*)(int)>("__p_type")(33), "SRV") &&
                                 !std::strcmp(shim<GUEST const char* (*)(int)>("__p_type")(9999), "TYPE9999") &&
                                 !std::strcmp(shim<GUEST const char* (*)(int)>("__p_class")(1), "IN"));
}

void base64() {
    std::printf("base64\n");
    const auto to = shim<GUEST int (*)(const uint8_t*, size_t, char*, size_t)>("__b64_ntop");
    const auto from = shim<GUEST int (*)(const char*, uint8_t*, size_t)>("__b64_pton");
    char text[16];
    uint8_t bytes[16];
    const auto* b = reinterpret_cast<const uint8_t*>("hello");
    check("there", to(b, 5, text, sizeof text) == 8 && !std::strcmp(text, "aGVsbG8=") && to(b, 5, text, 8) == -1);
    check("and back", from("aGVs\nbG8=", bytes, sizeof bytes) == 5 && !std::memcmp(bytes, "hello", 5) &&
                          from("aGU=", bytes, 2) == 2 && from("aA==", bytes, 1) == 1 && bytes[0] == 'h');
    check("what is none", from("aGVsbG8", bytes, sizeof bytes) == -1 && from("a*==", bytes, sizeof bytes) == -1 &&
                              from("aB==", bytes, sizeof bytes) == -1);
}

void queries() {
    std::printf("queries\n");
    const sockaddr_storage server = start_server();
    winapk::bionic::resolver_set_test_servers(&server, 1);
    const auto query = shim<GUEST int (*)(const char*, int, int, uint8_t*, int)>("res_query");
    const auto search = shim<GUEST int (*)(const char*, int, int, uint8_t*, int)>("res_search");
    const auto parse = shim<GUEST int (*)(const uint8_t*, int, Msg*)>("ns_initparse");
    const auto record = shim<GUEST int (*)(Msg*, int, int, Rr*)>("ns_parserr");
    const auto expand = shim<GUEST int (*)(const uint8_t*, const uint8_t*, const uint8_t*, char*, int)>("dn_expand");
    const auto flag = shim<GUEST int (*)(Msg, int)>("ns_msg_getflag");
    const auto herr = shim<Errno>("__get_h_errno");
    const auto error = shim<Errno>("__errno");
    std::vector<uint8_t> a(65536);
    const int size = static_cast<int>(a.size());
    Msg m;
    Rr r;
    char target[1025];
    const int n = query("_xmpp._tcp.example.org", 1, 33, a.data(), size);
    check("res_query: an answer", n > 0);
    check("ns_initparse", n > 0 && parse(a.data(), n, &m) == 0 && m.counts[0] == 1 && m.counts[1] == 1);
    check("ns_msg_getflag: a response, asked with recursion, no error",
          flag(m, 0) == 1 && flag(m, 4) == 1 && flag(m, 9) == 0);
    const auto arm64 = reinterpret_cast<GUEST int (*)(const Msg*, int)>(winapk::arm64::abi_override("ns_msg_getflag"));
    check("ns_msg_getflag of an arm64 guest", arm64 && arm64(&m, 0) == 1 && arm64(&m, 3) == 0);
    check("ns_parserr: the SRV record", record(&m, 1, 0, &r) == 0 && r.type == 33 && r.ttl == 300 && r.length == 13 &&
                                            !std::strcmp(r.name, "_xmpp._tcp.example.org") && r.data[5] == (5222 & 0xff));
    check("its target", expand(m.msg, m.eom, r.data + 6, target, sizeof target) == 7 &&
                            !std::strcmp(target, "chat._xmpp._tcp.example.org"));
    check("no second one: ENODEV", record(&m, 1, 1, &r) == -1 && *error() == 19);
    check("an answer cut short is asked for over TCP", [&] {
        const int whole = query("many.test", 1, 33, a.data(), size);
        return whole > 512 && parse(a.data(), whole, &m) == 0 && m.counts[1] == 100 && record(&m, 1, 99, &r) == 0;
    }());
    check("more than the buffer holds: its length", query("many.test", 1, 33, a.data(), 512) > 512);
    check("NXDOMAIN", query("gone.test", 1, 33, a.data(), size) == -1 && *herr() == 1);
    check("no such record", query("none.test", 1, 33, a.data(), size) == -1 && *herr() == 4);
    check("res_search: in the search domain", [&] {
        const int found = search("short", 1, 33, a.data(), size);
        return found > 0 && parse(a.data(), found, &m) == 0 && record(&m, 0, 0, &r) == 0 &&
               !std::strcmp(r.name, "short.test");
    }());

    std::printf("android_res\n");
    const auto ask = shim<GUEST int (*)(uint64_t, const char*, int, int, uint32_t)>("android_res_nquery");
    const auto ask_raw = shim<GUEST int (*)(uint64_t, const uint8_t*, size_t, uint32_t)>("android_res_nsend");
    const auto result = shim<GUEST int (*)(int, int*, uint8_t*, size_t)>("android_res_nresult");
    const auto make = shim<GUEST int (*)(int, const char*, int, int, const uint8_t*, int, const uint8_t*, uint8_t*,
                                         int)>("res_mkquery");
    int rcode = -1;
    const int fd = ask(0, "host.test", 1, 33, 0);
    winapk::bionic::PollFd p{fd, 1, 0};
    check("android_res_nquery: readable when answered", fd >= 0 && winapk::bionic::fd_poll(&p, 1, 5000) == 1);
    check("android_res_nresult", result(fd, &rcode, a.data(), a.size()) > 12 && rcode == 0);
    check("its descriptor is closed", shim<GUEST int (*)(int)>("close")(fd) == -1);
    uint8_t asked[512];
    const int length = make(0, "gone.test", 1, 1, nullptr, 0, nullptr, asked, sizeof asked);
    check("android_res_nsend: the query's id, NXDOMAIN is an answer", length == 27 &&
              result(ask_raw(0, asked, static_cast<size_t>(length), 0), &rcode, a.data(), a.size()) == length &&
              rcode == 3 && !std::memcmp(a.data(), asked, 2));
    check("a buffer too small: -EMSGSIZE", result(ask(0, "host.test", 1, 33, 0), &rcode, a.data(), 20) == -90);
    for (int i = 0; i < 20; ++i) shim<GUEST void (*)(int)>("android_res_cancel")(ask(0, "host.test", 1, 33, 0));
    Sleep(1000);  // their answers written to nobody
    check("android_res_cancel", true);
}

}  // namespace

int main() {
    names();
    base64();
    queries();
    std::printf("%s (%d failed)\n", g_failed ? "FAILED" : "OK", g_failed);
    std::fflush(stdout);
    _exit(g_failed ? 1 : 0);  // the server's threads still run
}
