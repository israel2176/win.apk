// execinfo.cpp -- <execinfo.h>: backtrace and the two that name its frames (AOSP 14,
// libc/bionic/execinfo.cpp).
//
// The frames are found as Bionic's unwinder finds them, from the .eh_frame every x86_64 library
// carries, reached through dl_iterate_phdr: a frame's CFA and the registers its function saved, row by
// row, up to the first address no library has a table for (the shim's own code: the thread's start, a
// JNI call, a signal's delivery). Only what a compiler writes for a function is read; a rule given as a
// DWARF expression (a PLT entry's, a signal frame's) ends the walk. Code translated from arm64 has its
// tables in arm64's registers: no frames.

#include "bionic_internal.h"

#include "winapk/linker.h"
#include "winapk/mini_bionic.h"

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace winapk::bionic {
namespace {

// Bionic's (LP64) struct dl_phdr_info and Dl_info, as far as they are read here.
struct PhdrInfo {
    uint64_t addr;
    const char* name;
    const uint8_t* phdr;
    uint16_t phnum;
};
struct DlInfo {
    const char* fname;
    void* fbase;
    const char* sname;
    void* saddr;
};

template <typename T>
T load(const uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

uint64_t uleb(const uint8_t*& p) {
    uint64_t v = 0;
    for (unsigned shift = 0;; shift += 7) {
        const uint8_t b = *p++;
        if (shift < 64) v |= uint64_t{b & 0x7fu} << shift;
        if (!(b & 0x80)) return v;
    }
}
int64_t sleb(const uint8_t*& p) {
    uint64_t v = 0;
    for (unsigned shift = 0;;) {
        const uint8_t b = *p++;
        if (shift < 64) v |= uint64_t{b & 0x7fu} << shift;
        shift += 7;
        if (b & 0x80) continue;
        if (shift < 64 && (b & 0x40)) v |= ~uint64_t{0} << shift;
        return static_cast<int64_t>(v);
    }
}

// A pointer in one of .eh_frame's encodings (DW_EH_PE_*): its size and sign, then what it is from.
bool encoded(const uint8_t*& p, uint8_t encoding, uintptr_t* out) {
    const auto at = reinterpret_cast<uintptr_t>(p);
    uintptr_t v;
    switch (encoding & 0x0f) {
        case 0x00: case 0x04: case 0x0c: v = load<uint64_t>(p); p += 8; break;
        case 0x01: v = uleb(p); break;
        case 0x02: v = load<uint16_t>(p); p += 2; break;
        case 0x03: v = load<uint32_t>(p); p += 4; break;
        case 0x09: v = static_cast<uintptr_t>(sleb(p)); break;
        case 0x0a: v = static_cast<uintptr_t>(int64_t{load<int16_t>(p)}); p += 2; break;
        case 0x0b: v = static_cast<uintptr_t>(int64_t{load<int32_t>(p)}); p += 4; break;
        default: return false;
    }
    if ((encoding & 0x70) == 0x10) v += at;  // pc-relative
    else if (encoding & 0x70) return false;
    *out = v;
    return true;
}

// The FDE that covers `pc`: a binary search of .eh_frame_hdr's sorted table (function start, FDE; both
// signed 32-bit offsets from the header, the one form linkers write).
struct FdeSearch {
    uintptr_t pc;
    const uint8_t* fde;
};
WINAPK_GUEST_ABI int fde_in_library(const PhdrInfo* info, size_t, void* arg) {
    auto* search = static_cast<FdeSearch*>(arg);
    const uint8_t* hdr = nullptr;
    size_t size = 0;
    bool here = false;
    for (unsigned i = 0; i < info->phnum; ++i) {
        const uint8_t* ph = info->phdr + 56 * size_t{i};  // Elf64_Phdr
        const auto type = load<uint32_t>(ph);
        const uintptr_t at = info->addr + load<uint64_t>(ph + 16);
        const uint64_t memsz = load<uint64_t>(ph + 40);
        if (type == 1) here = here || (search->pc >= at && search->pc < at + memsz);  // PT_LOAD
        if (type == 0x6474e550) hdr = reinterpret_cast<const uint8_t*>(at), size = memsz;  // PT_GNU_EH_FRAME
    }
    if (!here) return 0;
    if (!hdr || size < 12 || hdr[0] != 1 || hdr[2] != 0x03 || hdr[3] != 0x3b) return 1;
    const uint32_t count = load<uint32_t>(hdr + 8);
    if (count == 0 || count > (size - 12) / 8) return 1;
    const auto offset = static_cast<int64_t>(search->pc - reinterpret_cast<uintptr_t>(hdr));
    uint32_t lo = 0, hi = count;  // the last start at or before the address
    while (hi - lo > 1) {
        const uint32_t mid = lo + (hi - lo) / 2;
        (load<int32_t>(hdr + 12 + 8 * size_t{mid}) <= offset ? lo : hi) = mid;
    }
    if (load<int32_t>(hdr + 12 + 8 * size_t{lo}) <= offset) {
        search->fde = hdr + load<int32_t>(hdr + 16 + 8 * size_t{lo});
    }
    return 1;
}

constexpr unsigned kRegisters = 17;  // DWARF's for x86_64: rax rdx rcx rbx rsi rdi rbp rsp r8..r15, the return address
constexpr unsigned kRsp = 7, kReturn = 16;
struct Frame {
    uintptr_t reg[kRegisters];
};

enum class Saved : uint8_t { same, at_cfa, is_cfa, in_register, undefined };
struct Rule {
    Saved how = Saved::same;
    int64_t value = 0;
};
struct Row {
    unsigned cfa_register = kRsp;
    int64_t cfa_offset = 8;
    bool cfa_known = true;
    Rule rule[kRegisters];
};

struct Cie {
    uint64_t code_align = 1;
    int64_t data_align = 1;
    uint8_t pointer_encoding = 0;
    bool augmented = false;
};

// Runs call frame instructions up to `target` (an address in the function). False for one not known.
bool run_rows(const uint8_t* p, const uint8_t* end, const Cie& cie, uintptr_t at, uintptr_t target, const Row& initial,
              Row* row) {
    std::vector<Row> remembered;
    auto rule = [&](uint64_t r, Saved how, int64_t value) {
        if (r < kRegisters) row->rule[r] = {how, value};
    };
    while (p < end && at <= target) {
        const uint8_t op = *p++;
        const uint8_t low = op & 0x3f;
        switch (op & 0xc0) {
            case 0x40: at += low * cie.code_align; continue;                                                // advance
            case 0x80: rule(low, Saved::at_cfa, static_cast<int64_t>(uleb(p)) * cie.data_align); continue;  // offset
            case 0xc0: if (low < kRegisters) row->rule[low] = initial.rule[low]; continue;                  // restore
            default: break;
        }
        const auto r_u = [&] { return uleb(p); };  // a register's number, or an unsigned offset
        const auto offset = [&](bool is_signed) {
            return is_signed ? sleb(p) * cie.data_align : static_cast<int64_t>(uleb(p)) * cie.data_align;
        };
        uint64_t r = 0;
        switch (op) {
            case 0x00: break;  // nop
            case 0x01:         // set_loc
                if (!encoded(p, cie.pointer_encoding, &at)) return false;
                break;
            case 0x02: at += *p++ * cie.code_align; break;  // advance_loc1, 2, 4
            case 0x03: at += load<uint16_t>(p) * cie.code_align, p += 2; break;
            case 0x04: at += load<uint32_t>(p) * cie.code_align, p += 4; break;
            case 0x05: r = r_u(), rule(r, Saved::at_cfa, offset(false)); break;  // offset_extended
            case 0x06:                                                          // restore_extended
                if ((r = r_u()) < kRegisters) row->rule[r] = initial.rule[r];
                break;
            case 0x07: rule(r_u(), Saved::undefined, 0); break;
            case 0x08: rule(r_u(), Saved::same, 0); break;
            case 0x09: r = r_u(), rule(r, Saved::in_register, static_cast<int64_t>(r_u())); break;
            case 0x0a: remembered.push_back(*row); break;
            case 0x0b:
                if (remembered.empty()) return false;
                *row = remembered.back();
                remembered.pop_back();
                break;
            case 0x0c:  // def_cfa
            case 0x12:  // def_cfa_sf
                row->cfa_register = static_cast<unsigned>(r_u());
                row->cfa_offset = op == 0x0c ? static_cast<int64_t>(r_u()) : offset(true);
                row->cfa_known = true;
                break;
            case 0x0d: row->cfa_register = static_cast<unsigned>(r_u()); break;
            case 0x0e: row->cfa_offset = static_cast<int64_t>(r_u()); break;
            case 0x13: row->cfa_offset = offset(true); break;
            case 0x0f:  // def_cfa_expression
                r = r_u(), p += r;
                row->cfa_known = false;
                break;
            case 0x10:  // expression, val_expression
            case 0x16: {
                r = r_u();
                const uint64_t n = r_u();
                p += n;
                rule(r, Saved::undefined, 0);
                break;
            }
            case 0x11: r = r_u(), rule(r, Saved::at_cfa, offset(true)); break;   // offset_extended_sf
            case 0x14: r = r_u(), rule(r, Saved::is_cfa, offset(false)); break;  // val_offset
            case 0x15: r = r_u(), rule(r, Saved::is_cfa, offset(true)); break;
            case 0x2e: r_u(); break;  // GNU_args_size
            default: return false;
        }
    }
    return true;
}

// From a frame, whose reg[kReturn] is an address in its caller, to that caller's. False at the end.
bool step(Frame* f) {
    using Iterate = WINAPK_GUEST_ABI int(decltype(&fde_in_library), void*);
    static const auto iterate = reinterpret_cast<Iterate*>(guest_libdl_resolve("dl_iterate_phdr"));
    const uintptr_t pc = f->reg[kReturn] - 1;  // inside the call instruction: the next may be another function's
    FdeSearch search{pc, nullptr};
    iterate(&fde_in_library, &search);
    const uint8_t* fde = search.fde;
    if (!fde) return false;
    const uint32_t length = load<uint32_t>(fde);
    if (length == 0 || length == 0xffffffff) return false;
    const uint8_t* const fde_end = fde + 4 + length;
    const uint8_t* cie_at = fde + 4 - load<uint32_t>(fde + 4);
    const uint8_t* const cie_end = cie_at + 4 + load<uint32_t>(cie_at);

    Cie cie;
    const uint8_t* p = cie_at + 8;
    if (*p != 1 && *p != 3) return false;
    const uint8_t version = *p++;
    const char* augmentation = reinterpret_cast<const char*>(p);
    p += std::strlen(augmentation) + 1;
    cie.code_align = uleb(p);
    cie.data_align = sleb(p);
    const uint64_t return_register = version == 1 ? *p++ : uleb(p);
    if (return_register != kReturn) return false;
    if (*augmentation == 'z') {
        cie.augmented = true;
        const uint64_t n = uleb(p);
        const uint8_t* const instructions = p + n;
        for (const char* a = augmentation + 1; *a; ++a) {
            uintptr_t ignored;
            if (*a == 'R') cie.pointer_encoding = *p++;
            else if (*a == 'L') ++p;
            else if (*a == 'P') { const uint8_t e = *p++; if (!encoded(p, e & 0x7f, &ignored)) return false; }
            else if (*a != 'S' && *a != 'B') return false;
        }
        p = instructions;
    } else if (*augmentation) {
        return false;
    }

    const uint8_t* q = fde + 8;
    uintptr_t start, size;
    if (!encoded(q, cie.pointer_encoding, &start) || !encoded(q, cie.pointer_encoding & 0x0f, &size)) return false;
    if (pc < start || pc >= start + size) return false;
    if (cie.augmented) {
        const uint64_t n = uleb(q);
        q += n;
    }
    Row initial, row;
    if (!run_rows(p, cie_end, cie, 0, UINTPTR_MAX, row, &initial)) return false;
    row = initial;
    if (!run_rows(q, fde_end, cie, start, pc, initial, &row)) return false;
    if (!row.cfa_known || row.cfa_register >= kReturn || row.rule[kReturn].how != Saved::at_cfa) return false;

    const uintptr_t cfa = f->reg[row.cfa_register] + static_cast<uintptr_t>(row.cfa_offset);
    if (cfa <= f->reg[kRsp] || (cfa & 7)) return false;  // the stack only grows towards the caller
    Frame up = *f;
    for (unsigned r = 0; r < kRegisters; ++r) {
        const Rule& rule = row.rule[r];
        const uintptr_t at = cfa + static_cast<uintptr_t>(rule.value);
        if (rule.how == Saved::at_cfa) up.reg[r] = load<uint64_t>(reinterpret_cast<const uint8_t*>(at));
        else if (rule.how == Saved::is_cfa) up.reg[r] = at;
        else if (rule.how == Saved::in_register && rule.value < kReturn) up.reg[r] = f->reg[rule.value];
    }
    up.reg[kRsp] = cfa;
    *f = up;
    return f->reg[kReturn] != 0;
}

// Bionic's text of one frame: "file(name+0x12) [0x7f..]".
std::string frame_text(void* address) {
    static const auto dladdr =
        reinterpret_cast<WINAPK_GUEST_ABI int (*)(const void*, DlInfo*)>(guest_libdl_resolve("dladdr"));
    std::string line;
    char text[64];
    DlInfo info{};
    if (dladdr(address, &info)) {
        if (info.fname) line += info.fname;
        if (info.sname) {
            std::snprintf(text, sizeof text, "+0x%llx) ",
                          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address) -
                                                          reinterpret_cast<uintptr_t>(info.saddr)));
            line += std::string("(") + info.sname + text;
        } else {
            std::snprintf(text, sizeof text, "(+0x%llx) ",
                          static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(info.saddr)));
            line += text;
        }
    }
    std::snprintf(text, sizeof text, "[0x%llx]", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(address)));
    return line + text;
}

// `f`: the caller of backtrace, as it was at the call. Each address is one back from where the call
// returns, "to estimate where the instruction lives".
extern "C" __attribute__((sysv_abi, used)) int winapk_backtrace(void** buffer, int size, Frame* f) {
    int n = 0;
    while (n < size) {
        buffer[n++] = reinterpret_cast<void*>(f->reg[kReturn] - 1);
        if (!step(f)) break;
    }
    return n;
}
// The registers a function keeps for its caller, in DWARF's order, and the stack as it is once this
// returns.
static_assert(sizeof(Frame) == 136);
extern "C" __attribute__((naked, sysv_abi)) int winapk_g_backtrace(void**, int) {
    __asm__ volatile(
        "subq $136, %rsp\n"
        "movq %rbx, 24(%rsp)\n"
        "movq %rbp, 48(%rsp)\n"
        "leaq 144(%rsp), %rax\n"
        "movq %rax, 56(%rsp)\n"
        "movq %r12, 96(%rsp)\n"
        "movq %r13, 104(%rsp)\n"
        "movq %r14, 112(%rsp)\n"
        "movq %r15, 120(%rsp)\n"
        "movq 136(%rsp), %rax\n"
        "movq %rax, 128(%rsp)\n"
        "movq %rsp, %rdx\n"
        "call winapk_backtrace\n"
        "addq $136, %rsp\n"
        "ret\n");
}

// One allocation, the pointers and then their text: the caller frees only it.
WINAPK_GUEST_ABI char** g_backtrace_symbols(void* const* buffer, int size) {
    if (size <= 0) return nullptr;
    const size_t pointers = static_cast<size_t>(size) * sizeof(char*);
    std::string text;
    std::vector<size_t> at;
    for (int i = 0; i < size; ++i) {
        at.push_back(pointers + text.size());
        text += frame_text(buffer[i]);
        text += '\0';
    }
    using Malloc = WINAPK_GUEST_ABI void*(size_t);
    static const auto guest_malloc = reinterpret_cast<Malloc*>(mini_bionic_resolve("malloc"));
    char* out = static_cast<char*>(guest_malloc(pointers + text.size()));
    if (!out) return nullptr;
    std::memcpy(out + pointers, text.data(), text.size());
    for (int i = 0; i < size; ++i) reinterpret_cast<char**>(out)[i] = out + at[static_cast<size_t>(i)];
    return reinterpret_cast<char**>(out);
}
WINAPK_GUEST_ABI void g_backtrace_symbols_fd(void* const* buffer, int size, int fd) {
    static const auto guest_write =
        reinterpret_cast<WINAPK_GUEST_ABI int64_t (*)(int, const void*, size_t)>(mini_bionic_resolve("write"));
    if (size <= 0 || fd < 0) return;
    for (int i = 0; i < size; ++i) {
        const std::string line = frame_text(buffer[i]) + "\n";
        guest_write(fd, line.data(), line.size());
    }
}

const ShimSymbol kSymbols[] = {
    WINAPK_SHIM("backtrace", winapk_g_backtrace),
    WINAPK_SHIM("backtrace_symbols", g_backtrace_symbols),
    WINAPK_SHIM("backtrace_symbols_fd", g_backtrace_symbols_fd),
};

}  // namespace

ShimTable execinfo_symbols() { return {kSymbols, sizeof kSymbols / sizeof kSymbols[0]}; }

}  // namespace winapk::bionic
