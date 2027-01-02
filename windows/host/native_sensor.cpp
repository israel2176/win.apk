// native_sensor.cpp -- the PC's sensors for Android: libandroid's <android/sensor.h> for an app's
// native code and com.macapk.loader.HostSensors for Java's SensorManager, both from
// Windows.Devices.Sensors.
//
// A tablet or a 2-in-1 has an accelerometer, a gyroscope and a light sensor that Windows reads;
// a desktop PC has none. What Windows has is what this device has: each of the three that
// Accelerometer / Gyrometer / LightSensor.GetDefault() gives is in the sensor list, with its
// values in Android's units and axes (sensor_model.h, which also says where the axes differ from
// a device's); with none, the manager exists, its list has no entry, there is no default sensor
// of any type, and an event queue can be made and never has an event. Java's SensorManager and
// PackageManager's sensor features answer from the same list. Ten of the 56 most installed apps
// with native code import these functions (game engines, ads and anti-fraud SDKs).
//
// WinRT through its ABI, declared here, as native_location.cpp and native_notifications.cpp do:
// MinGW's headers lack Windows.Devices.Sensors; combase is loaded at run time, at the first
// question about sensors. The sensor objects are agile, so they are asked on whichever thread
// asks (RoInitialize once per thread, under one lock). A sensor is read, not subscribed to:
// GetCurrentReading when an event is due. Java's SensorManager has its own timer and reads
// through HostSensors.nativeRead; an NDK queue's events are made by one thread here, started
// with the first sensor enabled, which writes them into the queue and makes the queue's
// descriptor readable for the app's ALooper, as the sensor service's socket is. While anyone
// listens to a sensor its ReportInterval is the shortest period asked of it (Windows keeps the
// sensor at that rate); with no listener it goes back to 0, Windows' default, and the driver
// may let the sensor sleep.
//
// An event's timestamp is the time it was read on elapsedRealtimeNanos' clock, the shim's
// CLOCK_BOOTTIME, which is what an app compares it with.

#include "native_sensor.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <inspectable.h>
#include <unknwn.h>

#include "winapk/guest_abi.h"
#include "winapk/mini_bionic.h"

#include "host_natives.h"
#include "sensor_model.h"

namespace winapk::host {

namespace {

using sensors::Kind;
using sensors::kKindCount;

// ---- the WinRT ABI we use ------------------------------------------------------

struct DateTimeAbi { INT64 universal_time; };
struct EventToken { INT64 value; };

// IAccelerometer, IGyrometer and ILightSensor begin with the same four methods (each has its own
// IID, and GetCurrentReading gives its own reading); only these are called.
struct ISensorAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetCurrentReading(IInspectable** value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_MinimumReportInterval(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ReportInterval(UINT32 value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ReportInterval(UINT32* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ReadingChanged(IUnknown* handler, EventToken* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ReadingChanged(EventToken token) = 0;
};

// IAccelerometerStatics, IGyrometerStatics, ILightSensorStatics: GetDefault, null with no sensor.
struct ISensorStaticsAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetDefault(ISensorAbi** value) = 0;
};

struct IAccelerometerReading : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTimeAbi* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AccelerationX(double* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AccelerationY(double* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AccelerationZ(double* value) = 0;
};

struct IGyrometerReading : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTimeAbi* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AngularVelocityX(double* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AngularVelocityY(double* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AngularVelocityZ(double* value) = 0;
};

struct ILightSensorReading : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Timestamp(DateTimeAbi* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IlluminanceInLux(float* value) = 0;
};

// From windows-rs (Windows.Devices.Sensors) and the SDK headers.
constexpr GUID kIidAccelStatics = {0xa5e28b74, 0x5a87, 0x4a2d, {0xbe, 0xcc, 0x0f, 0x90, 0x6e, 0xa0, 0x61, 0xdd}};
constexpr GUID kIidAccelReading = {0xb9fe7acb, 0xd351, 0x40af, {0x8b, 0xb6, 0x7a, 0xa9, 0xae, 0x64, 0x1f, 0xb7}};
constexpr GUID kIidGyrometerStatics = {0x83b6e7c9, 0xe49d, 0x4b39, {0x86, 0xe6, 0xcd, 0x55, 0x4b, 0xe4, 0xc5, 0xc1}};
constexpr GUID kIidGyrometerReading = {0xb3d6de5c, 0x1ee4, 0x456f, {0x9d, 0xe7, 0xe2, 0x49, 0x3b, 0x5c, 0x8e, 0x03}};
constexpr GUID kIidLightSensorStatics = {0x45db8c84, 0xc3a8, 0x471e, {0x9a, 0x53, 0x64, 0x57, 0xfa, 0xd8, 0x7c, 0x0e}};
constexpr GUID kIidLightSensorReading = {0xffdf6300, 0x227c, 0x4d2b, {0xb3, 0x02, 0xfc, 0x01, 0x42, 0x48, 0x5c, 0x68}};

struct WinrtSensor {
    const wchar_t* runtime_class;
    GUID statics;
};
const WinrtSensor kWinrt[kKindCount] = {
    {L"Windows.Devices.Sensors.Accelerometer", kIidAccelStatics},
    {L"Windows.Devices.Sensors.Gyrometer", kIidGyrometerStatics},
    {L"Windows.Devices.Sensors.LightSensor", kIidLightSensorStatics},
};

constexpr int kRoInitMultithreaded = 1;

// ---- combase, loaded at run time ---------------------------------------------------

using RoInitializeFn = HRESULT(WINAPI*)(int);
using RoGetActivationFactoryFn = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
using WindowsCreateStringFn = HRESULT(WINAPI*)(const wchar_t*, UINT32, HSTRING*);
using WindowsDeleteStringFn = HRESULT(WINAPI*)(HSTRING);

template <typename F>
F proc(HMODULE m, const char* name) {
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(m, name)));
}

struct Combase {
    RoInitializeFn ro_initialize = nullptr;
    RoGetActivationFactoryFn get_factory = nullptr;
    WindowsCreateStringFn create_string = nullptr;
    WindowsDeleteStringFn delete_string = nullptr;

    bool load() {
        HMODULE m = LoadLibraryW(L"combase.dll");
        if (!m) return false;
        ro_initialize = proc<RoInitializeFn>(m, "RoInitialize");
        get_factory = proc<RoGetActivationFactoryFn>(m, "RoGetActivationFactory");
        create_string = proc<WindowsCreateStringFn>(m, "WindowsCreateString");
        delete_string = proc<WindowsDeleteStringFn>(m, "WindowsDeleteString");
        return ro_initialize && get_factory && create_string && delete_string;
    }
};

Combase g_combase;

template <typename T>
void release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// WinRT on the calling thread (a Java thread, a guest thread or the event thread): the
// multithreaded apartment, or whatever apartment the thread already has (RPC_E_CHANGED_MODE).
bool ro_init_thread() {
    thread_local bool done = false;
    if (done) return true;
    const HRESULT hr = g_combase.ro_initialize(kRoInitMultithreaded);
    done = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
    return done;
}

// ---- the sensors -------------------------------------------------------------------

struct SensorEventQueue;

// One of Windows' sensors, null when the PC has none of its kind.
struct Device {
    ISensorAbi* sensor = nullptr;
    uint32_t min_interval_ms = 0;  // MinimumReportInterval
    uint32_t interval_ms = 0;      // the ReportInterval it has now; 0: Windows' default, nobody listens
    int java_period = -1;          // microseconds Java's SensorManager reads it at; -1: it does not
};

// ASensor: what the list points to. An app holds these for the life of the process.
struct NdkSensor {
    Kind kind;
};

// The lock, the queues and the event thread's wake-up are never destroyed: the thread runs until
// the process is gone, past the destructors of main's statics.
std::mutex& g_lock = *new std::mutex;  // everything below, and every call into the sensor objects
bool g_probed = false;
Device g_devices[kKindCount];
NdkSensor g_ndk_sensors[kKindCount] = {{sensors::kAccelerometer}, {sensors::kGyroscope}, {sensors::kLight}};
void* g_list[kKindCount + 1] = {};  // ASensorList: an array of ASensor const*, those the PC has
int g_list_count = 0;
std::vector<SensorEventQueue*>& g_queues = *new std::vector<SensorEventQueue*>;
// The event thread: a sensor was enabled, or a rate changed.
std::condition_variable& g_wake = *new std::condition_variable;
bool g_thread_started = false;

// Asks Windows for its three sensors, once (under g_lock). A PC without one, a Windows without
// the API and Wine all end with none, and nothing is logged for a kind that is simply absent.
void probe_locked() {
    if (g_probed) return;
    g_probed = true;
    if (!g_combase.load() || !ro_init_thread()) return;
    for (int k = 0; k < kKindCount; ++k) {
        HSTRING name = nullptr;
        const std::wstring cls = kWinrt[k].runtime_class;
        if (FAILED(g_combase.create_string(cls.c_str(), static_cast<UINT32>(cls.size()), &name))) continue;
        ISensorStaticsAbi* statics = nullptr;
        HRESULT hr = g_combase.get_factory(name, kWinrt[k].statics, reinterpret_cast<void**>(&statics));
        g_combase.delete_string(name);
        if (FAILED(hr) || !statics) continue;
        ISensorAbi* sensor = nullptr;
        hr = statics->GetDefault(&sensor);
        release(statics);
        if (FAILED(hr) || !sensor) continue;
        Device& d = g_devices[k];
        d.sensor = sensor;
        if (FAILED(sensor->get_MinimumReportInterval(&d.min_interval_ms))) d.min_interval_ms = 0;
        g_list[g_list_count++] = &g_ndk_sensors[k];
        std::fprintf(stderr, "[win.apk] sensors: %s (at most every %u ms)\n",
                     sensors::describe(static_cast<Kind>(k)).name, static_cast<unsigned>(d.min_interval_ms));
    }
    std::fflush(stderr);
}

// The sensor's reading now, in Android's units and axes (under g_lock). False when Windows has
// none yet, which it may not right after the sensor wakes.
bool read_locked(Kind kind, float out[3]) {
    Device& d = g_devices[kind];
    if (!d.sensor || !ro_init_thread()) return false;
    IInspectable* reading = nullptr;
    if (FAILED(d.sensor->GetCurrentReading(&reading)) || !reading) return false;
    bool ok = false;
    if (kind == sensors::kAccelerometer) {
        IAccelerometerReading* r = nullptr;
        double x = 0, y = 0, z = 0;
        if (SUCCEEDED(reading->QueryInterface(kIidAccelReading, reinterpret_cast<void**>(&r))) && r) {
            ok = SUCCEEDED(r->get_AccelerationX(&x)) && SUCCEEDED(r->get_AccelerationY(&y)) &&
                 SUCCEEDED(r->get_AccelerationZ(&z));
            if (ok) sensors::accelerometer_values(x, y, z, out);
        }
        release(r);
    } else if (kind == sensors::kGyroscope) {
        IGyrometerReading* r = nullptr;
        double x = 0, y = 0, z = 0;
        if (SUCCEEDED(reading->QueryInterface(kIidGyrometerReading, reinterpret_cast<void**>(&r))) && r) {
            ok = SUCCEEDED(r->get_AngularVelocityX(&x)) && SUCCEEDED(r->get_AngularVelocityY(&y)) &&
                 SUCCEEDED(r->get_AngularVelocityZ(&z));
            if (ok) sensors::gyroscope_values(x, y, z, out);
        }
        release(r);
    } else {
        ILightSensorReading* r = nullptr;
        float lux = 0;
        if (SUCCEEDED(reading->QueryInterface(kIidLightSensorReading, reinterpret_cast<void**>(&r))) && r) {
            ok = SUCCEEDED(r->get_IlluminanceInLux(&lux));
            if (ok) out[0] = lux;
        }
        release(r);
    }
    release(reading);
    return ok;
}

// ---- the NDK's event queues ----------------------------------------------------------

// The shim's descriptor functions, which the guest's looper polls, and its clock.
struct GuestTimespec {
    int64_t sec;
    int64_t nsec;
};
struct ShimFd {
    int(WINAPK_GUEST_ABI* eventfd)(unsigned, int) = nullptr;
    int64_t(WINAPK_GUEST_ABI* read)(int, void*, size_t) = nullptr;
    int64_t(WINAPK_GUEST_ABI* write)(int, const void*, size_t) = nullptr;
    int(WINAPK_GUEST_ABI* close)(int) = nullptr;
    int(WINAPK_GUEST_ABI* looper_add_fd)(void*, int, int, int, void*, void*) = nullptr;
    int(WINAPK_GUEST_ABI* looper_remove_fd)(void*, int) = nullptr;
    int(WINAPK_GUEST_ABI* clock_gettime)(int, GuestTimespec*) = nullptr;
    bool ok = false;
};

const ShimFd& shim_fd() {
    static const ShimFd s = [] {
        ShimFd f;
        f.eventfd = reinterpret_cast<decltype(f.eventfd)>(winapk::mini_bionic_resolve("eventfd"));
        f.read = reinterpret_cast<decltype(f.read)>(winapk::mini_bionic_resolve("read"));
        f.write = reinterpret_cast<decltype(f.write)>(winapk::mini_bionic_resolve("write"));
        f.close = reinterpret_cast<decltype(f.close)>(winapk::mini_bionic_resolve("close"));
        f.looper_add_fd = reinterpret_cast<decltype(f.looper_add_fd)>(winapk::mini_bionic_resolve("ALooper_addFd"));
        f.looper_remove_fd =
            reinterpret_cast<decltype(f.looper_remove_fd)>(winapk::mini_bionic_resolve("ALooper_removeFd"));
        f.clock_gettime = reinterpret_cast<decltype(f.clock_gettime)>(winapk::mini_bionic_resolve("clock_gettime"));
        f.ok = f.eventfd && f.read && f.write && f.close && f.looper_add_fd && f.looper_remove_fd && f.clock_gettime;
        if (!f.ok) std::fprintf(stderr, "[win.apk] sensors: the shim's eventfd, ALooper or clock is missing\n");
        return f;
    }();
    return s;
}

constexpr int kEfdNonblock = 04000;     // EFD_NONBLOCK (O_NONBLOCK)
constexpr int kLooperEventInput = 1;    // ALOOPER_EVENT_INPUT
constexpr int kClockBoottime = 7;       // CLOCK_BOOTTIME
constexpr int kEinval = 22, kEagain = 11;

// elapsedRealtimeNanos, as guest code reads it.
int64_t boot_ns() {
    GuestTimespec ts{};
    if (!shim_fd().clock_gettime || shim_fd().clock_gettime(kClockBoottime, &ts) != 0) return 0;
    return ts.sec * 1000000000LL + ts.nsec;
}

// The event thread's own clock, for when events are due.
int64_t steady_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// ASensorEventQueue.
struct SensorEventQueue {
    int fd = -1;             // readable while events are pending
    void* looper = nullptr;  // the ALooper createEventQueue registered it on
    sensors::Subscription subs[kKindCount];
    sensors::EventRing ring;
};

bool known_queue_locked(const SensorEventQueue* q) {
    for (const SensorEventQueue* k : g_queues) {
        if (k == q) return true;
    }
    return false;
}

// The sensor's ReportInterval for those who listen now (under g_lock): the shortest period asked
// of it by Java and by the NDK's queues, or Windows' default when nobody listens.
void apply_interval_locked(Kind kind) {
    Device& d = g_devices[kind];
    if (!d.sensor) return;
    int shortest = d.java_period;
    for (const SensorEventQueue* q : g_queues) {
        const sensors::Subscription& s = q->subs[kind];
        if (s.on && (shortest < 0 || s.period < shortest)) shortest = s.period;
    }
    const uint32_t want = shortest < 0 ? 0 : sensors::report_interval_ms(shortest, d.min_interval_ms);
    if (want == d.interval_ms || !ro_init_thread()) return;
    if (SUCCEEDED(d.sensor->put_ReportInterval(want))) d.interval_ms = want;
}

// The event thread: reads each sensor a queue has a due event of, and writes the event into the
// queue. It sleeps until the next event is due, or for good while no queue has a sensor on.
void event_thread() {
    std::unique_lock<std::mutex> hold(g_lock);
    for (;;) {
        const int64_t now = steady_ns();
        int64_t next = 0;
        bool any = false;
        bool have[kKindCount] = {}, tried[kKindCount] = {};
        float values[kKindCount][3] = {};
        int64_t stamp = 0;
        for (SensorEventQueue* q : g_queues) {
            for (int k = 0; k < kKindCount; ++k) {
                sensors::Subscription& s = q->subs[k];
                if (!s.on) continue;
                const Kind kind = static_cast<Kind>(k);
                if (s.due(now)) {
                    if (!tried[k]) {
                        tried[k] = true;
                        have[k] = read_locked(kind, values[k]);
                        if (!stamp) stamp = boot_ns();
                    }
                    // No reading yet: asked again a period later.
                    if (!have[k]) {
                        s.next_ns = now + static_cast<int64_t>(s.period) * 1000;
                    } else if (s.take(kind, values[k], now)) {
                        const bool was_empty = q->ring.empty();
                        if (q->ring.push(sensors::make_event(kind, values[k], stamp)) && was_empty && q->fd >= 0) {
                            const uint64_t one = 1;
                            shim_fd().write(q->fd, &one, sizeof(one));
                        }
                    }
                }
                if (!any || s.next_ns < next) next = s.next_ns;
                any = true;
            }
        }
        if (!any) {
            g_wake.wait(hold);
        } else {
            const int64_t wait = next - steady_ns();
            if (wait > 0) g_wake.wait_for(hold, std::chrono::nanoseconds(wait));
        }
    }
}

void start_thread_locked() {
    if (g_thread_started) return;
    g_thread_started = true;
    std::thread(event_thread).detach();
}

struct SensorManager {
    int unused = 0;
};
SensorManager g_manager;

// The kind of an ASensor the list gave out; false for any other pointer.
bool kind_of(const void* sensor, Kind* kind) {
    for (int k = 0; k < kKindCount; ++k) {
        if (sensor == &g_ndk_sensors[k]) {
            *kind = static_cast<Kind>(k);
            return true;
        }
    }
    return false;
}

WINAPK_GUEST_ABI SensorManager* ASensorManager_getInstance() { return &g_manager; }
WINAPK_GUEST_ABI SensorManager* ASensorManager_getInstanceForPackage(const char*) { return &g_manager; }
WINAPK_GUEST_ABI int ASensorManager_getSensorList(SensorManager*, void*** list) {
    std::lock_guard<std::mutex> hold(g_lock);
    probe_locked();
    if (list) *list = g_list;
    return g_list_count;
}
// No sensor comes and goes while the app runs.
WINAPK_GUEST_ABI int64_t ASensorManager_getDynamicSensorList(SensorManager*, void*** list) {
    static void* none[1] = {nullptr};
    if (list) *list = none;
    return 0;
}
WINAPK_GUEST_ABI const void* ASensorManager_getDefaultSensor(SensorManager*, int type) {
    std::lock_guard<std::mutex> hold(g_lock);
    probe_locked();
    Kind kind;
    if (!sensors::kind_of_type(type, &kind) || !g_devices[kind].sensor) return nullptr;
    return &g_ndk_sensors[kind];
}
// None of them wakes the device.
WINAPK_GUEST_ABI const void* ASensorManager_getDefaultSensorEx(SensorManager* manager, int type, bool wake_up) {
    return wake_up ? nullptr : ASensorManager_getDefaultSensor(manager, type);
}
// As ASensorManager_createEventQueue does: the queue's descriptor on the looper, with the
// caller's ident, callback and data.
WINAPK_GUEST_ABI SensorEventQueue* ASensorManager_createEventQueue(SensorManager*, void* looper, int ident,
                                                                   void* callback, void* data) {
    auto* q = new SensorEventQueue;
    const ShimFd& s = shim_fd();
    if (s.ok) {
        q->fd = s.eventfd(0, kEfdNonblock);
        if (q->fd >= 0 && looper) {
            q->looper = looper;
            s.looper_add_fd(looper, q->fd, ident, kLooperEventInput, callback, data);
        }
    }
    std::lock_guard<std::mutex> hold(g_lock);
    g_queues.push_back(q);
    return q;
}
WINAPK_GUEST_ABI int ASensorManager_destroyEventQueue(SensorManager*, SensorEventQueue* queue) {
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!known_queue_locked(queue)) return -kEinval;
        for (size_t i = 0; i < g_queues.size(); ++i) {
            if (g_queues[i] == queue) {
                g_queues.erase(g_queues.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
        for (int k = 0; k < kKindCount; ++k) {
            if (queue->subs[k].on) apply_interval_locked(static_cast<Kind>(k));
        }
    }
    if (queue->looper) shim_fd().looper_remove_fd(queue->looper, queue->fd);
    if (queue->fd >= 0) shim_fd().close(queue->fd);
    delete queue;
    return 0;
}

// A sensor the list did not give out, or a queue that is not one: BAD_VALUE (-EINVAL), as the
// NDK's checks and the sensor service's answer to a bad handle.
int enable(SensorEventQueue* queue, const void* sensor, int requested_us) {
    Kind kind;
    if (!kind_of(sensor, &kind)) return -kEinval;
    std::lock_guard<std::mutex> hold(g_lock);
    if (!known_queue_locked(queue) || !g_devices[kind].sensor) return -kEinval;
    queue->subs[kind].enable(sensors::period_us(requested_us, g_devices[kind].min_interval_ms), steady_ns());
    apply_interval_locked(kind);
    start_thread_locked();
    g_wake.notify_all();
    return 0;
}
WINAPK_GUEST_ABI int ASensorEventQueue_enableSensor(SensorEventQueue* queue, const void* sensor) {
    return enable(queue, sensor, sensors::kDefaultPeriodUs);
}
// The batching latency is a hint a sensor without a FIFO has no use for; a negative one is
// refused, as a negative period is (ASensorEventQueue_registerSensor's own checks).
WINAPK_GUEST_ABI int ASensorEventQueue_registerSensor(SensorEventQueue* queue, const void* sensor, int32_t period_us,
                                                      int64_t latency_us) {
    if (period_us < 0 || latency_us < 0) return -kEinval;
    return enable(queue, sensor, period_us);
}
// The rate of a sensor this queue has enabled; of another, an error.
WINAPK_GUEST_ABI int ASensorEventQueue_setEventRate(SensorEventQueue* queue, const void* sensor, int32_t period_us) {
    Kind kind;
    if (!kind_of(sensor, &kind) || period_us < 0) return -kEinval;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        if (!known_queue_locked(queue) || !queue->subs[kind].on) return -kEinval;
    }
    return enable(queue, sensor, period_us);
}
WINAPK_GUEST_ABI int ASensorEventQueue_disableSensor(SensorEventQueue* queue, const void* sensor) {
    Kind kind;
    if (!kind_of(sensor, &kind)) return -kEinval;
    std::lock_guard<std::mutex> hold(g_lock);
    if (!known_queue_locked(queue)) return -kEinval;
    queue->subs[kind].disable();
    apply_interval_locked(kind);
    return 0;
}
// 1 with events to read, 0 with none.
WINAPK_GUEST_ABI int ASensorEventQueue_hasEvents(SensorEventQueue* queue) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (!known_queue_locked(queue)) return -kEinval;
    return queue->ring.empty() ? 0 : 1;
}
// How many events were read; with none to read -EAGAIN, the answer of the service's socket.
WINAPK_GUEST_ABI int64_t ASensorEventQueue_getEvents(SensorEventQueue* queue, sensors::Event* events, size_t count) {
    std::lock_guard<std::mutex> hold(g_lock);
    if (!known_queue_locked(queue) || !events) return -kEinval;
    const size_t n = queue->ring.pop(events, count);
    if (queue->ring.empty() && queue->fd >= 0) {
        uint64_t drained = 0;  // the descriptor is readable only while events are pending
        shim_fd().read(queue->fd, &drained, sizeof(drained));
    }
    return n ? static_cast<int64_t>(n) : -kEagain;
}
// None of the three reports additional info (Sensor.isAdditionalInfoSupported is false).
WINAPK_GUEST_ABI int sensor_einval() { return -kEinval; }
WINAPK_GUEST_ABI int sensor_zero() { return 0; }

// What is asked of a sensor; of a pointer that is none, nothing.
WINAPK_GUEST_ABI const char* ASensor_getName(const void* sensor) {
    Kind kind;
    return kind_of(sensor, &kind) ? sensors::describe(kind).name : nullptr;
}
WINAPK_GUEST_ABI const char* ASensor_getVendor(const void* sensor) {
    Kind kind;
    return kind_of(sensor, &kind) ? sensors::kVendor : nullptr;
}
WINAPK_GUEST_ABI const char* ASensor_getStringType(const void* sensor) {
    Kind kind;
    return kind_of(sensor, &kind) ? sensors::describe(kind).string_type : nullptr;
}
WINAPK_GUEST_ABI int ASensor_getType(const void* sensor) {
    Kind kind;
    return kind_of(sensor, &kind) ? sensors::describe(kind).type : 0;
}
WINAPK_GUEST_ABI float ASensor_getResolution(const void* sensor) {
    Kind kind;
    return kind_of(sensor, &kind) ? sensors::describe(kind).resolution : 0.0f;
}
WINAPK_GUEST_ABI int ASensor_getMinDelay(const void* sensor) {
    Kind kind;
    if (!kind_of(sensor, &kind)) return 0;
    std::lock_guard<std::mutex> hold(g_lock);
    return sensors::min_delay_us(kind, g_devices[kind].min_interval_ms);
}
WINAPK_GUEST_ABI int ASensor_getReportingMode(const void* sensor) {
    Kind kind;
    return kind_of(sensor, &kind) ? sensors::describe(kind).reporting_mode : 0;
}
WINAPK_GUEST_ABI int ASensor_getHandle(const void* sensor) {
    Kind kind;
    return kind_of(sensor, &kind) ? sensors::handle_of(kind) : 0;
}

struct Function {
    const char* name;
    void* fn;
};
#define WINAPK_SENSOR(fn) {#fn, reinterpret_cast<void*>(&fn)}
#define WINAPK_SENSOR_AS(name, fn) {name, reinterpret_cast<void*>(&fn)}
const Function kFunctions[] = {
    WINAPK_SENSOR(ASensorManager_getInstance),
    WINAPK_SENSOR(ASensorManager_getInstanceForPackage),
    WINAPK_SENSOR(ASensorManager_getSensorList),
    WINAPK_SENSOR(ASensorManager_getDynamicSensorList),
    WINAPK_SENSOR(ASensorManager_getDefaultSensor),
    WINAPK_SENSOR(ASensorManager_getDefaultSensorEx),
    WINAPK_SENSOR(ASensorManager_createEventQueue),
    WINAPK_SENSOR(ASensorManager_destroyEventQueue),
    WINAPK_SENSOR(ASensorEventQueue_enableSensor),
    WINAPK_SENSOR(ASensorEventQueue_registerSensor),
    WINAPK_SENSOR(ASensorEventQueue_setEventRate),
    WINAPK_SENSOR(ASensorEventQueue_disableSensor),
    WINAPK_SENSOR(ASensorEventQueue_hasEvents),
    WINAPK_SENSOR_AS("ASensorEventQueue_requestAdditionalInfoEvents", sensor_einval),
    WINAPK_SENSOR(ASensorEventQueue_getEvents),
    WINAPK_SENSOR(ASensor_getName),
    WINAPK_SENSOR(ASensor_getVendor),
    WINAPK_SENSOR(ASensor_getStringType),
    WINAPK_SENSOR(ASensor_getType),
    WINAPK_SENSOR(ASensor_getMinDelay),
    // No FIFO, no wake-up sensor, no direct channel.
    WINAPK_SENSOR_AS("ASensor_getFifoMaxEventCount", sensor_zero),
    WINAPK_SENSOR_AS("ASensor_getFifoReservedEventCount", sensor_zero),
    WINAPK_SENSOR(ASensor_getReportingMode),
    WINAPK_SENSOR_AS("ASensor_isWakeUpSensor", sensor_zero),
    WINAPK_SENSOR_AS("ASensor_isDirectChannelTypeSupported", sensor_zero),
    WINAPK_SENSOR_AS("ASensor_getHighestDirectReportRateLevel", sensor_zero),
    WINAPK_SENSOR(ASensor_getHandle),
    WINAPK_SENSOR(ASensor_getResolution),
};

// ---- com.macapk.loader.HostSensors ---------------------------------------------------

// {type, minDelayUs, reportingMode} of each sensor the PC has, in the list's order.
jintArray JNICALL Sensors_catalog(JNIEnv* env, jclass) {
    jint out[kKindCount * 3];
    jsize n = 0;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        probe_locked();
        for (int k = 0; k < kKindCount; ++k) {
            if (!g_devices[k].sensor) continue;
            const Kind kind = static_cast<Kind>(k);
            out[n++] = sensors::describe(kind).type;
            out[n++] = sensors::min_delay_us(kind, g_devices[k].min_interval_ms);
            out[n++] = sensors::describe(kind).reporting_mode;
        }
    }
    jintArray array = env->NewIntArray(n);
    if (array && n > 0) env->SetIntArrayRegion(array, 0, n, out);
    return array;
}

// {maxRange, resolution} of the sensor of `type`; null for a type there is no sensor of.
jfloatArray JNICALL Sensors_range(JNIEnv* env, jclass, jint type) {
    Kind kind;
    if (!sensors::kind_of_type(type, &kind)) return nullptr;
    const jfloat out[2] = {sensors::describe(kind).max_range, sensors::describe(kind).resolution};
    jfloatArray array = env->NewFloatArray(2);
    if (array) env->SetFloatArrayRegion(array, 0, 2, out);
    return array;
}

jstring JNICALL Sensors_name(JNIEnv* env, jclass, jint type) {
    Kind kind;
    return sensors::kind_of_type(type, &kind) ? env->NewStringUTF(sensors::describe(kind).name) : nullptr;
}

// Java's SensorManager listens to the sensor of `type` every `period_us` microseconds, or, with
// a negative period, no longer does.
void JNICALL Sensors_setRate(JNIEnv*, jclass, jint type, jint period_us) {
    Kind kind;
    if (!sensors::kind_of_type(type, &kind)) return;
    std::lock_guard<std::mutex> hold(g_lock);
    probe_locked();
    Device& d = g_devices[kind];
    if (!d.sensor) return;
    d.java_period = period_us < 0 ? -1 : sensors::period_us(period_us, d.min_interval_ms);
    apply_interval_locked(kind);
}

// The reading now into `out`: how many values, 0 when there is none.
jint JNICALL Sensors_read(JNIEnv* env, jclass, jint type, jfloatArray out) {
    Kind kind;
    if (!out || !sensors::kind_of_type(type, &kind)) return 0;
    float values[3] = {};
    {
        std::lock_guard<std::mutex> hold(g_lock);
        probe_locked();
        if (!read_locked(kind, values)) return 0;
    }
    const jsize n = sensors::describe(kind).values;
    if (env->GetArrayLength(out) < n) return 0;
    env->SetFloatArrayRegion(out, 0, n, values);
    return n;
}

constexpr const char* kCls = "com.macapk.loader.HostSensors";

const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE(kCls, "nativeCatalog", "()[I", Sensors_catalog),
    WINAPK_HOST_NATIVE(kCls, "nativeRange", "(I)[F", Sensors_range),
    WINAPK_HOST_NATIVE(kCls, "nativeName", "(I)Ljava/lang/String;", Sensors_name),
    WINAPK_HOST_NATIVE(kCls, "nativeSetRate", "(II)V", Sensors_setRate),
    WINAPK_HOST_NATIVE(kCls, "nativeRead", "(I[F)I", Sensors_read),
};

}  // namespace

void* native_sensor_resolve(const char* name) {
    if (std::strncmp(name, "ASensor", 7) != 0) return nullptr;
    for (const Function& f : kFunctions) {
        if (std::strcmp(name, f.name) == 0) return f.fn;
    }
    return nullptr;
}

HostMethods native_sensor_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

}  // namespace winapk::host
