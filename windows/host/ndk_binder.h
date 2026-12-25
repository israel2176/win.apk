// ndk_binder.h -- the NDK's libbinder_ndk (AIBinder, AParcel, AStatus) for an app's native code, over the framework's
// own Binder and Parcel (runtime/java/com/macapk/loader/NdkBinder.java).

#pragma once

namespace winapk::host {

// The guest-callable functions, by name; null for other names.
void* ndk_binder_resolve(const char* name);

}  // namespace winapk::host
