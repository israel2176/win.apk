// primary_abi.h -- which instruction set an installed app runs as: Android's primary ABI, and whether that
// makes the app a translated one.
//
// On Android the installer picks one ABI per app, the first of Build.SUPPORTED_ABIS it has libraries for
// (PackageAbiHelperImpl.derivePackageAbi), and the app's nativeLibraryDir is lib/<that isa>. An app whose
// primary ABI is not the device's own starts through the native bridge, and its process is then shown an ARM
// CPU: /proc/cpuinfo is the translator's file, bind-mounted over the kernel's
// (art/libnativebridge/native_bridge.cc, PreInitializeNativeBridge and MountCpuinfoForInstructionSet). An app
// with no native code has no primary ABI and gets no bridge.
//
// Win.apk's installer (AppInstall) makes the same choice, x86_64 and then arm64-v8a, so the installed folders
// say which it was, and com.macapk.loader.InstalledSplits.nativeLibDir reads them in this order too. An
// x86_64 app may have a lib/arm64 beside its own folder, with the libraries only its arm64 build has: that
// does not make it a translated app. What the libraries in lib/arm64 are built for does not matter either: a
// protector's x86_64 loader lies there in apps that are arm64 apps all the same (docs/research/packers.md,
// "Virbox Protector").
//
// No Windows call here: test/primary_abi_test.cpp runs on any machine.

#pragma once

#include <filesystem>
#include <system_error>

namespace winapk {

// A folder that is there and holds something; an empty one names no ABI (the shim makes an empty lib/arm64
// for an app that opens /data/app).
inline bool holds_libraries(const std::filesystem::path& dir) {
    std::error_code ec;
    const std::filesystem::directory_iterator it(dir, ec);
    return !ec && it != std::filesystem::directory_iterator();
}

// Whether the app installed with these native libraries (`lib`: the lib folder beside its base.apk) has
// arm64-v8a as its primary ABI, and so runs translated.
inline bool primary_abi_is_arm64(const std::filesystem::path& lib) {
    return !holds_libraries(lib / "x86_64") && holds_libraries(lib / "arm64");
}

}  // namespace winapk
