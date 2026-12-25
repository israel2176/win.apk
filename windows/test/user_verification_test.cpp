// user_verification_test.cpp -- winapk-user-verification-test: what the fingerprint prompt's and Windows Hello's
// answers mean to Android's BiometricManager and BiometricPrompt (host/user_verification.h), which makes no Windows call.
//
//   winapk-user-verification-test
//
// canAuthenticate for each authenticator with and without Hello, a reader and a finger enrolled; each answer to a
// prompt, and that the PIN never counts as a biometric; the lockout; a key's validity window.

#include <cstdio>
#include <initializer_list>

#include "user_verification.h"

namespace {

using namespace winapk::host::user_verification;

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

const Host kPinOnly{Availability::kAvailable, 0, false};
const Host kFingerprint{Availability::kAvailable, 1, true};
const Host kNoFinger{Availability::kAvailable, 1, false};
const Host kFingerNoPin{Availability::kUnknown, 1, true};
const Host kNoHello{Availability::kNotConfiguredForUser, 1, false};
const Host kNoDevice{Availability::kDeviceNotPresent, 0, false};
const Host kPolicy{Availability::kDisabledByPolicy, 1, true};

}  // namespace

int main() {
    std::printf("canAuthenticate\n");
    check("a fingerprint reader: BIOMETRIC_WEAK", can_authenticate(kWeak, kFingerprint) == kSuccess);
    check("a fingerprint reader: BIOMETRIC_STRONG", can_authenticate(kStrong, kFingerprint) == kSuccess);
    check("a fingerprint reader: DEVICE_CREDENTIAL", can_authenticate(kCredential, kFingerprint) == kSuccess);
    check("the PIN alone: no biometric hardware", can_authenticate(kWeak, kPinOnly) == kNoHardware);
    check("the PIN alone: DEVICE_CREDENTIAL", can_authenticate(kCredential, kPinOnly) == kSuccess);
    check("the PIN alone: BIOMETRIC_WEAK | DEVICE_CREDENTIAL",
          can_authenticate(kWeak | kCredential, kPinOnly) == kSuccess);
    check("a reader with no finger enrolled: none enrolled", can_authenticate(kStrong, kNoFinger) == kNoneEnrolled);
    check("a reader with no finger enrolled, the PIN allowed",
          can_authenticate(kStrong | kCredential, kNoFinger) == kSuccess && usable(kStrong | kCredential, kNoFinger) ==
                                                                                kCredential);
    check("a finger, Hello not asked: the biometric", usable(kWeak | kCredential, kFingerNoPin) == kStrong);
    check("Hello not set up: none enrolled", can_authenticate(kWeak, kNoHello) == kNoneEnrolled);
    check("Hello not set up: no credential either", can_authenticate(kCredential, kNoHello) == kNoneEnrolled);
    check("no Hello device: no hardware", can_authenticate(kCredential, kNoDevice) == kNoHardware);
    check("Hello off by policy: unavailable", can_authenticate(kWeak, kPolicy) == kHwUnavailable);
    check("Windows not asked: no hardware", can_authenticate(kWeak, Host{}) == kNoHardware);
    check("no authenticator: unsupported", can_authenticate(0, kFingerprint) == kUnsupported);
    check("an unknown bit: unsupported", can_authenticate(0x10000, kFingerprint) == kUnsupported);

    std::printf("the fingerprint prompt's end\n");
    Outcome o = outcome(Fingerprint::kVerified);
    check("a finger that matched: biometric, granting the biometric only",
          o.error == kSuccess && o.type == kTypeBiometric && o.granted == kStrong);
    check("the negative button", outcome(Fingerprint::kNegative).error == kNegativeButton);
    check("closed: user canceled", outcome(Fingerprint::kCanceled).error == kUserCanceled);
    check("too many attempts: lockout", outcome(Fingerprint::kLockout).error == kLockout);
    check("the reader not usable: unavailable", outcome(Fingerprint::kUnavailable).error == kHwUnavailable);
    for (int code : {0, 1, 3, -1, 0x40010004, static_cast<int>(0xC0000005)}) {
        o = outcome(static_cast<Fingerprint>(code));
        check("an exit code that is not the prompt's: nothing granted", o.error != kSuccess && o.granted == 0);
    }

    std::printf("on to the screen lock\n");
    check("Use PIN, credential allowed", use_credential(Fingerprint::kUsePin, kStrong | kCredential, kFingerprint));
    check("Use PIN, biometrics only: never", !use_credential(Fingerprint::kUsePin, kStrong, kFingerprint));
    check("lockout, credential allowed", use_credential(Fingerprint::kLockout, kWeak | kCredential, kFingerprint));
    check("lockout, biometrics only: never", !use_credential(Fingerprint::kLockout, kWeak, kFingerprint));
    check("closed: no", !use_credential(Fingerprint::kCanceled, kWeak | kCredential, kFingerprint));
    check("matched: no", !use_credential(Fingerprint::kVerified, kWeak | kCredential, kFingerprint));

    std::printf("Windows Hello's end\n");
    o = outcome(Verification::kVerified);
    check("verified: the credential, never a biometric",
          o.error == kSuccess && o.type == kTypeCredential && o.granted == kCredential);
    check("Cancel: user canceled", outcome(Verification::kCanceled).error == kUserCanceled);
    check("retries exhausted: lockout", outcome(Verification::kRetriesExhausted).error == kLockout);
    check("device busy: unavailable", outcome(Verification::kDeviceBusy).error == kHwUnavailable);
    o = outcome(Verification::kFailed);
    check("a failed request: unable to process, nothing granted", o.error == kUnableToProcess && o.granted == 0);

    std::printf("the lockout\n");
    Lockout l;
    for (int i = 0; i < 4; ++i) l.failed(1000);
    check("four fingers: one left", l.left(1000) == 1);
    l.verified();
    check("a match counts from the start again", l.left(1000) == 5);
    for (int i = 0; i < 5; ++i) l.failed(2000);
    check("five fingers: locked out", l.left(2000) == 0 && l.left(31999) == 0);
    check("30 seconds later: five again", l.left(32000) == 5);

    std::printf("a key's validity window\n");
    check("biometric 5 s ago, 10 s key", within(kStrong, 95000, 0, 100000, 10));
    check("biometric 15 s ago, 10 s key", !within(kStrong, 85000, 0, 100000, 10));
    check("credential only, biometric key", !within(kStrong, 0, 99000, 100000, 10));
    check("credential, key of either", within(kStrong | kCredential, 0, 99000, 100000, 10));
    check("never verified", !within(kStrong | kCredential, 0, 0, 100000, 10));
    check("a per-use key has no window", !within(kStrong, 99999, 0, 100000, 0));

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
