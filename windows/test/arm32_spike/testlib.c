// armeabi-v7a test library for the ARM32 lifter spike.
#include <stddef.h>
size_t strlen(const char*);
#include <arm_neon.h>

int add2(int a, int b) { return a + b; }

int collatz_steps(int n) {               // loop + branches + conditionals
    int s = 0;
    while (n != 1) { n = (n & 1) ? 3 * n + 1 : n / 2; s++; }
    return s;
}

unsigned isqrt_u(unsigned x) {           // loop, unsigned compare, shifts
    unsigned r = 0, bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit) {
        if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return r;
}

int sum_array(const int* p, int n) {     // memory loads
    int s = 0;
    for (int i = 0; i < n; i++) s += p[i];
    return s;
}

long long mul64(int a, int b) { return (long long)a * b; }   // 64-bit result in r0:r1

float fmadd(float a, float b, float c) { return a * b + c; } // softfp float

double dpoly(double x) { return 3.0 * x * x - 2.0 * x + 1.0; } // softfp double

int neon_dot4(const int* a, const int* b) {  // NEON
    int32x4_t va = vld1q_s32(a), vb = vld1q_s32(b);
    int32x4_t m = vmulq_s32(va, vb);
    int32x2_t s = vadd_s32(vget_low_s32(m), vget_high_s32(m));
    return vget_lane_s32(vpadd_s32(s, s), 0);
}

int call_libc(const char* s) { return (int)strlen(s); }      // import through PLT

static int helper(int x) { return x * 7 + 3; }
int calls_helper(int x) { return helper(x) + helper(x + 1); } // intra-library call

int udiv_test(unsigned a, unsigned b) { return (int)(a / b); } // __aeabi_uidiv or UDIV
