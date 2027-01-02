// system_locales.h -- the device's system languages: one ranked list, as a phone's Settings > System >
// Languages keeps it (persist.sys.locales). No Windows call, so that test/system_locales_test.cpp checks it.
//
// On a device everything follows that one list: LocaleList.getDefault() is the list, Locale.getDefault()
// its first entry in every category, ICU's default the same locale. The host makes the list once
// (aosp_gfx.cpp's system_locales: WINAPK_LOCALES, else Windows' display language) and runtime_main.cpp
// gives it to all three, so they cannot read different Windows settings.

#pragma once

#include <algorithm>
#include <string>

namespace winapk::host {

// The ranked list, BCP-47 tags separated by commas: `override` (WINAPK_LOCALES) when it names a
// language, else `windows_name`, a Windows locale name, else en-US. Windows spells an alternate sort
// after an underscore ("es-ES_tradnl"): that is no part of the language's tag. An override may spell its
// tags Java's way ("he_IL").
inline std::string system_locales_from(const std::string& override, const std::string& windows_name) {
    std::string list;
    for (const char c : override) {
        if (c != ' ' && c != '\t') list.push_back(c == '_' ? '-' : c);
    }
    if (list.find_first_not_of(',') != std::string::npos) return list;
    const std::string name = windows_name.substr(0, windows_name.find('_'));
    return name.empty() ? "en-US" : name;
}

// The list's first language: the process's default locale and ICU's.
inline std::string first_system_locale(const std::string& list) {
    size_t start = 0;
    while (start < list.size()) {
        const size_t end = std::min(list.find(',', start), list.size());
        if (end > start) return list.substr(start, end - start);
        start = end + 1;
    }
    return "en-US";
}

// A tag's language, script, region and variant, as Java's user.language, user.script, user.country and
// user.variant take them (variants joined with '_', as Locale.forLanguageTag joins them, so that the
// JVM's default locale equals the tag's: Windows has one such display language, "ca-ES-valencia").
struct LocaleParts {
    std::string language, script, region, variant;
};
inline LocaleParts locale_parts(const std::string& tag) {
    LocaleParts p;
    size_t start = 0;
    for (int part = 0; start <= tag.size(); ++part) {
        const size_t end = std::min(tag.find('-', start), tag.size());
        const std::string sub = tag.substr(start, end - start);
        const bool digit = !sub.empty() && sub[0] >= '0' && sub[0] <= '9';
        if (part == 0) p.language = sub;
        else if (sub.size() == 1) break;  // an extension or private use: nothing of the locale after it
        else if (sub.size() >= 5 || (sub.size() == 4 && digit)) p.variant += (p.variant.empty() ? "" : "_") + sub;
        else if (!p.variant.empty()) {}  // nothing but variants follows a variant
        else if (sub.size() == 4 && p.script.empty() && p.region.empty()) p.script = sub;
        else if ((sub.size() == 2 || sub.size() == 3) && p.region.empty()) p.region = sub;
        start = end + 1;
    }
    return p;
}

}  // namespace winapk::host
