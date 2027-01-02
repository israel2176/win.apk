// sensor_model_test.cpp -- winapk-sensor-model-test: a Windows sensor as an Android one
// (host/sensor_model.h). No Windows call: it builds and runs anywhere.
//
// Checks: the three sensors' Android types, string types and reporting modes; a PC flat on a
// table reads Android's +9.81 on z and one standing on its left edge +9.81 on x; the gyroscope's
// degrees as radians with their sign; minDelay from Windows' minimum report interval, 0 for the
// light sensor; a period below the minimum raised to it and a longer one served as asked; the
// report interval rounded down, never under the minimum; ASensorEvent's size, offsets and fields;
// a continuous sensor's events one per period with no burst after a stall; the light sensor's
// value once at enabling, then only a changed one, and again after it is enabled again; the
// queue's ring in order, full at 256 with the newest dropped.

#include <cmath>
#include <cstdio>
#include <cstring>

#include "../host/sensor_model.h"

using namespace winapk::host::sensors;

namespace {

int g_failures = 0;
void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}
bool near(float a, double b) { return std::fabs(a - b) < 1e-4; }

}  // namespace

int main() {
    std::printf("sensor model\n");

    check("accelerometer: TYPE_ACCELEROMETER, continuous, three values",
          describe(kAccelerometer).type == 1 && describe(kAccelerometer).reporting_mode == kModeContinuous &&
              describe(kAccelerometer).values == 3 &&
              std::strcmp(describe(kAccelerometer).string_type, "android.sensor.accelerometer") == 0);
    check("gyroscope: TYPE_GYROSCOPE, continuous, three values",
          describe(kGyroscope).type == 4 && describe(kGyroscope).reporting_mode == kModeContinuous &&
              describe(kGyroscope).values == 3 &&
              std::strcmp(describe(kGyroscope).string_type, "android.sensor.gyroscope") == 0);
    check("light: TYPE_LIGHT, on change, one value",
          describe(kLight).type == 5 && describe(kLight).reporting_mode == kModeOnChange &&
              describe(kLight).values == 1 && std::strcmp(describe(kLight).string_type, "android.sensor.light") == 0);
    check("ranges: at least 4 g and 1000 degrees per second, a resolution above 0",
          describe(kAccelerometer).max_range >= 39.2f && near(describe(kGyroscope).max_range, 17.4533) &&
              describe(kAccelerometer).resolution > 0 && describe(kGyroscope).resolution > 0 &&
              describe(kLight).resolution > 0);
    Kind kind = kLight;
    check("a type is found by its number", kind_of_type(1, &kind) && kind == kAccelerometer &&
                                               kind_of_type(4, &kind) && kind == kGyroscope &&
                                               kind_of_type(5, &kind) && kind == kLight);
    check("a type with no Windows sensor is not", !kind_of_type(2, &kind) && !kind_of_type(9, &kind) &&
                                                     !kind_of_type(0, &kind) && !kind_of_type(-1, &kind));
    check("handles differ and none is 0",
          handle_of(kAccelerometer) != 0 && handle_of(kGyroscope) != 0 && handle_of(kLight) != 0 &&
              handle_of(kAccelerometer) != handle_of(kGyroscope) && handle_of(kGyroscope) != handle_of(kLight));

    float v[3] = {};
    accelerometer_values(0, 0, -1, v);  // Windows: flat on a table, screen up
    check("flat on a table: z is +9.80665, x and y 0", near(v[0], 0) && near(v[1], 0) && near(v[2], 9.80665));
    accelerometer_values(-1, 0, 0, v);  // Windows: gravity pulls toward the left edge
    check("standing on its left edge: x is +9.80665", near(v[0], 9.80665) && near(v[1], 0) && near(v[2], 0));
    accelerometer_values(0, -1, 0, v);  // Windows: upright, gravity pulls toward the bottom edge
    check("upright: y is +9.80665", near(v[0], 0) && near(v[1], 9.80665) && near(v[2], 0));
    gyroscope_values(180, -90, 0, v);
    check("the gyroscope: degrees as radians, the sign kept",
          near(v[0], 3.14159265) && near(v[1], -1.57079633) && near(v[2], 0));

    check("minDelay: Windows' minimum interval in microseconds", min_delay_us(kAccelerometer, 16) == 16000 &&
                                                                     min_delay_us(kGyroscope, 10) == 10000);
    check("minDelay of the light sensor is 0 (on change)", min_delay_us(kLight, 100) == 0);
    check("minDelay with no minimum named is not 0 for a continuous sensor", min_delay_us(kAccelerometer, 0) == 1000);
    check("a period below the minimum is raised to it", period_us(0, 16) == 16000 && period_us(5000, 16) == 16000);
    check("a longer period is served as asked", period_us(200000, 16) == 200000 && period_us(20000, 16) == 20000);
    check("a negative period is the fastest", period_us(-5, 10) == 10000);
    check("the report interval is rounded down",
          report_interval_ms(66667, 16) == 66 && report_interval_ms(20000, 16) == 20);
    check("the report interval is never under the minimum", report_interval_ms(5000, 16) == 16 &&
                                                                report_interval_ms(0, 16) == 16 &&
                                                                report_interval_ms(999, 0) == 1);

    const float acc[3] = {1.5f, -2.5f, 9.5f};
    Event e = make_event(kAccelerometer, acc, 123456789012345LL);
    check("ASensorEvent is 104 bytes and says so", sizeof(Event) == 104 && e.version == 104);
    check("an accelerometer event: handle, type, time, x y z, accuracy high",
          e.sensor == handle_of(kAccelerometer) && e.type == 1 && e.timestamp == 123456789012345LL &&
              e.data[0] == 1.5f && e.data[1] == -2.5f && e.data[2] == 9.5f && e.vector.v[2] == 9.5f &&
              e.vector.status == 3 && e.flags == 0);
    const float lux[3] = {320.0f, 7.0f, 7.0f};
    e = make_event(kLight, lux, 5);
    check("a light event: one value, the rest 0", e.type == 5 && e.light == 320.0f && e.data[1] == 0 && e.data[2] == 0);

    const int64_t ms = 1000000;
    Subscription s;
    check("nothing is due before the sensor is enabled", !s.due(0) && !s.due(1000 * ms));
    s.enable(20000, 100 * ms);
    check("the first event is due at once", s.due(100 * ms));
    check("a continuous reading is an event", s.take(kAccelerometer, acc, 100 * ms));
    check("the next is due a period later, not before", !s.due(119 * ms) && s.due(120 * ms));
    check("the same values again are an event still (continuous)", s.take(kAccelerometer, acc, 120 * ms));
    // The thread stalled for 200 ms: one event, then a period from now.
    check("after a stall: due", s.due(340 * ms));
    s.take(kAccelerometer, acc, 340 * ms);
    check("after a stall: no burst, the next a period from now",
          !s.due(341 * ms) && !s.due(359 * ms) && s.due(360 * ms));
    s.disable();
    check("a disabled sensor is not due", !s.due(1000 * ms));

    Subscription l;
    const float lux_a[1] = {300.0f}, lux_b[1] = {301.0f};
    l.enable(200000, 0);
    check("light: its value when enabled", l.due(0) && l.take(kLight, lux_a, 0));
    check("light: the same value again is no event", l.due(200 * ms) && !l.take(kLight, lux_a, 200 * ms));
    check("light: a changed value is", l.due(400 * ms) && l.take(kLight, lux_b, 400 * ms));
    l.enable(100000, 450 * ms);
    check("light: a changed rate does not repeat the value", l.due(450 * ms) && !l.take(kLight, lux_b, 450 * ms));
    l.disable();
    l.enable(200000, 1000 * ms);
    check("light: enabled again, its value again", l.due(1000 * ms) && l.take(kLight, lux_b, 1000 * ms));

    static EventRing ring;
    check("a new ring is empty", ring.empty() && ring.size() == 0);
    bool all = true;
    for (int i = 0; i < 256; ++i) {
        const float one[3] = {static_cast<float>(i), 0, 0};
        all = all && ring.push(make_event(kAccelerometer, one, i));
    }
    const float extra[3] = {999, 0, 0};
    check("256 events fit, the 257th is dropped",
          all && ring.size() == 256 && !ring.push(make_event(kLight, extra, 999)));
    Event out[300];
    size_t n = ring.pop(out, 10);
    check("events come out oldest first",
          n == 10 && out[0].timestamp == 0 && out[9].timestamp == 9 && ring.size() == 246);
    check("there is room again after a read", ring.push(make_event(kLight, extra, 999)));
    n = ring.pop(out, 300);
    check("the rest in order, the late one last",
          n == 247 && out[0].timestamp == 10 && out[245].timestamp == 255 && out[246].timestamp == 999 && ring.empty());
    check("an empty ring gives none", ring.pop(out, 5) == 0);

    std::printf(g_failures ? "FAILED: %d\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
