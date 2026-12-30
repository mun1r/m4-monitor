/* AppleSMC read-only fan tachometers (no target speeds or fan controls).
 * Uses undocumented AppleSMC user-client selector 2, 80-byte key data struct,
 * command 9 (GetKeyInfo) / 5 (ReadKey), and keys FNum / F<i>Ac / F<i>Mx.
 * Readings >= 20000 RPM are rejected as sensor sanity ceiling. */
#include "sampler.h"
#include "sampler_internal.h"
#include <math.h>
#include <string.h>

static FanReading fan = {-1, -1};
static double last_refresh = -1000;

#ifdef __APPLE__
typedef struct {
    char major, minor, build, reserved[1];
    uint16_t release;
} SMcVers;
typedef struct {
    uint16_t version, length;
    uint32_t cpuPLimit, gpuPLimit, memPLimit;
} SMcPLimit;
typedef struct {
    uint32_t dataSize, dataType;
    uint8_t dataAttributes;
} SMcKeyInfo;
typedef struct {
    uint32_t key;
    SMcVers vers;
    SMcPLimit pLimitData;
    SMcKeyInfo keyInfo;
    uint8_t result, status, data8;
    uint32_t data32;
    uint8_t bytes[32];
} SMcKeyData;
_Static_assert(sizeof(SMcKeyData) == 80, "SMC key data must be 80 bytes");

static io_connect_t smc_conn = 0;
static void smc_close(void) {
    if (smc_conn != 0) {
        IOServiceClose(smc_conn);
        smc_conn = 0;
    }
}
static uint32_t smc_fourcc(const char s[4]) {
    return ((uint32_t)(uint8_t)s[0] << 24) | ((uint32_t)(uint8_t)s[1] << 16) |
           ((uint32_t)(uint8_t)s[2] << 8) | (uint32_t)(uint8_t)s[3];
}
static int smc_call(SMcKeyData *in, SMcKeyData *out) {
    if (smc_conn == 0) return 0;
    size_t out_sz = sizeof(*out);
    memset(out, 0, sizeof(*out));
    kern_return_t kr = IOConnectCallStructMethod(smc_conn, 2, in, sizeof(*in),
                                                 out, &out_sz);
    return kr == KERN_SUCCESS && out_sz == sizeof(*out) && out->result == 0;
}
static int smc_open(void) {
    if (smc_conn != 0) return 1;
    io_service_t svc = IOServiceGetMatchingService(
        PROBE_IO_MAIN_PORT, IOServiceMatching("AppleSMC"));
    if (svc == 0) return 0;
    io_connect_t conn = 0;
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), 0, &conn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS || conn == 0) return 0;
    smc_conn = conn;
    return 1;
}

static double read_key(const char key[4]) {
    SMcKeyData in = {0}, out;
    in.key = smc_fourcc(key);
    in.data8 = 9; /* GetKeyInfo */
    if (!smc_call(&in, &out)) return -1;
    uint32_t type = out.keyInfo.dataType, size = out.keyInfo.dataSize;
    if (size == 0 || size > sizeof(out.bytes)) return -1;
    in.keyInfo.dataSize = size;
    in.data8 = 5; /* ReadKey */
    if (!smc_call(&in, &out)) return -1;
    if (type == smc_fourcc("ui8 ") && size == 1) return out.bytes[0];
    if (type == smc_fourcc("fpe2") && size == 2)
        return (out.bytes[0] * 256 + out.bytes[1]) / 4.0;
    if (type == smc_fourcc("flt ") && size == sizeof(float)) {
        float value;
        memcpy(&value, out.bytes, sizeof(value));
        if (isfinite(value)) return value;
    }
    return -1;
}
#endif

void probe_fan_on_wake(void) {
#ifdef __APPLE__
    smc_close();
#endif
    fan = (FanReading){-1, -1};
    last_refresh = -1000;
}

FanReading probe_fan(void) {
    double now = probe_continuous_seconds();
    if (now < 0) return (FanReading){-1, -1};
    if (now - last_refresh < 6) return fan;
    last_refresh = now;
    fan = (FanReading){-1, -1};
#ifdef __APPLE__
    if (!smc_open()) return fan;
    double count = read_key("FNum");
    if (count >= 1 && count <= 10 && count == floor(count)) {
        /* Select the fastest readable fan and its own maximum.
         * On equal RPM, prefer a fan whose maximum is readable. */
        double best = -1;
        char key[] = "F0Ac";
        for (int i = 0; i < count; i++) {
            key[1] = (char)('0' + i);
            double rpm = read_key(key);
            if (rpm < 0 || rpm >= 20000 || rpm < best) continue;
            if (rpm == best && fan.max > 0) continue;
            char max_key[4] = {'F', key[1], 'M', 'x'};
            double max = read_key(max_key);
            int64_t max_rpm = max > 0 && max < 20000 ? (int64_t)(max + 0.5) : -1;
            if (rpm == best && max_rpm <= 0) continue;
            best = rpm;
            fan.rpm = (int64_t)(rpm + 0.5);
            fan.max = max_rpm;
        }
    }
    if (fan.rpm < 0) smc_close();
#endif
    return fan;
}
