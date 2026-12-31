// data_protection.h -- secrets at rest under Windows' data protection (DPAPI), for the Google
// account's tokens (com.macapk.gms.GmsStore's gms\tokens.dat) and the system broker's accounts
// table (com.macapk.accounts.AccountStore's accounts_ce.dat), which hold the account's master
// token. Java reaches it through com.macapk.loader.DataProtection (native_data_protection.cpp).
//
// CryptProtectData in the current user's scope, as the launcher seals the app-ops signing key
// (appops\signing-key.p256), plus a fixed entropy so a blob is opened only by a caller that
// names it: another program of the same user calling CryptUnprotectData on the file alone gets
// nothing. What this is not: a barrier against code running as the same user that knows the
// entropy (every app's native code runs as the user and could read the constant out of this
// binary). It keeps the token out of plain files, backups and copies of the data folder taken to
// another account or PC; keeping it from the apps is done by which processes read it at all
// (docs/ARCHITECTURE.md, "Google services"): the account's files open in the account's owner
// only (account_owner below), which keeps them from an app's Java code, not from its native code.
//
// Header-only and free of anything but Windows' crypt32, so test/data_protection_test.cpp
// checks it without the runtime.
#pragma once

#include <string>

#include <windows.h>
#include <dpapi.h>

namespace winapk::host::data_protection {

// Part of every blob's key: a blob sealed with other entropy (or none) does not open, and one of
// these does not open without it. Changing it makes every sealed file unreadable (the user signs
// in again), so it carries a version.
inline constexpr char kEntropy[] = "Win.apk protected data v1";

// The Google account's files (tokens.dat, accounts_ce.dat) are sealed with their own entropy, so
// that what opens an app's own sealed files (its saved task, its shortcuts: every app's process
// seals and opens those) does not open the account's: seal_account and unseal_account below.
inline constexpr char kAccountEntropy[] = "Win.apk Google account v1";

inline DATA_BLOB entropy_blob(const char* entropy = kEntropy) {
    return DATA_BLOB{static_cast<DWORD>(std::char_traits<char>::length(entropy)),
                     reinterpret_cast<BYTE*>(const_cast<char*>(entropy))};
}

// `plain` sealed for this user: true with the blob in `*out`, false when DPAPI refuses.
inline bool seal(const std::string& plain, std::string* out, const char* entropy = kEntropy) {
    DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB extra = entropy_blob(entropy);
    DATA_BLOB sealed{};
    if (!CryptProtectData(&in, L"Win.apk protected data", &extra, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                          &sealed))
        return false;
    out->assign(reinterpret_cast<const char*>(sealed.pbData), sealed.cbData);
    LocalFree(sealed.pbData);
    return true;
}

// A blob seal() made, opened: false when it is not one, was changed, or is another user's (or
// another PC's) -- DPAPI checks its own integrity, so a changed byte never opens as other data.
inline bool unseal(const std::string& blob, std::string* out, const char* entropy = kEntropy) {
    DATA_BLOB in{static_cast<DWORD>(blob.size()), reinterpret_cast<BYTE*>(const_cast<char*>(blob.data()))};
    DATA_BLOB extra = entropy_blob(entropy);
    DATA_BLOB plain{};
    if (!CryptUnprotectData(&in, nullptr, &extra, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) return false;
    out->assign(reinterpret_cast<const char*>(plain.pbData), plain.cbData);
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return true;
}

// Whether this process holds the Google account: the launcher's `--gms` verbs (the token service
// among them) and the system broker, as Play services and system_server do on a device. The
// program's main says so once from how it was started, before any Java runs (runtime_main.cpp);
// nothing in Java can (com.macapk.gms.GmsStore.owner() asks here). An app's runtime never is.
inline bool& account_owner() {
    static bool owner = false;
    return owner;
}

// The account's files: sealed and opened in the account's owner only. An app's Java code that
// reaches the natives itself is refused here, where its own flag or reflection does not count.
inline bool seal_account(const std::string& plain, std::string* out) {
    return account_owner() && seal(plain, out, kAccountEntropy);
}

// `*older` is set when the blob is one an earlier Win.apk sealed, with kEntropy: the caller writes
// the file again, after which only an owner opens it.
inline bool unseal_account(const std::string& blob, std::string* out, bool* older) {
    *older = false;
    if (!account_owner()) return false;
    if (unseal(blob, out, kAccountEntropy)) return true;
    *older = unseal(blob, out);
    return *older;
}

}  // namespace winapk::host::data_protection
