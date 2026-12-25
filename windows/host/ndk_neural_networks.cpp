// ndk_neural_networks.cpp -- see ndk_neural_networks.h.
//
// NNAPI finds the device's accelerators and runs a model on them. A PC gives it none, and what is left on a phone
// without any is one device, the CPU's reference implementation "nnapi-reference": TensorFlow Lite, ONNX Runtime and
// the like look for it by name and then run the model on their own CPU kernels, which are the faster ones.
//
// So that is the device here. What differs from a phone: the reference implementation itself, Android's own slow
// kernels, is not here. The device says of every operation that it does not support it, and a compilation ends with
// ANEURALNETWORKS_OP_FAILED, which an app has to be ready for on a phone too. A model is built and checked as on a
// phone; what comes after a compilation (executions, bursts, memory for one) has none to work on.

#include "ndk_neural_networks.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "winapk/guest_abi.h"

#define GUEST WINAPK_GUEST_ABI

namespace winapk::host {

namespace {

// android/NeuralNetworksTypes.h
enum : int { kNoError = 0, kUnexpectedNull = 3, kBadData = 4, kOpFailed = 5, kBadState = 6 };
constexpr int32_t kDeviceCpu = 2;
constexpr int64_t kFeatureLevel8 = 1000008;

struct Device {
} g_device;

struct Model {
    uint32_t operands = 0, operations = 0;
    bool identified = false, finished = false;
};

struct Compilation {
    bool finished = false;
};

GUEST int64_t ANeuralNetworks_getRuntimeFeatureLevel() { return kFeatureLevel8; }
GUEST uint64_t ANeuralNetworks_getDefaultLoopTimeout() { return 2'000'000'000; }
GUEST uint64_t ANeuralNetworks_getMaximumLoopTimeout() { return 15'000'000'000; }

GUEST int ANeuralNetworks_getDeviceCount(uint32_t* count) {
    if (!count) return kUnexpectedNull;
    *count = 1;
    return kNoError;
}
GUEST int ANeuralNetworks_getDevice(uint32_t index, Device** device) {
    if (!device) return kUnexpectedNull;
    if (index != 0) return kBadData;
    *device = &g_device;
    return kNoError;
}
template <class T>
int device_answer(const Device* device, T* out, T value) {
    if (!device || !out) return kUnexpectedNull;
    *out = value;
    return kNoError;
}
GUEST int ANeuralNetworksDevice_getName(const Device* d, const char** out) {
    return device_answer<const char*>(d, out, "nnapi-reference");
}
GUEST int ANeuralNetworksDevice_getVersion(const Device* d, const char** out) {
    return device_answer<const char*>(d, out, "UP1A.231005.007");
}
GUEST int ANeuralNetworksDevice_getType(const Device* d, int32_t* out) { return device_answer(d, out, kDeviceCpu); }
GUEST int ANeuralNetworksDevice_getFeatureLevel(const Device* d, int64_t* out) {
    return device_answer(d, out, kFeatureLevel8);
}
GUEST int ANeuralNetworksDevice_wait(const Device* d) { return d ? kNoError : kUnexpectedNull; }

// ---- a model -----------------------------------------------------------------------------------

GUEST int ANeuralNetworksModel_create(Model** model) {
    if (!model) return kUnexpectedNull;
    *model = new Model;
    return kNoError;
}
GUEST void ANeuralNetworksModel_free(Model* m) { delete m; }

// What each change of a model starts with.
int changeable(const Model* m, bool arguments) {
    if (!m || !arguments) return kUnexpectedNull;
    return m->finished ? kBadState : kNoError;
}
int operand(const Model* m, int32_t index) {
    return index >= 0 && static_cast<uint32_t>(index) < m->operands ? kNoError : kBadData;
}
int operands(const Model* m, uint32_t count, const uint32_t* list) {
    return std::all_of(list, list + count, [m](uint32_t i) { return i < m->operands; }) ? kNoError : kBadData;
}

GUEST int ANeuralNetworksModel_addOperand(Model* m, const void* type) {
    if (const int rc = changeable(m, type)) return rc;
    ++m->operands;
    return kNoError;
}
GUEST int ANeuralNetworksModel_setOperandValue(Model* m, int32_t index, const void* buffer, size_t length) {
    if (const int rc = changeable(m, buffer || length == 0)) return rc;
    return operand(m, index);
}
GUEST int ANeuralNetworksModel_setOperandSymmPerChannelQuantParams(Model* m, int32_t index, const void* params) {
    if (const int rc = changeable(m, params)) return rc;
    return operand(m, index);
}
GUEST int ANeuralNetworksModel_setOperandValueFromMemory(Model* m, int32_t index, const void* memory, size_t, size_t) {
    if (const int rc = changeable(m, memory)) return rc;
    return operand(m, index);
}
GUEST int ANeuralNetworksModel_setOperandValueFromModel(Model* m, int32_t index, const Model* value) {
    if (const int rc = changeable(m, value)) return rc;
    return value->finished ? operand(m, index) : kBadState;
}
GUEST int ANeuralNetworksModel_addOperation(Model* m, int32_t, uint32_t in_count, const uint32_t* in,
                                            uint32_t out_count, const uint32_t* out) {
    if (const int rc = changeable(m, in && out)) return rc;
    if (operands(m, in_count, in) || operands(m, out_count, out)) return kBadData;
    ++m->operations;
    return kNoError;
}
GUEST int ANeuralNetworksModel_identifyInputsAndOutputs(Model* m, uint32_t in_count, const uint32_t* in,
                                                        uint32_t out_count, const uint32_t* out) {
    if (const int rc = changeable(m, in && out)) return rc;
    if (operands(m, in_count, in) || operands(m, out_count, out)) return kBadData;
    m->identified = true;
    return kNoError;
}
GUEST int ANeuralNetworksModel_relaxComputationFloat32toFloat16(Model* m, bool) { return changeable(m, true); }
GUEST int ANeuralNetworksModel_finish(Model* m) {
    if (const int rc = changeable(m, true)) return rc;
    if (!m->identified) return kBadState;
    m->finished = true;
    return kNoError;
}
GUEST int ANeuralNetworksModel_getSupportedOperationsForDevices(const Model* m, const Device* const* devices,
                                                                uint32_t count, bool* supported) {
    if (!m || !devices || !supported) return kUnexpectedNull;
    if (count == 0) return kBadData;
    if (!m->finished) return kBadState;
    std::fill_n(supported, m->operations, false);
    return kNoError;
}

// ---- a compilation -----------------------------------------------------------------------------

GUEST int ANeuralNetworksCompilation_create(Model* m, Compilation** compilation) {
    if (!m || !compilation) return kUnexpectedNull;
    *compilation = nullptr;
    if (!m->finished) return kBadState;
    *compilation = new Compilation;
    return kNoError;
}
GUEST int ANeuralNetworksCompilation_createForDevices(Model* m, const Device* const* devices, uint32_t count,
                                                      Compilation** compilation) {
    if (!devices) return kUnexpectedNull;
    if (count == 0) return kBadData;
    return ANeuralNetworksCompilation_create(m, compilation);
}
GUEST void ANeuralNetworksCompilation_free(Compilation* c) { delete c; }
int settable(const Compilation* c) { return !c ? kUnexpectedNull : c->finished ? kBadState : kNoError; }
GUEST int ANeuralNetworksCompilation_setPreference(Compilation* c, int32_t preference) {
    if (const int rc = settable(c)) return rc;
    return preference >= 0 && preference <= 2 ? kNoError : kBadData;
}
GUEST int ANeuralNetworksCompilation_setCaching(Compilation* c, const char* dir, const uint8_t* token) {
    return dir && token ? settable(c) : kUnexpectedNull;
}
GUEST int ANeuralNetworksCompilation_setPriority(Compilation* c, int) { return settable(c); }
GUEST int ANeuralNetworksCompilation_setTimeout(Compilation* c, uint64_t) { return settable(c); }
GUEST int ANeuralNetworksCompilation_finish(Compilation* c) {
    if (const int rc = settable(c)) return rc;
    c->finished = true;
    return kOpFailed;
}

// ---- what needs a compilation that succeeded ---------------------------------------------------

// `needed` null, or a thing of no such compilation.
int without(const void* needed) { return needed ? kBadState : kUnexpectedNull; }
template <class T>
int without(const void* needed, T** out) {
    if (out) *out = nullptr;
    return out ? without(needed) : kUnexpectedNull;
}

GUEST int preferred(const Compilation* c, uint32_t, uint32_t* out) { return out ? without(c) : kUnexpectedNull; }
GUEST int create_from(const void* c, void** out) { return without(c, out); }
GUEST int on_thing(const void* thing) { return without(thing); }
GUEST void free_none(void*) {}

GUEST int ANeuralNetworksMemoryDesc_create(Device** desc) { return ANeuralNetworks_getDevice(0, desc); }
// A role is an input or an output of a compilation; a description with no role is not finished.
GUEST int add_role(const void* desc, const Compilation* c, uint32_t, float) {
    return desc ? without(c) : kUnexpectedNull;
}
GUEST int ANeuralNetworksMemoryDesc_setDimensions(const void* desc, uint32_t, const uint32_t*) {
    return desc ? kNoError : kUnexpectedNull;
}
GUEST int ANeuralNetworksMemoryDesc_finish(const void* desc) { return desc ? kBadData : kUnexpectedNull; }
GUEST int ANeuralNetworksMemory_copy(const void* from, const void* to) {
    return from && to ? kBadData : kUnexpectedNull;
}

// Shared memory, which a model's constants may be in: looked at by a compilation only.
GUEST int ANeuralNetworksMemory_createFromFd(size_t size, int, int fd, size_t, Device** memory) {
    if (!memory) return kUnexpectedNull;
    *memory = nullptr;
    if (size == 0 || fd < 0) return fd < 0 ? kUnexpectedNull : kBadData;
    *memory = &g_device;
    return kNoError;
}
GUEST int ANeuralNetworksMemory_createFromAHardwareBuffer(const void* buffer, Device** memory) {
    if (!memory || !buffer) return kUnexpectedNull;
    *memory = &g_device;
    return kNoError;
}

GUEST int ANeuralNetworksEvent_createFromSyncFenceFd(int fd, void** event) {
    if (event) *event = nullptr;
    return event && fd > 0 ? kBadState : event ? kBadData : kUnexpectedNull;
}

struct Entry {
    const char* name;
    void* fn;
};

}  // namespace

void* ndk_neural_networks_resolve(const char* name) {
    if (std::strncmp(name, "ANeuralNetworks", 15) != 0) return nullptr;
#define F(name) {#name, reinterpret_cast<void*>(&name)}
#define AS(name, fn) {"ANeuralNetworks" name, reinterpret_cast<void*>(&fn)}
    static const Entry kEntries[] = {
        F(ANeuralNetworks_getRuntimeFeatureLevel), F(ANeuralNetworks_getDefaultLoopTimeout),
        F(ANeuralNetworks_getMaximumLoopTimeout), F(ANeuralNetworks_getDeviceCount), F(ANeuralNetworks_getDevice),
        F(ANeuralNetworksDevice_getName), F(ANeuralNetworksDevice_getVersion), F(ANeuralNetworksDevice_getType),
        F(ANeuralNetworksDevice_getFeatureLevel), F(ANeuralNetworksDevice_wait),
        F(ANeuralNetworksModel_create), F(ANeuralNetworksModel_free), F(ANeuralNetworksModel_addOperand),
        F(ANeuralNetworksModel_setOperandValue), F(ANeuralNetworksModel_setOperandSymmPerChannelQuantParams),
        F(ANeuralNetworksModel_setOperandValueFromMemory), F(ANeuralNetworksModel_setOperandValueFromModel),
        F(ANeuralNetworksModel_addOperation), F(ANeuralNetworksModel_identifyInputsAndOutputs),
        F(ANeuralNetworksModel_relaxComputationFloat32toFloat16), F(ANeuralNetworksModel_finish),
        F(ANeuralNetworksModel_getSupportedOperationsForDevices),
        F(ANeuralNetworksCompilation_create), F(ANeuralNetworksCompilation_createForDevices),
        F(ANeuralNetworksCompilation_free), F(ANeuralNetworksCompilation_setPreference),
        F(ANeuralNetworksCompilation_setCaching), F(ANeuralNetworksCompilation_setPriority),
        F(ANeuralNetworksCompilation_setTimeout), F(ANeuralNetworksCompilation_finish),
        AS("Compilation_getPreferredMemoryAlignmentForInput", preferred),
        AS("Compilation_getPreferredMemoryAlignmentForOutput", preferred),
        AS("Compilation_getPreferredMemoryPaddingForInput", preferred),
        AS("Compilation_getPreferredMemoryPaddingForOutput", preferred),
        AS("Burst_create", create_from), AS("Burst_free", free_none),
        AS("Execution_create", create_from), AS("Execution_free", free_none),
        AS("Execution_burstCompute", on_thing), AS("Execution_compute", on_thing),
        AS("Execution_enableInputAndOutputPadding", on_thing), AS("Execution_getDuration", on_thing),
        AS("Execution_getOutputOperandDimensions", on_thing), AS("Execution_getOutputOperandRank", on_thing),
        AS("Execution_setInput", on_thing), AS("Execution_setInputFromMemory", on_thing),
        AS("Execution_setLoopTimeout", on_thing), AS("Execution_setMeasureTiming", on_thing),
        AS("Execution_setOutput", on_thing), AS("Execution_setOutputFromMemory", on_thing),
        AS("Execution_setReusable", on_thing), AS("Execution_setTimeout", on_thing),
        AS("Execution_startCompute", on_thing), AS("Execution_startComputeWithDependencies", on_thing),
        AS("Event_free", free_none), AS("Event_getSyncFenceFd", on_thing), AS("Event_wait", on_thing),
        F(ANeuralNetworksEvent_createFromSyncFenceFd),
        F(ANeuralNetworksMemoryDesc_create), AS("MemoryDesc_free", free_none),
        AS("MemoryDesc_addInputRole", add_role), AS("MemoryDesc_addOutputRole", add_role),
        F(ANeuralNetworksMemoryDesc_setDimensions), F(ANeuralNetworksMemoryDesc_finish),
        AS("Memory_createFromDesc", create_from), F(ANeuralNetworksMemory_createFromFd),
        F(ANeuralNetworksMemory_createFromAHardwareBuffer), F(ANeuralNetworksMemory_copy),
        AS("Memory_free", free_none),
    };
#undef AS
#undef F
    for (const Entry& e : kEntries) {
        if (std::strcmp(e.name, name) == 0) return e.fn;
    }
    return nullptr;
}

}  // namespace winapk::host
