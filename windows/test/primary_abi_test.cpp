// primary_abi_test.cpp -- winapk-primary-abi-test: which installed apps run as arm64 apps
// (include/winapk/primary_abi.h), over lib folders made in the temporary directory. No Windows call, any
// machine.
//
//   winapk-primary-abi-test

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

#include "winapk/primary_abi.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(const std::string& what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

// A library of the given ELF machine: only its header, which the decision must not go by.
void put_library(const fs::path& file, unsigned char machine) {
    fs::create_directories(file.parent_path());
    unsigned char head[20] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
    head[16] = 3;
    head[18] = machine;
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(head), sizeof head);
}

constexpr unsigned char kX86_64 = 62, kAarch64 = 183;

}  // namespace

int main() {
    const fs::path root =
        fs::temp_directory_path() / ("winapk-primary-abi-test-" + std::to_string(std::random_device{}()));
    fs::create_directories(root);

    check("no lib folder (an app with no native code): not arm64", !winapk::primary_abi_is_arm64(root / "none"));

    fs::create_directories(root / "empty" / "arm64");
    check("an empty lib/arm64, which the shim makes: not arm64", !winapk::primary_abi_is_arm64(root / "empty"));

    put_library(root / "x86" / "x86_64" / "liba.so", kX86_64);
    check("x86_64 libraries alone: not arm64", !winapk::primary_abi_is_arm64(root / "x86"));

    put_library(root / "arm" / "arm64" / "liba.so", kAarch64);
    check("arm64 libraries alone: arm64", winapk::primary_abi_is_arm64(root / "arm"));

    put_library(root / "both" / "x86_64" / "liba.so", kX86_64);
    put_library(root / "both" / "arm64" / "libb.so", kAarch64);
    check("an x86_64 app with the libraries only arm64 has: not arm64", !winapk::primary_abi_is_arm64(root / "both"));

    put_library(root / "both-x86" / "x86_64" / "liba.so", kX86_64);
    put_library(root / "both-x86" / "arm64" / "liba_x86.so", kX86_64);
    check("an x86_64 app with an x86_64 library in lib/arm64: not arm64",
          !winapk::primary_abi_is_arm64(root / "both-x86"));

    put_library(root / "sidecar" / "arm64" / "liba.so", kAarch64);
    put_library(root / "sidecar" / "arm64" / "liba_x86.so", kX86_64);
    check("an arm64 app with a protector's x86_64 library: arm64, as without it",
          winapk::primary_abi_is_arm64(root / "sidecar"));

    fs::create_directories(root / "empty-x86" / "x86_64");
    put_library(root / "empty-x86" / "arm64" / "liba.so", kAarch64);
    check("an empty lib/x86_64 beside arm64 libraries: arm64", winapk::primary_abi_is_arm64(root / "empty-x86"));

    put_library(root / "arm32" / "arm" / "liba.so", 40);
    check("32-bit ARM libraries alone: not arm64", !winapk::primary_abi_is_arm64(root / "arm32"));

    std::error_code ec;
    fs::remove_all(root, ec);
    std::printf(g_failures ? "%d FAILED\n" : "ALL PASSED\n", g_failures);
    return g_failures ? 1 : 0;
}
