// native_data_protection.cpp -- com.macapk.loader.DataProtection on Windows: seal and open a
// secret with DPAPI (data_protection.h). Null for a refusal; the Java side says what failed.
// The Google account's files have their own pair, which answers in the account's owner only.

#include "host_natives.h"
#include "data_protection.h"

#include <string>

namespace winapk::host {

namespace {

std::string bytes_of(JNIEnv* env, jbyteArray a) {
    std::string s;
    if (!a) return s;
    const jsize n = env->GetArrayLength(a);
    s.resize(static_cast<size_t>(n));
    if (n > 0) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte*>(s.data()));
    return s;
}

jbyteArray array_of(JNIEnv* env, std::string* s) {
    jbyteArray out = env->NewByteArray(static_cast<jsize>(s->size()));
    if (out && !s->empty())
        env->SetByteArrayRegion(out, 0, static_cast<jsize>(s->size()), reinterpret_cast<const jbyte*>(s->data()));
    SecureZeroMemory(s->data(), s->size());
    return out;
}

jbyteArray JNICALL DataProtection_seal(JNIEnv* env, jclass, jbyteArray jplain) {
    std::string plain = bytes_of(env, jplain), sealed;
    const bool ok = data_protection::seal(plain, &sealed);
    SecureZeroMemory(plain.data(), plain.size());
    return ok ? array_of(env, &sealed) : nullptr;
}

jbyteArray JNICALL DataProtection_unseal(JNIEnv* env, jclass, jbyteArray jsealed) {
    std::string plain;
    if (!data_protection::unseal(bytes_of(env, jsealed), &plain)) return nullptr;
    return array_of(env, &plain);
}

jboolean JNICALL DataProtection_accountOwner(JNIEnv*, jclass) {
    return data_protection::account_owner() ? JNI_TRUE : JNI_FALSE;
}

jbyteArray JNICALL DataProtection_sealAccount(JNIEnv* env, jclass, jbyteArray jplain) {
    std::string plain = bytes_of(env, jplain), sealed;
    const bool ok = data_protection::seal_account(plain, &sealed);
    SecureZeroMemory(plain.data(), plain.size());
    return ok ? array_of(env, &sealed) : nullptr;
}

// `jolder[0]` is set when the blob was an earlier Win.apk's (data_protection.h).
jbyteArray JNICALL DataProtection_unsealAccount(JNIEnv* env, jclass, jbyteArray jsealed, jbooleanArray jolder) {
    std::string plain;
    bool older = false;
    if (!data_protection::unseal_account(bytes_of(env, jsealed), &plain, &older)) return nullptr;
    if (jolder && env->GetArrayLength(jolder) > 0) {
        const jboolean v = older ? JNI_TRUE : JNI_FALSE;
        env->SetBooleanArrayRegion(jolder, 0, 1, &v);
    }
    return array_of(env, &plain);
}

const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE("com.macapk.loader.DataProtection", "nativeSeal", "([B)[B", DataProtection_seal),
    WINAPK_HOST_NATIVE("com.macapk.loader.DataProtection", "nativeUnseal", "([B)[B", DataProtection_unseal),
    WINAPK_HOST_NATIVE("com.macapk.loader.DataProtection", "nativeAccountOwner", "()Z", DataProtection_accountOwner),
    WINAPK_HOST_NATIVE("com.macapk.loader.DataProtection", "nativeSealAccount", "([B)[B", DataProtection_sealAccount),
    WINAPK_HOST_NATIVE("com.macapk.loader.DataProtection", "nativeUnsealAccount", "([B[Z)[B",
                       DataProtection_unsealAccount),
};

}  // namespace

HostMethods native_data_protection_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

}  // namespace winapk::host
