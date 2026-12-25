#!/usr/bin/env python3
# gen_icu_ndk.py: src/bionic/icu_ndk.inc, the functions of the NDK's libicu.so, name and signature, as icu.cpp's
# WINAPK_ICU_FUNCTIONS has them: every pointer a void*, an enum an int32_t, UBool an int8_t, UDate a double.
#
#   gen_icu_ndk.py <NDK> > windows/src/bionic/icu_ndk.inc
#
# From the NDK's own headers (unicode/*.h, read by its clang) and the names its libicu.so exports.
import glob
import json
import os
import re
import subprocess
import sys

usr = glob.glob(os.path.join(sys.argv[1], "toolchains/llvm/prebuilt/*/sysroot/usr"))[0]
bin_dir = os.path.join(os.path.dirname(os.path.dirname(usr)), "bin")
lib = os.path.join(usr, "lib/x86_64-linux-android/34/libicu.so")
names = {line.split()[-1].split("@")[0]
         for line in subprocess.check_output([os.path.join(bin_dir, "llvm-nm"), "-D", "--defined-only", lib],
                                             text=True).splitlines()}
headers = sorted(os.path.basename(h) for h in glob.glob(os.path.join(usr, "include/unicode/*.h")))
source = "".join(f"#include <unicode/{h}>\n" for h in headers)
ast = json.loads(subprocess.check_output(
    [os.path.join(bin_dir, "clang"), "--target=x86_64-linux-android34", "-x", "c", "-fsyntax-only", "-Xclang",
     "-ast-dump=json", "-"], input=source, text=True))

# Take or give functions of the app's, which ICU would call with Windows' convention: left out.
CALLBACKS = {"u_enumCharNames", "u_enumCharTypes", "u_unescapeAt", "ubidi_getClassCallback", "ubidi_setClassCallback",
             "utrans_trans", "utrans_transIncremental"}

plain = {"void": "void", "double": "double", "float": "float", "int": "int32_t", "unsigned int": "uint32_t",
         "signed char": "int8_t", "char": "int8_t", "unsigned char": "uint8_t", "short": "int16_t",
         "unsigned short": "uint16_t", "long": "int64_t", "unsigned long": "uint64_t"}


def ctype(node_type):
    t = node_type.get("desugaredQualType", node_type["qualType"])
    t = re.sub(r"\b(const|volatile|restrict)\b ?", "", t).strip()
    if t.endswith("*") or t.endswith("]"):
        return "void*"
    if t.startswith("enum "):
        return "int32_t"
    if re.fullmatch(r"U[A-Z]\w+", t):
        return "int32_t"  # an enum by its typedef
    return plain[t]


found = {}
for node in ast["inner"]:
    if node.get("kind") != "FunctionDecl" or node["name"] not in names - CALLBACKS:
        continue
    result = node["type"]["qualType"].split("(")[0].strip()
    result = re.sub(r"\bconst\b ?", "", result).strip()
    typedefs = {"UBool": "int8_t", "UDate": "double", "UChar32": "int32_t", "UBiDiLevel": "uint8_t", "int32_t": "int32_t",
                "int64_t": "int64_t", "uint32_t": "uint32_t", "uint8_t": "uint8_t", "int8_t": "int8_t"}
    if result.endswith("*"):
        result = "void*"
    elif result in typedefs:
        result = typedefs[result]
    else:
        result = plain.get(result, "int32_t")  # an enum
    args = [ctype(p["type"]) for p in node.get("inner", []) if p["kind"] == "ParmVarDecl"]
    found[node["name"]] = f"{result}({', '.join(args)})"

missing = sorted(names - CALLBACKS - set(found))
if missing:
    sys.exit("no signature: " + " ".join(missing))
print("// Made by tools/gen_icu_ndk.py from the NDK's unicode/*.h: the functions of its libicu.so.")
print("#define WINAPK_ICU_NDK_FUNCTIONS(X) \\")
print(" \\\n".join(f"    X({n}, {s})" for n, s in sorted(found.items())))
