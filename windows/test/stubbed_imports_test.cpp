// stubbed_imports_test.cpp -- winapk-stubbed-imports-test: what the guest linker
// tells whoever loads a library Bionic would have refused.
//
//   winapk-stubbed-imports-test <dir with libwinapk_stub_*.so>
//
// test/guest/stub_guest.c imports two functions and a variable nobody defines.
// The runtime binds them to stand-ins (LoadOptions::unresolved and
// unresolved_object) and logs the library's line from
// LinkerConfig::stubbed_imports (host/guest_libs.cpp). Checked here: each strong
// import is named once, with its kind and the library its symbol version
// names; a weak import and one the shim has are not; a library with nothing
// missing is not reported; nothing is reported for a load that failed.
//
// Exit code: the number of failed checks.

#include "winapk/abi_thunk.h"
#include "winapk/elf_loader.h"
#include "winapk/linker.h"
#include "winapk/mini_bionic.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {

int g_failures = 0;

void check(const char* what, bool ok, const std::string& detail = "") {
    std::printf("  [%s] %s%s%s\n", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok) ++g_failures;
}

// The runtime's two stand-ins, without its log lines.
void quiet_missing(void*, const void*) {}
void* missing_stub(const char*) {
    static void* stub = winapk::make_tagged_zero_stub(reinterpret_cast<void*>(&quiet_missing), nullptr);
    return stub;
}
void* missing_object(const char*) { return std::calloc(1, 4096); }

std::vector<std::pair<std::string, std::vector<winapk::StubbedImport>>> g_reports;

const winapk::StubbedImport* find(const std::vector<winapk::StubbedImport>& imports, const char* name) {
    for (const winapk::StubbedImport& i : imports) {
        if (i.name == name) return &i;
    }
    return nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: winapk-stubbed-imports-test <dir with libwinapk_stub_*.so>\n");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("Win.apk imports bound to a stand-in\n");

    winapk::LinkerConfig config;
    config.search_paths.push_back(std::filesystem::u8path(argv[1]));
    config.host = winapk::mini_bionic_resolve;
    config.load.unresolved = missing_stub;
    config.load.unresolved_object = missing_object;
    config.stubbed_imports = [](const std::string& library, const std::vector<winapk::StubbedImport>& imports) {
        g_reports.emplace_back(library, imports);
    };
    winapk::GuestLinker linker(config);

    std::string error;
    void* none = linker.open("libwinapk_stub_none.so", winapk::GuestLinker::kRtldNow, &error);
    check("a library with nothing missing loads", none != nullptr, error);
    check("and is not reported", g_reports.empty(), std::to_string(g_reports.size()) + " report(s)");

    void* lib = linker.open("libwinapk_stub_guest.so", winapk::GuestLinker::kRtldNow, &error);
    check("a library with imports nobody defines loads", lib != nullptr, error);
    check("and is reported once", g_reports.size() == 1, std::to_string(g_reports.size()) + " report(s)");
    if (g_reports.size() != 1) return g_failures ? g_failures : 1;
    check("by its file name", g_reports[0].first == "libwinapk_stub_guest.so", g_reports[0].first);
    const std::vector<winapk::StubbedImport>& imports = g_reports[0].second;
    std::string names;
    for (const winapk::StubbedImport& i : imports) {
        names += (names.empty() ? "" : ", ") + i.name + (i.object ? " (variable)" : "") +
                 (i.from.empty() ? "" : " from " + i.from);
    }
    check("three imports, each once", imports.size() == 3, names);
    const winapk::StubbedImport* versioned = find(imports, "winapk_stub_versioned");
    check("a function with a symbol version names its library",
          versioned && !versioned->object && versioned->from == "libmediandk.so");
    const winapk::StubbedImport* variable = find(imports, "winapk_stub_variable");
    check("a variable is marked one, and names its library too",
          variable && variable->object && variable->from == "libmediandk.so");
    const winapk::StubbedImport* plain = find(imports, "winapk_stub_plain");
    check("a function with no version names none", plain && !plain->object && plain->from.empty());
    check("a weak import is not a stand-in", !find(imports, "winapk_stub_weak"));
    check("a function the shim has is not one", !find(imports, "strlen"));

    check("a second open of a loaded library reports nothing new",
          linker.open("libwinapk_stub_guest.so", winapk::GuestLinker::kRtldNow, &error) == lib &&
              g_reports.size() == 1,
          std::to_string(g_reports.size()) + " report(s)");
    check("a library that is not there reports nothing",
          linker.open("libwinapk_stub_absent.so", winapk::GuestLinker::kRtldNow, &error) == nullptr &&
              g_reports.size() == 1);

    std::printf("%d check(s) failed\n", g_failures);
    return g_failures;
}
