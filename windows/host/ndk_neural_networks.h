// ndk_neural_networks.h -- the NDK's NNAPI (libneuralnetworks) for an app's native code, as a phone with no
// accelerator has it.

#pragma once

namespace winapk::host {

// The guest-callable ANeuralNetworks* functions, by name; null for other names.
void* ndk_neural_networks_resolve(const char* name);

}  // namespace winapk::host
