// stub_guest.c -- a library with imports no system library has, for
// winapk-stubbed-imports-test (test/stubbed_imports_test.cpp).
//
// Bionic would not load it ("cannot locate symbol"); Win.apk binds each strong
// import to a stand-in and tells whoever loaded it which. The imports differ in
// what the library's tables say of them:
//   winapk_stub_versioned   a function with a symbol version, which names libmediandk.so
//   winapk_stub_variable    a variable (STT_OBJECT), versioned the same way
//   winapk_stub_plain       a function with no version: nothing names its library
//   winapk_stub_weak        weak: null on Android too, so it is no stand-in
//   strlen                  the shim has it
//
// Built by test/build_stub_guest.sh, which also makes the libmediandk.so the
// first two are linked against (a link input only, as an NDK's stub library).

#define EXPORT __attribute__((visibility("default")))

extern int winapk_stub_versioned(void);
extern int winapk_stub_variable;
extern int winapk_stub_plain(void);
extern int winapk_stub_weak(void) __attribute__((weak));
extern unsigned long strlen(const char*);

// Every import used twice: each is still reported once.
EXPORT int stub_guest_sum(const char* s) {
    int n = winapk_stub_versioned() + winapk_stub_plain() + winapk_stub_variable + (int)strlen(s);
    if (winapk_stub_weak) n += winapk_stub_weak();
    return n + winapk_stub_versioned() + winapk_stub_plain() + winapk_stub_variable;
}
