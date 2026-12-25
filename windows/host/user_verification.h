// user_verification.h -- what Windows Hello's answers mean to Android's BiometricManager and
// BiometricPrompt, with no Windows call (test/user_verification_test.cpp). The calls themselves are
// native_user_verification.cpp's.
//
// Android's authenticators map onto the PC's as a phone's do onto its own, each checked apart:
//   - DEVICE_CREDENTIAL (the screen lock) is Windows Hello (Windows.Security.Credentials.UI's
//     UserConsentVerifier): there whenever Hello is set up, answered by the Hello PIN or whatever else its
//     dialog offers. Its answer does not say which was used, so it never counts as a biometric.
//   - BIOMETRIC_STRONG and BIOMETRIC_WEAK are a finger checked through Windows Biometric Framework
//     (fingerprint.h) in Win.apk's own prompt, which no PIN can answer. A PC with no fingerprint reader answers
//     BIOMETRIC_ERROR_NO_HARDWARE, as a phone without a sensor does; one whose user has no finger enrolled,
//     BIOMETRIC_ERROR_NONE_ENROLLED.
// Where it differs from a phone: a face camera is no biometric here, because Windows checks a face for a program
// only in Hello's dialog, where the PIN passes too.

#pragma once

#include <cstdint>

namespace winapk::host::user_verification {

// BiometricManager.Authenticators.
constexpr int kStrong = 0x000f, kWeak = 0x00ff, kCredential = 0x8000;
constexpr int kBiometricBits = kWeak;

// BiometricManager / BiometricPrompt codes.
constexpr int kSuccess = 0;
constexpr int kHwUnavailable = 1;
constexpr int kUnableToProcess = 2;
constexpr int kLockout = 7;
constexpr int kUserCanceled = 10;
constexpr int kNoneEnrolled = 11;
constexpr int kNoHardware = 12;
constexpr int kNegativeButton = 13;
constexpr int kUnsupported = -2;

// BiometricPrompt.AUTHENTICATION_RESULT_TYPE_*.
constexpr int kTypeCredential = 1, kTypeBiometric = 2;

// UserConsentVerifierAvailability; kUnknown when Windows could not be asked.
enum class Availability : int {
    kAvailable = 0,
    kDeviceNotPresent = 1,
    kNotConfiguredForUser = 2,
    kDisabledByPolicy = 3,
    kDeviceBusy = 4,
    kUnknown = -1,
};

// UserConsentVerificationResult.
enum class Verification : int {
    kVerified = 0,
    kDeviceNotPresent = 1,
    kNotConfiguredForUser = 2,
    kDisabledByPolicy = 3,
    kDeviceBusy = 4,
    kRetriesExhausted = 5,
    kCanceled = 6,
    kFailed = -1,  // the request itself failed (no Hello, an error HRESULT)
};

// How Win.apk.exe fingerprint (the prompt) ends: its exit code. None is a code a process that crashed or was
// ended leaves, so only a finger that matched reads as one.
enum class Fingerprint : int {
    kVerified = 40,
    kUsePin = 41,       // "Use PIN", where the device credential is allowed
    kNegative = 42,     // the app's negative button
    kCanceled = 43,     // closed
    kLockout = 44,      // too many fingers that did not match
    kUnavailable = 45,  // Windows did not let the reader be used
};

// What the PC has: Hello's state, how many fingerprint readers Windows lists, and whether the user has a finger
// enrolled on one.
struct Host {
    Availability hello = Availability::kUnknown;
    int readers = 0;
    bool enrolled = false;
};

// Whether `mask` names only authenticators Android has.
inline bool valid_mask(int mask) { return mask != 0 && (mask & ~(kBiometricBits | kCredential)) == 0; }

// The authenticators of `mask` this PC can verify: kStrong for the biometrics, kCredential for the
// screen lock; 0 for none.
inline int usable(int mask, const Host& host) {
    int out = 0;
    if ((mask & kBiometricBits) != 0 && host.readers > 0 && host.enrolled &&
        host.hello != Availability::kDisabledByPolicy)
        out |= kStrong;
    if ((mask & kCredential) != 0 && host.hello == Availability::kAvailable) out |= kCredential;
    return out;
}

// BiometricManager.canAuthenticate(mask).
inline int can_authenticate(int mask, const Host& host) {
    if (!valid_mask(mask)) return kUnsupported;
    if (usable(mask, host) != 0) return kSuccess;
    if ((mask & kCredential) == 0 && host.readers == 0) return kNoHardware;
    switch (host.hello) {
        case Availability::kNotConfiguredForUser: return kNoneEnrolled;
        case Availability::kDisabledByPolicy:
        case Availability::kDeviceBusy: return kHwUnavailable;
        case Availability::kAvailable:  // only biometrics asked for, and no finger enrolled
        case Availability::kDeviceNotPresent:
        case Availability::kUnknown: break;
    }
    return host.readers > 0 ? kNoneEnrolled : kNoHardware;
}

// A finished prompt, as BiometricPrompt reports it: error kSuccess with the result type, or the error.
struct Outcome {
    int error = kUnableToProcess;
    int type = 0;
    int granted = 0;  // usable()'s bits a success vouches for: what keys and getLastAuthenticationTime see
};

// Hello's answer to a prompt that allows the device credential: it vouches for that alone.
inline Outcome outcome(Verification result) {
    Outcome o;
    switch (result) {
        case Verification::kVerified: return {kSuccess, kTypeCredential, kCredential};
        case Verification::kDeviceNotPresent: o.error = kNoHardware; return o;
        case Verification::kNotConfiguredForUser: o.error = kNoneEnrolled; return o;
        case Verification::kDisabledByPolicy:
        case Verification::kDeviceBusy: o.error = kHwUnavailable; return o;
        case Verification::kRetriesExhausted: o.error = kLockout; return o;
        case Verification::kCanceled: o.error = kUserCanceled; return o;
        case Verification::kFailed: break;
    }
    return o;
}

// The fingerprint prompt's end. Any code but its own is a prompt that failed: nothing granted.
inline Outcome outcome(Fingerprint result) {
    Outcome o;
    switch (result) {
        case Fingerprint::kVerified: return {kSuccess, kTypeBiometric, kStrong};
        case Fingerprint::kNegative: o.error = kNegativeButton; return o;
        case Fingerprint::kUsePin:  // the credential is asked for next (use_credential)
        case Fingerprint::kCanceled: o.error = kUserCanceled; return o;
        case Fingerprint::kLockout: o.error = kLockout; return o;
        case Fingerprint::kUnavailable: o.error = kHwUnavailable; return o;
    }
    return o;
}

// Whether a fingerprint prompt that ended so goes on to the screen lock, as Android's does: the user chose it,
// or the finger cannot be used. `mask` must allow it.
inline bool use_credential(Fingerprint result, int mask, const Host& host) {
    return (usable(mask, host) & kCredential) != 0 &&
           (result == Fingerprint::kUsePin || result == Fingerprint::kLockout || result == Fingerprint::kUnavailable);
}

// Fingers that did not match, counted over prompts until one does: after the fifth the fingerprint is refused
// for 30 seconds (AOSP's LockoutFrameworkImpl). Times in milliseconds on one monotonic clock.
class Lockout {
public:
    static constexpr int kAttempts = 5;
    static constexpr uint64_t kLockedMs = 30000;

    // The fingers left before a lockout; 0 while locked out.
    int left(uint64_t now) {
        if (failed_ >= kAttempts && now - locked_at_ >= kLockedMs) failed_ = 0;
        return failed_ >= kAttempts ? 0 : kAttempts - failed_;
    }
    void failed(uint64_t now) {
        if (++failed_ >= kAttempts) locked_at_ = now;
    }
    void verified() { failed_ = 0; }

private:
    int failed_ = 0;
    uint64_t locked_at_ = 0;
};

// Whether a key whose use needs `key_mask` (kStrong, kCredential or both) may be used, given when each
// was last verified (milliseconds on one monotonic clock, 0 never) and now.
inline bool within(int key_mask, uint64_t last_biometric, uint64_t last_credential, uint64_t now, int seconds) {
    if (seconds <= 0) return false;
    const uint64_t window = static_cast<uint64_t>(seconds) * 1000;
    auto fresh = [&](uint64_t t) { return t != 0 && now >= t && now - t <= window; };
    return ((key_mask & kStrong) != 0 && fresh(last_biometric)) ||
           ((key_mask & kCredential) != 0 && fresh(last_credential));
}

}  // namespace winapk::host::user_verification
