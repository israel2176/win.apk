// system_locales_test.cpp -- winapk-system-locales-test: the device's one list of system languages
// (host/system_locales.h). No Windows call: it builds and runs anywhere.
//
// Checks: with no WINAPK_LOCALES the list is Windows' display language, en-US when Windows names none,
// a Windows sort suffix dropped; WINAPK_LOCALES stands over it, Java's underscores and spaces taken, an
// empty one not; the list's first language, which Java's default locale and ICU's both are; a tag's
// language, script, region and variant as the JVM's user.* properties take them.

#include <cstdio>
#include <string>

#include "../host/system_locales.h"

using namespace winapk::host;

namespace {

int g_failures = 0;
void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}
bool parts_are(const char* tag, const char* language, const char* script, const char* region,
               const char* variant = "") {
    const LocaleParts p = locale_parts(tag);
    return p.language == language && p.script == script && p.region == region && p.variant == variant;
}

}  // namespace

int main() {
    std::printf("system locales\n");

    check("no override: Windows' display language", system_locales_from("", "he-IL") == "he-IL");
    check("no override, no Windows name: en-US", system_locales_from("", "") == "en-US");
    check("a Windows sort suffix is no part of the tag", system_locales_from("", "es-ES_tradnl") == "es-ES");
    check("the override stands over Windows' language", system_locales_from("fr-FR,en-US", "he-IL") == "fr-FR,en-US");
    check("an override in Java's spelling", system_locales_from("he_IL, en_US", "en-US") == "he-IL,en-US");
    check("an empty override is none", system_locales_from(" ", "he-IL") == "he-IL" &&
                                           system_locales_from(",", "he-IL") == "he-IL");

    check("the first of a list", first_system_locale("he-IL,en-US") == "he-IL");
    check("the first of a list of one", first_system_locale("en-GB") == "en-GB");
    check("an empty entry is skipped", first_system_locale(",fr-CA") == "fr-CA");
    check("an empty list: en-US", first_system_locale("") == "en-US");
    // One list, one first: what runtime_main.cpp gives Java's default locale and ICU's default.
    check("the default locale is the list's first whichever way the list came",
          first_system_locale(system_locales_from("", "ar-EG")) == "ar-EG" &&
              first_system_locale(system_locales_from("ja-JP,ar-EG", "ar-EG")) == "ja-JP");

    check("language and region", parts_are("he-IL", "he", "", "IL"));
    check("language alone", parts_are("fr", "fr", "", ""));
    check("language, script and region", parts_are("sr-Latn-RS", "sr", "Latn", "RS"));
    check("language and script", parts_are("zh-Hant", "zh", "Hant", ""));
    check("a UN M.49 region", parts_are("es-419", "es", "", "419"));
    check("a variant is neither script nor region", parts_are("ca-ES-valencia", "ca", "", "ES", "valencia") &&
                                                          parts_are("de-1996", "de", "", "", "1996"));
    check("variants joined as Java joins them", parts_are("sl-IT-rozaj-biske", "sl", "", "IT", "rozaj_biske"));
    check("nothing of an extension is a region", parts_are("en-u-nu-latn", "en", "", "") &&
                                                     parts_are("ar-EG-u-nu-latn", "ar", "", "EG"));

    std::printf(g_failures ? "\nFAILED: %d check(s)\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
