/* ispray_common.h - shared by all members. AGREE ON CHANGES WITH THE GROUP.
 * Project: SCSE3143 iSpray edge controller on QNX Neutrino (SIL) */
#ifndef ISPRAY_COMMON_H
#define ISPRAY_COMMON_H
#include <stdint.h>
#include <stddef.h>
#include "qnx_compat.h"

/* ---- names ---- */
#define BROKER_NAME        "ispray_broker"      /* name_attach() by Member 3 */

/* ---- SCHED_FIFO priorities (Table 3 in the report) ---- */
#define PRIO_WATCHDOG      62
#define PRIO_ACTUATOR      60
#define PRIO_SENSOR        50
#define PRIO_UPLINK        40
#define PRIO_HOG           30
#define PRIO_PLANNER       12
#define PRIO_AGGREGATOR    10

/* ---- timing (1 simulated minute = 100 ms) ---- */
#define SENSOR_PERIOD_MS   100
#define SENSOR_DEADLINE_MS 100
#define ACTUATOR_DEADLINE_MS 50

/* ---- iSpray thresholds (Cheng et al. 2022, Sec. 7.1) ---- */
#define PM25_THRESHOLD     35.0f   /* ug/m3 */
#define PM10_THRESHOLD     40.0f   /* ug/m3 */

/* ---- pulse codes (range _PULSE_CODE_MINAVAIL .. 127) ---- */
#define PULSE_TIMER        (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_ANOMALY      (_PULSE_CODE_MINAVAIL + 2)  /* value = sample seq */
#define PULSE_STOP         (_PULSE_CODE_MINAVAIL + 3)

/* ---- roles for the broker's access policy ---- */
enum { ROLE_SENSOR = 1, ROLE_ACTUATOR = 2, ROLE_DASHBOARD = 3 };

/* ---- telemetry message (sensor -> broker). Member 3 validates it. ---- */
#define MSG_TELEMETRY      0x2001   /* > _IO_MAX so it is safe with dispatch */
typedef struct {
    uint16_t type;          /* MSG_TELEMETRY */
    uint16_t role;          /* ROLE_* */
    uint32_t seq;           /* strictly increasing per sender (anti-replay) */
    uint64_t t_ns;          /* CLOCK_MONOTONIC timestamp */
    float    pm25, pm10, at, rh, ap, ws, wd;
    uint8_t  flags;         /* SF_* bits */
    uint8_t  pad[3];
    uint32_t token;         /* ispray_token(role, seq) */
    uint32_t crc;           /* CRC-32 of all bytes before this field */
} telemetry_msg_t;

/* ---- tiny integrity/auth helpers (SIL grade; use HMAC-SHA256 + TLS in production) ---- */
static inline uint32_t ispray_crc32(const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data; uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (-(int32_t)(c & 1))); }
    return ~c;
}
static inline uint32_t ispray_token(uint16_t role, uint32_t seq) {
    static const char key[] = "ISPRAY-SIL-KEY-G07";       /* shared secret (change per group) */
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof key - 1; i++) { h ^= (uint8_t)key[i]; h *= 16777619u; }
    h ^= role; h *= 16777619u;
    for (int i = 0; i < 4; i++) { h ^= (seq >> (8 * i)) & 0xFF; h *= 16777619u; }
    return h;
}
#endif
