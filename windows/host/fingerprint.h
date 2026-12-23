// fingerprint.h -- the PC's fingerprint readers through Windows Biometric Framework: which there are, whether
// the signed-in user has a finger enrolled, and a finger checked against theirs. No PIN can answer here, as
// one can in Windows Hello's dialog. Used by the runtime (native_user_verification.cpp: what the PC has) and by
// Win.apk.exe fingerprint (the prompt); what the answers mean to Android is user_verification.h's.
//
// winbio.dll is loaded when first needed, from System32 only. Its types are declared here: MinGW has no
// winbio.h. The readers Windows Hello uses are the framework's system pool, which reads a finger only for the
// process whose window has the focus.

#pragma once

#include <type_traits>
#include <vector>

#include <windows.h>

namespace winapk::host::fingerprint {

constexpr ULONG kTypeFingerprint = 0x08;  // WINBIO_TYPE_FINGERPRINT
constexpr ULONG kPoolSystem = 1;          // WINBIO_POOL_SYSTEM
constexpr UCHAR kAnyFinger = 0xFF;        // WINBIO_SUBTYPE_ANY
constexpr ULONG kIdentitySid = 3;         // WINBIO_ID_TYPE_SID

constexpr HRESULT kCanceled = static_cast<HRESULT>(0x80098004);    // WINBIO_E_CANCELED
constexpr HRESULT kNoMatch = static_cast<HRESULT>(0x80098005);     // WINBIO_E_NO_MATCH
constexpr HRESULT kBadCapture = static_cast<HRESULT>(0x80098008);  // WINBIO_E_BAD_CAPTURE

// WINBIO_IDENTITY, its AccountSid arm.
struct Identity {
    ULONG type;
    struct {
        ULONG size;
        UCHAR data[SECURITY_MAX_SID_SIZE];
    } sid;
};
static_assert(sizeof(Identity) == 76, "WINBIO_IDENTITY");

// WINBIO_UNIT_SCHEMA.
struct Unit {
    ULONG id, pool, factor, sensor_subtype, capabilities;
    WCHAR device_instance[256], description[256], manufacturer[256], model[256], serial_number[256];
    ULONG firmware_major, firmware_minor;
};

struct Api {
    HRESULT(WINAPI* enum_units)(ULONG factor, Unit** units, SIZE_T* count) = nullptr;
    HRESULT(WINAPI* open)(ULONG factor, ULONG pool, ULONG flags, ULONG* units, SIZE_T count, GUID* database,
                          ULONG* session) = nullptr;
    HRESULT(WINAPI* close)(ULONG session) = nullptr;
    HRESULT(WINAPI* enrollments)(ULONG session, ULONG unit, Identity* who, UCHAR** fingers, SIZE_T* count) = nullptr;
    HRESULT(WINAPI* verify)(ULONG session, Identity* who, UCHAR finger, ULONG* unit, BOOLEAN* match,
                            ULONG* reject) = nullptr;
    HRESULT(WINAPI* cancel)(ULONG session) = nullptr;
    HRESULT(WINAPI* release)(void* address) = nullptr;
    bool ok() const { return enum_units && open && close && enrollments && verify && cancel && release; }
};

inline const Api& api() {
    static const Api a = [] {
        Api r;
        HMODULE m = LoadLibraryExW(L"winbio.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return r;
        auto get = [m](auto* f, const char* name) {
            *f = reinterpret_cast<std::remove_pointer_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(m, name)));
        };
        get(&r.enum_units, "WinBioEnumBiometricUnits");
        get(&r.open, "WinBioOpenSession");
        get(&r.close, "WinBioCloseSession");
        get(&r.enrollments, "WinBioEnumEnrollments");
        get(&r.verify, "WinBioVerify");
        get(&r.cancel, "WinBioCancel");
        get(&r.release, "WinBioFree");
        return r;
    }();
    return a;
}

// The ids of the fingerprint readers Windows lists.
inline std::vector<ULONG> readers() {
    std::vector<ULONG> ids;
    if (!api().ok()) return ids;
    Unit* units = nullptr;
    SIZE_T count = 0;
    if (SUCCEEDED(api().enum_units(kTypeFingerprint, &units, &count))) {
        for (SIZE_T i = 0; i < count; ++i) ids.push_back(units[i].id);
    }
    if (units) api().release(units);
    return ids;
}

// The user this process runs as.
inline bool current_user(Identity* who) {
    *who = Identity{};
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    alignas(TOKEN_USER) unsigned char buf[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD n = 0;
    const bool ok = GetTokenInformation(token, TokenUser, buf, sizeof buf, &n) != 0;
    CloseHandle(token);
    if (!ok) return false;
    PSID sid = reinterpret_cast<TOKEN_USER*>(buf)->User.Sid;
    who->type = kIdentitySid;
    who->sid.size = GetLengthSid(sid);
    return CopySid(sizeof who->sid.data, who->sid.data, sid) != 0;
}

// A session on the readers Windows Hello uses. cancel() may be called from another thread.
class Session {
public:
    Session() {
        // WINBIO_DB_DEFAULT, which the header defines as this pointer.
        GUID* const kDefaultDatabase = reinterpret_cast<GUID*>(1);
        error_ = !api().ok() ? E_NOTIMPL
                             : api().open(kTypeFingerprint, kPoolSystem, 0, nullptr, 0, kDefaultDatabase, &session_);
        if (SUCCEEDED(error_) && !current_user(&who_)) error_ = E_FAIL;
    }
    ~Session() {
        if (session_) api().close(session_);
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    HRESULT error() const { return error_; }

    // Whether the user has a finger enrolled on one of `units`.
    bool enrolled(const std::vector<ULONG>& units) {
        if (FAILED(error_)) return false;
        bool any = false;
        for (ULONG unit : units) {
            UCHAR* fingers = nullptr;
            SIZE_T count = 0;
            any = (SUCCEEDED(api().enrollments(session_, unit, &who_, &fingers, &count)) && count > 0) || any;
            if (fingers) api().release(fingers);
        }
        return any;
    }

    // Waits for a finger. S_OK: the user's; kNoMatch: another's; kBadCapture: not read well; else the error.
    HRESULT verify() {
        if (FAILED(error_)) return error_;
        ULONG unit = 0, reject = 0;
        BOOLEAN match = FALSE;
        const HRESULT hr = api().verify(session_, &who_, kAnyFinger, &unit, &match, &reject);
        if (SUCCEEDED(hr)) return match ? S_OK : kNoMatch;
        return hr;
    }

    void cancel() {
        if (session_) api().cancel(session_);
    }

private:
    ULONG session_ = 0;
    HRESULT error_ = S_OK;
    Identity who_{};
};

}  // namespace winapk::host::fingerprint
