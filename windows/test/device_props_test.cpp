// device_props_test.cpp -- winapk-device-props-test: the device's list of system properties
// (include/winapk/device_props.inc) does not contradict itself. No Windows call, any machine.
//
//   winapk-device-props-test
//
// The list is what native code is told of the device (the shim's property store starts as it) and,
// through the generated com.macapk.loader.DeviceProps, what Java is. On a device every value below is
// made from others by the build system or init, so two of them cannot disagree; here they are written
// down, so this holds them to the same rules: the fingerprint is its eight parts, the ABI list is the
// 64-bit list then the 32-bit one and starts with the ABI, the release forms agree, each partition's
// fingerprint and date are the build's, a user build is secure and not debuggable, and every value fits
// PROP_VALUE_MAX. That the list and android.os.SystemProperties agree is
// test/java/com/macapk/loader/DevicePropsTest.java's.

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

#include "winapk/device_props.h"

namespace {

using winapk::device_prop;

int g_failures = 0;

void check(const std::string& what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

// A listed property's value; an unlisted one fails the test and reads as a value nothing equals.
std::string prop(const char* name) {
    const char* v = device_prop(name);
    if (!v) {
        check(std::string(name) + " is listed", false);
        return "<unset>";
    }
    return v;
}

}  // namespace

int main() {
    std::set<std::string> names;
    bool unique = true, fit = true, named = true;
    for (const winapk::DeviceProp& p : winapk::kDeviceProps) {
        const std::string name = p.name, value = p.value;
        unique = unique && names.insert(name).second;
        fit = fit && value.size() < winapk::kDevicePropValueMax;
        named = named && !name.empty() && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_.") ==
                                              std::string::npos;
    }
    check("no property is listed twice", unique);
    check("every value fits PROP_VALUE_MAX", fit);
    check("every name is a property's", named);
    check("an unlisted property is unset", device_prop("ro.kernel.qemu") == nullptr && device_prop("") == nullptr);

    // build/make/core/config.mk, Build.deriveFingerprint and init's ConstructBuildFingerprint.
    const std::string fingerprint = prop("ro.product.brand") + "/" + prop("ro.product.name") + "/" +
                                    prop("ro.product.device") + ":" + prop("ro.build.version.release") + "/" +
                                    prop("ro.build.id") + "/" + prop("ro.build.version.incremental") + ":" +
                                    prop("ro.build.type") + "/" + prop("ro.build.tags");
    check("the fingerprint is its eight parts", prop("ro.build.fingerprint") == fingerprint);
    check("the system partition's fingerprint is the build's", prop("ro.system.build.fingerprint") == fingerprint);
    check("the system partition's date is the build's",
          prop("ro.system.build.date.utc") == prop("ro.build.date.utc"));
    check("the build date is a time in seconds", std::atoll(prop("ro.build.date.utc").c_str()) > 1000000000 &&
                                                     std::atoll(prop("ro.build.date.utc").c_str()) < 10000000000);

    // A release build: the codename is REL, and the release's other forms are the release.
    check("a release build's codename", prop("ro.build.version.codename") == "REL" &&
                                            prop("ro.build.version.all_codenames") == "REL" &&
                                            prop("ro.build.version.preview_sdk") == "0");
    check("the release's forms agree",
          prop("ro.build.version.release_or_codename") == prop("ro.build.version.release") &&
              prop("ro.build.version.release_or_preview_display") == prop("ro.build.version.release"));
    check("sdk_full is the SDK level and a minor version",
          prop("ro.build.version.sdk_full") == prop("ro.build.version.sdk") + ".0");
    check("the SDK level is a number", std::atoi(prop("ro.build.version.sdk").c_str()) >= 34);

    // init: abilist is abilist64 then abilist32, and the first of it is the ABI.
    const std::string abis64 = prop("ro.product.cpu.abilist64"), abis32 = prop("ro.product.cpu.abilist32");
    const std::string abis = abis64 + (abis64.empty() || abis32.empty() ? "" : ",") + abis32;
    check("the ABI list is the 64-bit list, then the 32-bit one", prop("ro.product.cpu.abilist") == abis);
    check("the ABI is the first of the list", abis.substr(0, abis.find(',')) == prop("ro.product.cpu.abi"));

    // The phone process sets it on a device with a radio; empty or unset reads as an emulator.
    check("the baseband is named", !prop("gsm.version.baseband").empty());

    // build/make: a user build has ro.debuggable=0 and ro.secure=1, an eng or userdebug one the reverse
    // of the first.
    check("a user build is not debuggable and is secure",
          prop("ro.build.type") != "user" || (prop("ro.debuggable") == "0" && prop("ro.secure") == "1"));
    check("a release-keys build is a user build",
          prop("ro.build.tags") != "release-keys" || prop("ro.build.type") == "user");

    std::printf(g_failures ? "%d FAILED\n" : "ALL PASSED\n", g_failures);
    return g_failures ? 1 : 0;
}
