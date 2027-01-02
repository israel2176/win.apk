// device_props.inc -- the device's system properties: the one list of what `getprop` shows on Win.apk.
//
// Both halves of the platform read it. The shim's property store (src/bionic/misc.cpp, what native code
// gets from __system_property_get) starts as this list; android.os.SystemProperties starts as
// com.macapk.loader.DeviceProps, which tools/gen_device_props.py writes from it. A property is added,
// changed or removed here, then the generator is run:
//
//   python3 windows/tools/gen_device_props.py            writes runtime/java/com/macapk/loader/DeviceProps.java
//   python3 windows/tools/gen_device_props.py --check    fails when that file is not this list's
//
// The values are the device's with no app: Android 14 on an x86_64 device with an ARM translator, as
// android.os.Build has it. SystemProperties puts over them what Build says in the app's process and pushes
// the whole table into the shim's store at the app's start (macapkPushToNative), so the two cannot differ
// in a process with an app; this list is what a process with no framework has (an --exec child), and what
// native code reads before the push. Three things differ by process and are noted at their lines.
// test/java/com/macapk/loader/DevicePropsTest.java checks every line against SystemProperties and Build,
// test/device_props_test.cpp that the list does not contradict itself.
//
// One property a line: WINAPK_DEVICE_PROP("name", "value"), both plain string literals (the generator
// reads the text). Unset is not the same as empty: a property a device has with no value is listed with "".
//
// Not in the list, answered where it is known: persist.sys.timezone (the shim names Windows' zone
// when it is first asked for).

// ---- ro.build.*: the build. The version is PresentedSdk's: API 34, and in the process of an app whose
// minSdkVersion is higher, that level and its release.
WINAPK_DEVICE_PROP("ro.build.id", "PR1")
WINAPK_DEVICE_PROP("ro.build.display.id", "Mac.apk-1")
WINAPK_DEVICE_PROP("ro.build.version.incremental", "1")
WINAPK_DEVICE_PROP("ro.build.version.sdk", "34")
WINAPK_DEVICE_PROP("ro.build.version.sdk_full", "34.0")
WINAPK_DEVICE_PROP("ro.build.version.preview_sdk", "0")
WINAPK_DEVICE_PROP("ro.build.version.codename", "REL")
WINAPK_DEVICE_PROP("ro.build.version.all_codenames", "REL")
WINAPK_DEVICE_PROP("ro.build.version.release", "14")
WINAPK_DEVICE_PROP("ro.build.version.release_or_codename", "14")
WINAPK_DEVICE_PROP("ro.build.version.release_or_preview_display", "14")
WINAPK_DEVICE_PROP("ro.build.version.security_patch", "2026-01-01")
// A device with no base OS has it empty, not unset.
WINAPK_DEVICE_PROP("ro.build.version.base_os", "")
// Seconds (Build.TIME is this in milliseconds): 2026-01-01, the security patch's day.
WINAPK_DEVICE_PROP("ro.build.date.utc", "1767225600")
WINAPK_DEVICE_PROP("ro.build.type", "user")
WINAPK_DEVICE_PROP("ro.build.user", "macapk")
WINAPK_DEVICE_PROP("ro.build.host", "macapk-mac")
WINAPK_DEVICE_PROP("ro.build.tags", "release-keys")
// brand/name/device:release/id/incremental:type/tags, each the property above or below.
WINAPK_DEVICE_PROP("ro.build.fingerprint", "Apple/macapk/macapk:14/PR1/1:user/release-keys")

// ---- the device
WINAPK_DEVICE_PROP("ro.product.brand", "Apple")
WINAPK_DEVICE_PROP("ro.product.device", "macapk")
WINAPK_DEVICE_PROP("ro.product.manufacturer", "Apple")
WINAPK_DEVICE_PROP("ro.product.model", "Mac")
WINAPK_DEVICE_PROP("ro.product.name", "macapk")
WINAPK_DEVICE_PROP("ro.product.board", "macapk")
WINAPK_DEVICE_PROP("ro.bootloader", "unknown")
WINAPK_DEVICE_PROP("ro.hardware", "apple_silicon")
// The GLES driver, which Android's EGL loader loads as libEGL_<value>.so. "emulation" is the emulator's:
// GLES calls carried to the host's GPU (here ANGLE on Direct3D), with no gralloc buffers and no
// EGL_ANDROID_native_fence_sync. Code that decides on the driver reads it so: Chromium
// (gpu_finch_features.cc IsAndroidSurfaceControlEnabled, gl_display.cc) then composites into the
// SurfaceView's EGL window surface, not into AHardwareBuffers it hands to SurfaceFlinger through
// ASurfaceTransaction. Unset, Chrome took the SurfaceControl path and showed nothing.
WINAPK_DEVICE_PROP("ro.hardware.egl", "emulation")

// ---- the ABIs: an x86_64 device that also runs arm64-v8a code, 64-bit only. abilist32 is empty, not
// unset: init sets all three lists. An app whose primary ABI is arm64-v8a (WINAPK_ARM64_DEVICE) has that
// alone in the lists, in both stores (android.os.Build says why).
WINAPK_DEVICE_PROP("ro.product.cpu.abi", "x86_64")
WINAPK_DEVICE_PROP("ro.product.cpu.abilist", "x86_64,arm64-v8a")
WINAPK_DEVICE_PROP("ro.product.cpu.abilist32", "")
WINAPK_DEVICE_PROP("ro.product.cpu.abilist64", "x86_64,arm64-v8a")

// ---- the one partition Build.getFingerprintedPartitions() answers for
WINAPK_DEVICE_PROP("ro.system.build.fingerprint", "Apple/macapk/macapk:14/PR1/1:user/release-keys")
WINAPK_DEVICE_PROP("ro.system.build.date.utc", "1767225600")

// ---- a user build: not debuggable ("0", AOSP reads it with getInt), and adbd without root, which the
// build system sets together for every user variant.
WINAPK_DEVICE_PROP("ro.debuggable", "0")
WINAPK_DEVICE_PROP("ro.secure", "1")
WINAPK_DEVICE_PROP("ro.config.low_ram", "false")

// ---- the radio's baseband, which the phone process sets on every phone: Build.RADIO and
// Build.getRadioVersion() read it. Unset is a device with no telephony, and an app that finds it empty takes
// the device for an emulator (Virbox Protector then stops the app). There is no radio to name, so it is
// Build's "unknown".
WINAPK_DEVICE_PROP("gsm.version.baseband", "unknown")

// The display's density in dpi, which DisplayMetrics' DENSITY_DEVICE reads. In an app's process it is the
// density of the window the app opens in (-Dmacapk.display.density); 320 is a process with no window's.
WINAPK_DEVICE_PROP("ro.sf.lcd_density", "320")
