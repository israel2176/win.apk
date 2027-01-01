// sensor_model.h -- what a Windows sensor is as an Android one, with no Windows call, so
// test/sensor_model_test.cpp checks it anywhere: which sensors, how each describes itself, its
// values in Android's units and axes, the NDK's event, how fast it is read and when an event is
// due. native_sensor.cpp reads Windows.Devices.Sensors and answers Java's SensorManager and
// libandroid's ASensor* from here.
//
// The three sensors, of Windows' that Android has one-to-one:
//
//   Windows.Devices.Sensors   Android                      values
//   Accelerometer             TYPE_ACCELEROMETER  (1)      m/s^2, 3 axes
//   Gyrometer                 TYPE_GYROSCOPE      (4)      rad/s, 3 axes
//   LightSensor               TYPE_LIGHT          (5)      lux
//
// Axes. Both systems use the same right-handed frame, fixed to the screen: x to the right, y up,
// z out of the screen toward the user. Windows fixes it to the PC's native orientation (a
// laptop's or a tablet's landscape), Android to the device's natural orientation, which for
// Win.apk's Display (rotation 0, always) is the screen as it stands. So the axes are handed on
// as they are, and what differs is the accelerometer's sign and the units:
//
//   * Accelerometer. Windows reports the direction gravity pulls, in g: a PC flat on a table,
//     screen up, reads (0, 0, -1). Android reports the force that holds the device up, in m/s^2:
//     a phone flat on a table reads (0, 0, +9.81) (SensorEvent: "acceleration applied to the
//     device minus the force of gravity"). Each axis is negated and multiplied by standard
//     gravity, 9.80665 (SensorManager.STANDARD_GRAVITY).
//   * Gyrometer. Windows reports degrees per second, Android radians per second; in both a
//     rotation is positive counter-clockwise seen from the axis' positive end. Degrees to
//     radians, no sign change.
//   * Light. Lux in both.
//
// Where this differs from a device: Windows' frame does not turn with Windows' display. With
// the display turned (a tablet held upright, Settings > Display > Orientation: Portrait) x and
// y are still the panel's, a quarter turn from the screen the app is drawn on. Not corrected
// here: which way each of Windows' orientations turns the frame has to be read off a tablet.
//
// What Windows does not say of a sensor (its range, its resolution, its current) is given as
// the least Android's Compatibility Definition asks of the type (7.3.1, 7.3.4), and the current
// as 0: nothing measures it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace winapk::host::sensors {

enum Kind : int { kAccelerometer = 0, kGyroscope = 1, kLight = 2, kKindCount = 3 };

// android.hardware.Sensor's and <android/sensor.h>'s numbers.
constexpr int kTypeAccelerometer = 1;
constexpr int kTypeGyroscope = 4;
constexpr int kTypeLight = 5;
constexpr int kModeContinuous = 0;  // REPORTING_MODE_CONTINUOUS
constexpr int kModeOnChange = 1;    // REPORTING_MODE_ON_CHANGE
constexpr int8_t kAccuracyHigh = 3;  // SENSOR_STATUS_ACCURACY_HIGH

constexpr double kStandardGravity = 9.80665;             // SensorManager.STANDARD_GRAVITY
constexpr double kRadiansPerDegree = 0.017453292519943295;

// Sensor.getVendor() in runtime/java names upstream's runtime; the NDK's view of the same
// sensor says the same.
constexpr const char* kVendor = "Mac.apk";

struct Description {
    int type;
    const char* name;
    const char* string_type;  // Sensor.STRING_TYPE_*
    float max_range;
    float resolution;
    int reporting_mode;
    int values;  // how many of an event's values the sensor fills
};

inline const Description& describe(Kind kind) {
    static const Description kAll[kKindCount] = {
        // 7.3.1: at least +-4 g, 12 bits.
        {kTypeAccelerometer, "Windows Accelerometer", "android.sensor.accelerometer",
         static_cast<float>(4 * kStandardGravity), static_cast<float>(8 * kStandardGravity / 4096), kModeContinuous, 3},
        // 7.3.4: at least +-1000 degrees per second, 12 bits.
        {kTypeGyroscope, "Windows Gyroscope", "android.sensor.gyroscope",
         static_cast<float>(1000 * kRadiansPerDegree), static_cast<float>(2000 * kRadiansPerDegree / 4096),
         kModeContinuous, 3},
        // No figure in the Compatibility Definition: SensorManager.LIGHT_SUNLIGHT_MAX, whole lux.
        {kTypeLight, "Windows Light Sensor", "android.sensor.light", 120000.0f, 1.0f, kModeOnChange, 1},
    };
    return kAll[kind];
}

// The kind of an Android sensor type; false for a type no Windows sensor is read for.
inline bool kind_of_type(int type, Kind* kind) {
    for (int k = 0; k < kKindCount; ++k) {
        if (describe(static_cast<Kind>(k)).type == type) {
            *kind = static_cast<Kind>(k);
            return true;
        }
    }
    return false;
}

// The handle of a sensor (ASensor_getHandle, ASensorEvent.sensor): any number that tells the
// sensors apart, never 0.
inline int handle_of(Kind kind) { return static_cast<int>(kind) + 1; }

// ---- values -------------------------------------------------------------------------------

// AccelerometerReading's AccelerationX/Y/Z (g) as SensorEvent.values (m/s^2).
inline void accelerometer_values(double gx, double gy, double gz, float out[3]) {
    out[0] = static_cast<float>(-gx * kStandardGravity);
    out[1] = static_cast<float>(-gy * kStandardGravity);
    out[2] = static_cast<float>(-gz * kStandardGravity);
}

// GyrometerReading's AngularVelocityX/Y/Z (degrees per second) as SensorEvent.values (rad/s).
inline void gyroscope_values(double dx, double dy, double dz, float out[3]) {
    out[0] = static_cast<float>(dx * kRadiansPerDegree);
    out[1] = static_cast<float>(dy * kRadiansPerDegree);
    out[2] = static_cast<float>(dz * kRadiansPerDegree);
}

// ---- rates --------------------------------------------------------------------------------

// SENSOR_DELAY_NORMAL, the rate of ASensorEventQueue_enableSensor, which names none.
constexpr int kDefaultPeriodUs = 200000;

// Sensor.getMinDelay() from Windows' MinimumReportInterval (milliseconds): the shortest time
// between two events in microseconds, and 0 for a sensor that reports on change, as Android
// defines it.
inline int min_delay_us(Kind kind, uint32_t min_interval_ms) {
    if (describe(kind).reporting_mode != kModeContinuous) return 0;
    const uint32_t ms = min_interval_ms ? min_interval_ms : 1;
    return ms > 2000000u ? 2000000000 : static_cast<int>(ms * 1000u);
}

// The period a request is served at: SensorService::enable raises a sampling period below the
// sensor's minimum to the minimum, and serves a longer one as asked.
inline int period_us(int requested_us, uint32_t min_interval_ms) {
    const int64_t floor_us = static_cast<int64_t>(min_interval_ms ? min_interval_ms : 1) * 1000;
    const int64_t want = requested_us < 0 ? 0 : requested_us;
    const int64_t served = want < floor_us ? floor_us : want;
    return served > 2000000000 ? 2000000000 : static_cast<int>(served);
}

// Windows' ReportInterval (milliseconds) for a period: rounded down, so readings are at least
// as fresh as asked (Android: "events may be received faster"), never under the sensor's minimum.
inline uint32_t report_interval_ms(int period, uint32_t min_interval_ms) {
    const uint32_t floor_ms = min_interval_ms ? min_interval_ms : 1;
    const uint32_t ms = period <= 0 ? 0 : static_cast<uint32_t>(period / 1000);
    return ms < floor_ms ? floor_ms : ms;
}

// ---- the NDK's event ----------------------------------------------------------------------

// ASensorEvent (<android/sensor.h>), as x86_64 Android lays it out: 104 bytes.
struct Event {
    int32_t version;  // sizeof(ASensorEvent)
    int32_t sensor;   // the handle
    int32_t type;
    int32_t reserved0;
    int64_t timestamp;  // nanoseconds, elapsedRealtimeNanos' clock
    union {
        float data[16];
        struct {  // ASensorVector: acceleration, gyro
            float v[3];
            int8_t status;
            uint8_t reserved[3];
        } vector;
        float light;
    };
    uint32_t flags;
    int32_t reserved1[3];
};
static_assert(sizeof(Event) == 104, "ASensorEvent is 104 bytes");
static_assert(offsetof(Event, timestamp) == 16 && offsetof(Event, data) == 24 && offsetof(Event, flags) == 88,
              "ASensorEvent's layout");

inline Event make_event(Kind kind, const float* values, int64_t timestamp_ns) {
    Event e;
    std::memset(&e, 0, sizeof(e));
    const Description& d = describe(kind);
    e.version = static_cast<int32_t>(sizeof(Event));
    e.sensor = handle_of(kind);
    e.type = d.type;
    e.timestamp = timestamp_ns;
    for (int i = 0; i < d.values; ++i) e.data[i] = values[i];
    if (d.values == 3) e.vector.status = kAccuracyHigh;
    return e;
}

// ---- one listener of one sensor -----------------------------------------------------------

// When the next event of a registration is due, and whether a reading makes one. A continuous
// sensor gives an event each period; one that reports on change gives its current value when it
// is enabled and then each value that differs from the last it gave (Sensor.REPORTING_MODE_ON_CHANGE).
struct Subscription {
    bool on = false;
    int period = kDefaultPeriodUs;  // microseconds, as served
    int64_t next_ns = 0;            // on the caller's monotonic clock
    bool gave = false;
    float last[3] = {0, 0, 0};

    void enable(int period_served_us, int64_t now_ns) {
        // A sensor enabled again gives its value again; a rate changed while it runs does not.
        if (!on) gave = false;
        on = true;
        period = period_served_us;
        next_ns = now_ns;
    }
    void disable() { on = false; }

    bool due(int64_t now_ns) const { return on && now_ns >= next_ns; }

    // A reading taken when due: true when it is an event for this listener. Moves the time of the
    // next one; a listener served late does not get the periods it missed in a burst.
    bool take(Kind kind, const float* values, int64_t now_ns) {
        const int64_t step = static_cast<int64_t>(period) * 1000;
        next_ns += step;
        if (next_ns <= now_ns) next_ns = now_ns + step;
        const Description& d = describe(kind);
        if (d.reporting_mode == kModeOnChange && gave) {
            bool same = true;
            for (int i = 0; i < d.values; ++i) same = same && values[i] == last[i];
            if (same) return false;
        }
        for (int i = 0; i < d.values; ++i) last[i] = values[i];
        gave = true;
        return true;
    }
};

// The events of one ASensorEventQueue that the app has not read yet. The sensor service writes
// them into a socket of fixed size and an event that does not fit is dropped; so here.
class EventRing {
public:
    static constexpr size_t kCapacity = 256;

    bool empty() const { return count_ == 0; }
    size_t size() const { return count_; }

    // False when the ring is full: the event is dropped.
    bool push(const Event& e) {
        if (count_ == kCapacity) return false;
        events_[(first_ + count_) % kCapacity] = e;
        ++count_;
        return true;
    }

    // Up to `max` events, the oldest first; how many were written.
    size_t pop(Event* out, size_t max) {
        size_t n = 0;
        while (n < max && count_ > 0) {
            out[n++] = events_[first_];
            first_ = (first_ + 1) % kCapacity;
            --count_;
        }
        return n;
    }

private:
    Event events_[kCapacity];
    size_t first_ = 0;
    size_t count_ = 0;
};

}  // namespace winapk::host::sensors
