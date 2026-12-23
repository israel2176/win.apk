// icu.cpp -- libicuuc.so and libicui18n.so for guest code, on Windows' ICU.
//
// Android ships ICU for its own Java and keeps the two libraries visible to
// apps. .NET for Android has no ICU of its own: libSystem.Globalization.Native
// dlopens both, tries each name with and without ICU's version suffix
// ("u_strlen", "u_strlen_72") and ends the process when it finds none ("Unable
// to load required ICU Globalization data", every .NET and Godot C# app, #413).
//
// Windows has the same C API in icu.dll (Windows 10 1903 and later), without
// suffixes. This file is the boundary: each function here takes a System V call
// and makes the Microsoft one. The list is what .NET 8 to 10 look up; both
// sides see the same structs, and none of these takes a callback. icu.dll is
// loaded at the first name asked for, so an app that has no use for it pays
// nothing. A function an older icu.dll lacks, or a Windows without the DLL, is
// a name dlsym does not find.

#include "bionic_internal.h"

#include "winapk/guest_abi.h"

#include <cstdint>
#include <string>
#include <unordered_map>

#include <windows.h>

namespace winapk::bionic {

namespace {

// Name and signature, from ICU 72's unicode/*.h: every pointer is a void*, an
// enum an int32_t, UBool an int8_t, UDate a double.
#define WINAPK_ICU_FUNCTIONS(X) \
    X(u_charsToUChars, void(void*, void*, int32_t)) \
    X(u_getVersion, void(void*)) \
    X(u_strcmp, int32_t(void*, void*)) \
    X(u_strcpy, void*(void*, void*)) \
    X(u_strlen, int32_t(void*)) \
    X(u_strncpy, void*(void*, void*, int32_t)) \
    X(u_tolower, int32_t(int32_t)) \
    X(u_toupper, int32_t(int32_t)) \
    X(u_uastrncpy, void*(void*, void*, int32_t)) \
    X(ubrk_close, void(void*)) \
    X(ubrk_openRules, void*(void*, int32_t, void*, int32_t, void*, void*)) \
    X(ucal_add, void(void*, int32_t, int32_t, void*)) \
    X(ucal_close, void(void*)) \
    X(ucal_get, int32_t(void*, int32_t, void*)) \
    X(ucal_getAttribute, int32_t(void*, int32_t)) \
    X(ucal_getKeywordValuesForLocale, void*(void*, void*, int8_t, void*)) \
    X(ucal_getLimit, int32_t(void*, int32_t, int32_t, void*)) \
    X(ucal_getNow, double()) \
    X(ucal_getTimeZoneDisplayName, int32_t(void*, int32_t, void*, void*, int32_t, void*)) \
    X(ucal_getTimeZoneIDForWindowsID, int32_t(void*, int32_t, void*, void*, int32_t, void*)) \
    X(ucal_getWindowsTimeZoneID, int32_t(void*, int32_t, void*, int32_t, void*)) \
    X(ucal_open, void*(void*, int32_t, void*, int32_t, void*)) \
    X(ucal_openTimeZoneIDEnumeration, void*(int32_t, void*, void*, void*)) \
    X(ucal_set, void(void*, int32_t, int32_t)) \
    X(ucal_setMillis, void(void*, double, void*)) \
    X(ucol_clone, void*(void*, void*)) \
    X(ucol_close, void(void*)) \
    X(ucol_closeElements, void(void*)) \
    X(ucol_getOffset, int32_t(void*)) \
    X(ucol_getRules, void*(void*, void*)) \
    X(ucol_getSortKey, int32_t(void*, void*, int32_t, void*, int32_t)) \
    X(ucol_getStrength, int32_t(void*)) \
    X(ucol_getVersion, void(void*, void*)) \
    X(ucol_next, int32_t(void*, void*)) \
    X(ucol_open, void*(void*, void*)) \
    X(ucol_openElements, void*(void*, void*, int32_t, void*)) \
    X(ucol_openRules, void*(void*, int32_t, int32_t, int32_t, void*, void*)) \
    X(ucol_previous, int32_t(void*, void*)) \
    X(ucol_safeClone, void*(void*, void*, void*, void*)) \
    X(ucol_setAttribute, void(void*, int32_t, int32_t, void*)) \
    X(ucol_setMaxVariable, void(void*, int32_t, void*)) \
    X(ucol_strcoll, int32_t(void*, void*, int32_t, void*, int32_t)) \
    X(ucurr_forLocale, int32_t(void*, void*, int32_t, void*)) \
    X(ucurr_getName, void*(void*, void*, int32_t, void*, void*, void*)) \
    X(udat_close, void(void*)) \
    X(udat_countSymbols, int32_t(void*, int32_t)) \
    X(udat_format, int32_t(void*, double, void*, int32_t, void*, void*)) \
    X(udat_getSymbols, int32_t(void*, int32_t, int32_t, void*, int32_t, void*)) \
    X(udat_open, void*(int32_t, int32_t, void*, void*, int32_t, void*, int32_t, void*)) \
    X(udat_setCalendar, void(void*, void*)) \
    X(udat_toPattern, int32_t(void*, int8_t, void*, int32_t, void*)) \
    X(udatpg_close, void(void*)) \
    X(udatpg_getBestPattern, int32_t(void*, void*, int32_t, void*, int32_t, void*)) \
    X(udatpg_open, void*(void*, void*)) \
    X(uenum_close, void(void*)) \
    X(uenum_count, int32_t(void*, void*)) \
    X(uenum_next, void*(void*, void*, void*)) \
    X(uidna_close, void(void*)) \
    X(uidna_nameToASCII, int32_t(void*, void*, int32_t, void*, int32_t, void*, void*)) \
    X(uidna_nameToUnicode, int32_t(void*, void*, int32_t, void*, int32_t, void*, void*)) \
    X(uidna_openUTS46, void*(uint32_t, void*)) \
    X(uldn_close, void(void*)) \
    X(uldn_keyValueDisplayName, int32_t(void*, void*, void*, void*, int32_t, void*)) \
    X(uldn_open, void*(void*, int32_t, void*)) \
    X(uloc_canonicalize, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_countAvailable, int32_t()) \
    X(uloc_getAvailable, void*(int32_t)) \
    X(uloc_getBaseName, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getCharacterOrientation, int32_t(void*, void*)) \
    X(uloc_getCountry, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getDefault, void*()) \
    X(uloc_getDisplayCountry, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayLanguage, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getDisplayName, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getISO3Country, void*(void*)) \
    X(uloc_getISO3Language, void*(void*)) \
    X(uloc_getKeywordValue, int32_t(void*, void*, void*, int32_t, void*)) \
    X(uloc_getLCID, uint32_t(void*)) \
    X(uloc_getLanguage, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getName, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_getParent, int32_t(void*, void*, int32_t, void*)) \
    X(uloc_setKeywordValue, int32_t(void*, void*, void*, int32_t, void*)) \
    X(ulocdata_getCLDRVersion, void(void*, void*)) \
    X(ulocdata_getMeasurementSystem, int32_t(void*, void*)) \
    X(unorm2_getNFCInstance, void*(void*)) \
    X(unorm2_getNFDInstance, void*(void*)) \
    X(unorm2_getNFKCInstance, void*(void*)) \
    X(unorm2_getNFKDInstance, void*(void*)) \
    X(unorm2_isNormalized, int8_t(void*, void*, int32_t, void*)) \
    X(unorm2_normalize, int32_t(void*, void*, int32_t, void*, int32_t, void*)) \
    X(unum_close, void(void*)) \
    X(unum_getAttribute, int32_t(void*, int32_t)) \
    X(unum_getSymbol, int32_t(void*, int32_t, void*, int32_t, void*)) \
    X(unum_open, void*(int32_t, void*, int32_t, void*, void*, void*)) \
    X(unum_toPattern, int32_t(void*, int8_t, void*, int32_t, void*)) \
    X(ures_close, void(void*)) \
    X(ures_getByKey, void*(void*, void*, void*, void*)) \
    X(ures_getSize, int32_t(void*)) \
    X(ures_getStringByIndex, void*(void*, int32_t, void*, void*)) \
    X(ures_open, void*(void*, void*, void*)) \
    X(usearch_close, void(void*)) \
    X(usearch_first, int32_t(void*, void*)) \
    X(usearch_getBreakIterator, void*(void*)) \
    X(usearch_getMatchedLength, int32_t(void*)) \
    X(usearch_last, int32_t(void*, void*)) \
    X(usearch_openFromCollator, void*(void*, int32_t, void*, int32_t, void*, void*, void*)) \
    X(usearch_setPattern, void(void*, void*, int32_t, void*)) \
    X(usearch_setText, void(void*, void*, int32_t, void*))

enum IcuIndex {
#define WINAPK_ICU_INDEX(name, sig) kIcu_##name,
    WINAPK_ICU_FUNCTIONS(WINAPK_ICU_INDEX)
#undef WINAPK_ICU_INDEX
    kIcuCount
};

FARPROC g_icu[kIcuCount];  // icu.dll's

template <int I, class R, class... A>
WINAPK_GUEST_ABI R icu_call(A... a) {
    return reinterpret_cast<R (*)(A...)>(g_icu[I])(a...);
}

template <int I, class R, class... A>
void* icu_entry(R (*)(A...)) {
    return reinterpret_cast<void*>(&icu_call<I, R, A...>);
}

std::unordered_map<std::string, void*> load_icu() {
    std::unordered_map<std::string, void*> m;
    HMODULE icu = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!icu) {
        log_line(5, "icu", "this Windows has no icu.dll (it comes with Windows 10 1903): no ICU for the app");
        return m;
    }
#define WINAPK_ICU_LOAD(name, sig)                                        \
    if ((g_icu[kIcu_##name] = GetProcAddress(icu, #name)) != nullptr) {   \
        using Sig = sig;                                                  \
        m.emplace(#name, icu_entry<kIcu_##name>(static_cast<Sig*>(nullptr))); \
    }
    WINAPK_ICU_FUNCTIONS(WINAPK_ICU_LOAD)
#undef WINAPK_ICU_LOAD
    return m;
}

bool is_icu_name(const std::string& name) {
    static const char* const kNames[] = {
#define WINAPK_ICU_NAME(name, sig) #name,
        WINAPK_ICU_FUNCTIONS(WINAPK_ICU_NAME)
#undef WINAPK_ICU_NAME
    };
    for (const char* n : kNames) {
        if (name == n) return true;
    }
    return false;
}

}  // namespace

void* icu_resolve(const char* name) {
    if (!name || name[0] != 'u') return nullptr;
    std::string plain(name);
    // Android 14's libraries have ICU 72's names, "u_strlen_72".
    static const std::string kSuffix = "_72";
    if (plain.size() > kSuffix.size() && plain.compare(plain.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0) {
        plain.resize(plain.size() - kSuffix.size());
    }
    if (!is_icu_name(plain)) return nullptr;
    static const std::unordered_map<std::string, void*> all = load_icu();
    auto it = all.find(plain);
    return it == all.end() ? nullptr : it->second;
}

}  // namespace winapk::bionic
