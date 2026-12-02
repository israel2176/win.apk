// Spike driver: lift every exported STT_FUNC of an armeabi-v7a .so to one LLVM IR module.
#include "macapk/arm32_lifter.h"
#include "macapk/elf_reader.h"
#include <cstdio>
#include <set>
using namespace macapk::translator;
int main(int argc, char** argv) {
    if (argc < 2) return 2;
    Elf32Image img;
    std::string err = read_elf32(argv[1], &img);
    if (!err.empty()) { fprintf(stderr, "read_elf32: %s\n", err.c_str()); return 1; }
    Arm32Lifter L; L.set_emit_ir(true); L.set_strict(argc > 2);
    std::string body; int ok = 0, bad = 0;
    for (auto& s : img.symbols) {
        if (s.type != 2 /*STT_FUNC*/ || s.bind != 1 /*GLOBAL*/) continue;
        LiftedFunction f = L.lift_function(img, s);
        fprintf(stderr, "%-16s %s %s %s\n", s.name.c_str(), s.is_thumb ? "T32" : "A32",
                f.success ? "ok" : "FAIL", f.error.c_str());
        if (f.success) { ok++; body += f.ir_body + "\n"; } else bad++;
    }
    for (auto& i : img.imports) fprintf(stderr, "import %s plt=0x%x\n", i.name.c_str(), i.plt_addr);
    std::set<uint32_t> ext(L.external_targets().begin(), L.external_targets().end());
    printf("%s", body.c_str());
    printf("; external targets:");
    for (auto t : ext) printf(" 0x%x", t);
    printf("\n");
    fprintf(stderr, "lifted %d, failed %d\n", ok, bad);
}
