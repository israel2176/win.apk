// Spike harness: run x86_64 code compiled from the lifter's IR. Guest addresses are 32-bit
// offsets into one arena (the lifter's model: host = guest_base + guest address).
#include "macapk/elf_reader.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#include <cstdint>
using namespace macapk::translator;
static uint8_t* g_base;
extern "C" void* __macapk_get_guest_base() { return g_base; }
extern "C" void __macapk_trace_bl(int, int, int, int, int, int) {}
// The PLT entries (ARM) and lld's long thunks (Thumb): strlen and __aeabi_uidiv, answered by the host
// with the guest's pointer translated: the ILP32 bridge, by hand.
static int h_strlen(int r0, int, int, int, int) { return (int)strlen((char*)g_base + (uint32_t)r0); }
static int h_uidiv(int r0, int r1, int, int, int) { return (int)((uint32_t)r0 / (uint32_t)r1); }
// run.sh names the two call targets (the PLT entries or lld's thunks, in address order: strlen's first).
extern "C" int STRLEN_AT(int a, int b, int c, int d, int e) { return h_strlen(a, b, c, d, e); }
extern "C" int UIDIV_AT(int a, int b, int c, int d, int e) { return h_uidiv(a, b, c, d, e); }
typedef int (*Fn)(int, int, int, int, int);
extern "C" int add2(int,int,int,int,int), collatz_steps(int,int,int,int,int), isqrt_u(int,int,int,int,int),
    sum_array(int,int,int,int,int), call_libc(int,int,int,int,int), udiv_test(int,int,int,int,int),
    mul64(int,int,int,int,int), fmadd(int,int,int,int,int), dpoly(int,int,int,int,int),
    neon_dot4(int,int,int,int,int), calls_helper(int,int,int,int,int);
static int pass, fail;
static void check(const char* n, uint32_t got, uint32_t want) {
    bool ok = got == want; (ok ? pass : fail)++;
    printf("%-14s %s got 0x%08x want 0x%08x\n", n, ok ? "PASS" : "FAIL", got, want);
}
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static uint64_t dbits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
int main(int argc, char** argv) {
    g_base = (uint8_t*)mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    Elf32Image img; std::string err = read_elf32(argv[1], &img);
    if (!err.empty()) { printf("elf: %s\n", err.c_str()); return 1; }
    for (auto& s : img.loadable) memcpy(g_base + s.vaddr, s.bytes.data(), s.bytes.size());
    const uint32_t SP = 0x80000000u, DATA = 0x10000000u;
    int arr[] = {5, -3, 100, 7, 1, 2, 3, 4};
    memcpy(g_base + DATA, arr, sizeof arr);
    strcpy((char*)g_base + DATA + 0x100, "hello, armeabi-v7a");
    int va[4] = {1, 2, 3, 4}, vb[4] = {10, 20, 30, 40};
    memcpy(g_base + DATA + 0x200, va, 16); memcpy(g_base + DATA + 0x210, vb, 16);
    check("add2", add2(40, 2, 0, 0, SP), 42);
    check("collatz_steps", collatz_steps(27, 0, 0, 0, SP), 111);
    check("isqrt_u", isqrt_u(1000000, 0, 0, 0, SP), 1000);
    check("sum_array", sum_array(DATA, 8, 0, 0, SP), 119);
    check("call_libc", call_libc(DATA + 0x100, 0, 0, 0, SP), 18);
    check("udiv_test", udiv_test(1000, 7, 0, 0, SP), 142);
    check("calls_helper", calls_helper(5, 0, 0, 0, SP), (5 * 7 + 3) + (6 * 7 + 3));
    check("neon_dot4", neon_dot4(DATA + 0x200, DATA + 0x210, 0, 0, SP), 300);
    check("fmadd", fmadd(fbits(1.5f), fbits(2.0f), fbits(0.25f), 0, SP), fbits(3.25f));
    long long m = -123456789LL * 1000;
    check("mul64 lo", mul64(-123456789, 1000, 0, 0, SP), (uint32_t)m);
    printf("  (mul64 hi word 0x%08x is returned in r1: the function's contract returns r0 only)\n", (uint32_t)(m >> 32));
    uint64_t x = dbits(1.1);
    uint64_t want = dbits(3.0 * 1.1 * 1.1 - 2.0 * 1.1 + 1.0);
    check("dpoly lo", dpoly((uint32_t)x, (uint32_t)(x >> 32), 0, 0, SP), (uint32_t)want);
    printf("  (dpoly hi word 0x%08x is returned in r1)\n", (uint32_t)(want >> 32));
    printf("%d passed, %d failed\n", pass, fail);
}
