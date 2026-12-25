// bionic_test.cpp -- winapk-bionic-test: the Bionic shim (src/bionic/) from the
// guest's side (test/guest/bionic_guest.c).
//
//   winapk-bionic-test <libwinapk_bionic_guest.so> <scratch dir>
//
// The guest library is loaded through the guest linker with the shim as its
// libc, so every call is a real System V call into the shim with Bionic's
// layouts. An import the shim does not provide fails the load and is listed.
//
//   winapk-bionic-test --names <file>
//
// Prints the names of the file (one a line) that neither the shim nor the
// linker answers: a guest that imports one gets a stub. For bionictests/symbols.py.
//
//   winapk-bionic-test --locks <libwinapk_bionic_guest.so> <file>
//
// The child the test starts itself as, for fcntl's locks between two processes: it goes on at each line
// the test writes to it.
//
// Exit code: the number of failed checks.

#include "winapk/guest_abi.h"
#include "winapk/linker.h"
#include "winapk/mini_bionic.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

#include <windows.h>
#include <wincrypt.h>

namespace {

// "<subject_hash_old> <first base64 line>" of a root in the user's Root store
// that Windows accepts for TLS (in date, no purposes set on it), for the guest
// to find in /system/etc/security/cacerts. Computed with CryptoAPI, apart from
// the shim's own DER reading. Empty if the store has none.
std::string windows_root_for_guest() {
    std::string out;
    HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
    if (!store) return out;
    for (PCCERT_CONTEXT c = nullptr; out.empty() && (c = CertEnumCertificatesInStore(store, c));) {
        DWORD size = 0;
        if (CertVerifyTimeValidity(nullptr, c->pCertInfo) != 0 ||
            CertGetEnhancedKeyUsage(c, CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG, nullptr, &size)) {
            continue;
        }
        BYTE md5[16];
        DWORD n = sizeof md5;
        if (!CryptHashCertificate2(L"MD5", 0, nullptr, c->pCertInfo->Subject.pbData, c->pCertInfo->Subject.cbData,
                                   md5, &n)) {
            continue;
        }
        DWORD len = 0;
        const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
        if (!CryptBinaryToStringA(c->pbCertEncoded, c->cbCertEncoded, flags, nullptr, &len)) continue;
        std::string b64(len, ' ');
        if (!CryptBinaryToStringA(c->pbCertEncoded, c->cbCertEncoded, flags, &b64[0], &len)) continue;
        char hash[16];
        std::snprintf(hash, sizeof hash, "%02x%02x%02x%02x", md5[3], md5[2], md5[1], md5[0]);
        out = std::string(hash) + " " + b64.substr(0, 64);
        CertFreeCertificateContext(c);
    }
    CertCloseStore(store, 0);
    return out;
}

int print_missing(const char* names) {
    winapk::LinkerConfig config;
    config.host = winapk::mini_bionic_resolve;
    winapk::GuestLinker linker(config);
    std::string error;
    void* libdl = linker.open("libdl.so", winapk::GuestLinker::kRtldNow, &error);
    std::ifstream in(names);
    for (std::string name; std::getline(in, name);) {
        if (!name.empty() && name.back() == '\r') name.pop_back();
        if (name.empty() || winapk::mini_bionic_resolve(name.c_str())) continue;
        if (!libdl || !linker.lookup(libdl, name.c_str(), nullptr, &error)) std::printf("%s\n", name.c_str());
    }
    return in.eof() ? 0 : 1;
}

using LocksFn = int(WINAPK_GUEST_ABI*)(const char*, int);

// fcntl's locks between this process and a child of it (bionic_record_locks in the guest).
int locks_between_processes(LocksFn step, const char* lib, const std::string& file) {
    char self[MAX_PATH];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    const std::string command = "\"" + std::string(self) + "\" --locks \"" + lib + "\" \"" + file + "\"";
    int failures = step(file.c_str(), 0);
    std::fflush(stdout);
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr, done_read = nullptr, done_write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0) || !CreatePipe(&done_read, &done_write, &inherit, 0)) return 1;
    SetHandleInformation(write, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(done_read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = read;
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = done_write;  // a byte a finished step; what the child has to say is on stdout
    PROCESS_INFORMATION child{};
    std::string line = command;
    if (!CreateProcessA(nullptr, &line[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &child)) return failures + 1;
    CloseHandle(read);
    CloseHandle(done_write);
    const auto go = [&] {
        DWORD n = 0;
        WriteFile(write, "\n", 1, &n, nullptr);
    };
    const auto finished = [&] {
        char mark = 0;
        for (DWORD n = 0; ReadFile(done_read, &mark, 1, &n, nullptr) && n == 1;) {
            if (mark == '\1') return true;
        }
        return false;
    };
    go();
    if (!finished()) ++failures;
    failures += step(file.c_str(), 1);
    go();         // it waits for the lock now
    Sleep(200);
    failures += step(file.c_str(), 2);
    if (!finished()) ++failures;
    CloseHandle(write);  // and ends
    WaitForSingleObject(child.hProcess, 20000);
    DWORD code = 1;
    GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    CloseHandle(done_read);
    return failures + static_cast<int>(code) + step(file.c_str(), 3);
}
int locks_child(LocksFn step, const char* file) {
    int failures = 0;
    for (int n = 10; std::getchar() == '\n'; ++n) {
        failures += step(file, n);
        std::fflush(stdout);
        std::fputc('\1', stderr);
        std::fflush(stderr);
    }
    return failures;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--names")) return print_missing(argv[2]);
    const bool locks = argc == 4 && !std::strcmp(argv[1], "--locks");
    if (locks) ++argv, --argc;
    if (argc < 3) {
        std::fprintf(stderr, "usage: winapk-bionic-test <libwinapk_bionic_guest.so> <scratch dir>\n");
        return 2;
    }
    winapk::LinkerConfig config;
    config.host = winapk::mini_bionic_resolve;
    winapk::GuestLinker linker(config);
    std::string error;
    void* lib = linker.open(argv[1], winapk::GuestLinker::kRtldNow, &error);
    if (!lib) {
        std::printf("FAIL: cannot load the guest: %s\n", error.c_str());
        return 1;
    }
    using TestFn = int(WINAPK_GUEST_ABI*)(const char*);
    auto record_locks = reinterpret_cast<LocksFn>(linker.lookup(lib, "bionic_record_locks", nullptr, &error));
    if (locks) return record_locks ? locks_child(record_locks, argv[2]) : 1;
    auto test = reinterpret_cast<TestFn>(linker.lookup(lib, "bionic_test", nullptr, &error));
    if (!test || !record_locks) {
        std::printf("FAIL: the guest has no bionic_test\n");
        return 1;
    }
    // Guest "/x" paths resolve under the scratch directory, as under the
    // android root in the runtime.
    winapk::set_android_root(argv[2]);
    const std::string root = windows_root_for_guest();
    if (!root.empty()) winapk::bionic_setenv("WINAPK_TEST_CACERT", root.c_str(), 1);
    int failures = test(argv[2]);
    failures += locks_between_processes(record_locks, argv[1], std::string(argv[2]) + "\\two_processes.lock");
    std::fflush(stdout);
    std::printf("\n%s: %d failure(s)\n", failures ? "FAILED" : "OK", failures);
    return failures;
}
