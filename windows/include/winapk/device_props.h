// device_props.h -- the device's system properties as native code has them: device_props.inc's list.
//
// The shim's property store starts as it (src/bionic/misc.cpp); host code that needs one property's
// value when there is no store to ask takes it from here, so that no second copy of a value is written
// down. No Windows call: test/device_props_test.cpp runs on any machine.

#pragma once

#include <cstddef>
#include <string_view>

namespace winapk {

struct DeviceProp {
    const char* name;
    const char* value;
};

inline constexpr DeviceProp kDeviceProps[] = {
#define WINAPK_DEVICE_PROP(name, value) {name, value},
#include "winapk/device_props.inc"
#undef WINAPK_DEVICE_PROP
};

// PROP_VALUE_MAX: a value and its terminator.
constexpr size_t kDevicePropValueMax = 92;

// The listed value of a property, null for one the device does not have.
constexpr const char* device_prop(std::string_view name) {
    for (const DeviceProp& p : kDeviceProps) {
        if (name == p.name) return p.value;
    }
    return nullptr;
}

}  // namespace winapk
