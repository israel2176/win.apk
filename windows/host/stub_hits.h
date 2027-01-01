// stub_hits.h -- how often this run called what Windows does not implement yet.
//
// A missing native method (host_natives.cpp) and a missing system function a
// guest library imports (guest_libs.cpp) are both bound to a stub that returns
// zero. Each stub's first call is logged where it happens; on top of that every
// call is counted, and when the process exits the log ends with the stubs this
// run reached, the busiest first. A crash far from the stub that caused it, or
// a screen that stays empty, then comes with the list of what the app asked for
// and did not get, in the log the user attaches to a report.
//
// The stubs a run never reaches are known too: a library's imports are bound
// when it is loaded, and Bionic would not have loaded one with an import nobody
// defines ("cannot locate symbol"). guest_libs.cpp logs each such library's
// imports at its load and counts them here; the log ends with the run's total.
// Both lines begin "[win.apk] stub-imports: " and the total is key=value, for
// the sweep to read: "stub-imports: total=" is in the log of every run that
// could load a library and ended by itself, zero included, so a log without
// it is a run that was killed and not a run with nothing missing.
//
// Header only, so that both binders share one list without a new source file.

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace winapk::host {

struct StubHit {
    std::string name;         // "com.macapk.loader.NativeCocoa.init()Z", "AMediaCodec_createDecoderByType"
    const char* kind;         // "native method", "system function"
    std::atomic<uint64_t> calls{0};
};

namespace stub_hits_detail {

inline std::mutex g_lock;
inline std::vector<StubHit*> g_all;  // never freed: a stub may run until the process is gone

constexpr size_t kMaxListed = 40;

inline std::atomic<bool> g_printed{false};
inline bool g_at_exit = false;  // under g_lock

// Imports bound to a stub at load, and the libraries that had any. A library
// unloaded and loaded again counts again: it was bound again.
inline std::atomic<uint64_t> g_import_functions{0}, g_import_variables{0}, g_import_libraries{0};

inline std::atomic<bool> g_imports_counted{false};  // this process loads guest libraries

inline void print_imports() {
    if (!g_imports_counted.load(std::memory_order_relaxed)) return;
    const uint64_t functions = g_import_functions.load(std::memory_order_relaxed);
    const uint64_t variables = g_import_variables.load(std::memory_order_relaxed);
    // The sweep reads this line (test/compat): the prefix and the keys stay as they are.
    std::fprintf(stderr, "[win.apk] stub-imports: total=%llu functions=%llu variables=%llu libraries=%llu\n",
                 static_cast<unsigned long long>(functions + variables), static_cast<unsigned long long>(functions),
                 static_cast<unsigned long long>(variables),
                 static_cast<unsigned long long>(g_import_libraries.load(std::memory_order_relaxed)));
    std::fflush(stderr);
}

inline void print_summary() {
    // Once: from atexit, or from an exit path that skips it (TerminateProcess).
    if (g_printed.exchange(true)) return;
    print_imports();
    std::vector<std::pair<uint64_t, const StubHit*>> hit;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        for (const StubHit* h : g_all) {
            const uint64_t n = h->calls.load(std::memory_order_relaxed);
            if (n) hit.emplace_back(n, h);
        }
    }
    if (hit.empty()) return;
    std::sort(hit.begin(), hit.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::fprintf(stderr, "[win.apk] not implemented on Windows yet, called this run (%zu):\n", hit.size());
    for (size_t i = 0; i < hit.size() && i < kMaxListed; ++i) {
        std::fprintf(stderr, "[win.apk]   %llux %s %s\n", static_cast<unsigned long long>(hit[i].first),
                     hit[i].second->kind, hit[i].second->name.c_str());
    }
    if (hit.size() > kMaxListed) std::fprintf(stderr, "[win.apk]   ... and %zu more\n", hit.size() - kMaxListed);
    std::fflush(stderr);
}

// The summary at the process's end, asked for once. Under g_lock.
inline void summary_at_exit() {
    // HotSpot ends the process through exit(), which runs this; a process
    // killed outright has no summary, only the lines logged as it ran.
    if (!g_at_exit) std::atexit(print_summary);
    g_at_exit = true;
}

}  // namespace stub_hits_detail

// A new stub's record, listed for the summary at exit. Thread safe.
inline StubHit* stub_hit_register(std::string name, const char* kind) {
    auto* h = new StubHit{std::move(name), kind};
    std::lock_guard<std::mutex> hold(stub_hits_detail::g_lock);
    stub_hits_detail::summary_at_exit();
    stub_hits_detail::g_all.push_back(h);
    return h;
}

// Counts one call. True on the first, when the caller logs it.
inline bool stub_hit(StubHit* h) {
    return h->calls.fetch_add(1, std::memory_order_relaxed) == 0;
}

// The process is one that loads guest libraries: its log ends with the total of
// their imports bound to a stub, zero too. Thread safe.
inline void stub_imports_counted() {
    stub_hits_detail::g_imports_counted.store(true, std::memory_order_relaxed);
    std::lock_guard<std::mutex> hold(stub_hits_detail::g_lock);
    stub_hits_detail::summary_at_exit();
}

// Counts one loaded library's imports that were bound to a stub, for the total
// at exit. Thread safe.
inline void stub_imports_bound(size_t functions, size_t variables) {
    stub_hits_detail::g_import_functions.fetch_add(functions, std::memory_order_relaxed);
    stub_hits_detail::g_import_variables.fetch_add(variables, std::memory_order_relaxed);
    stub_hits_detail::g_import_libraries.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace winapk::host
