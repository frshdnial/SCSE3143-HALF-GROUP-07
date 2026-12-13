/* demo_timeline.h - the scripted fault-injection timeline used by BOTH
 *   - node --selftest   (Process 1 alone, no broker needed: runs the steps it can do locally), and
 *   - client --scenario demo (Process 3 harness: drives the same steps through the broker as ROLE_TESTER).
 * Times are milliseconds after the scenario starts. Edit freely, but keep it sorted by t_ms. */
#ifndef DEMO_TIMELINE_H
#define DEMO_TIMELINE_H
typedef enum { DA_PLUME, DA_HOG, DA_HYD, DA_STALL, DA_SFAULT, DA_CORRUPT, DA_UNAUTH, DA_PLANNER, DA_END } demo_act_t;
typedef struct { int t_ms; demo_act_t act; int a, b; const char *label; } demo_step_t;

/* DA_PLUME a=samples | DA_HOG a=ms | DA_HYD a=HYD_* b=samples | DA_STALL a=ms | DA_SFAULT a=fault_t b=samples */
static const demo_step_t DEMO[] = {
    {  1500, DA_PLUME,   25, 0, "PM plume #1 (normal anomaly path)" },
    {  3500, DA_HOG,   3000, 0, "CPU saturation window #1 (prio-30 hog, 3 s)" },
    {  4000, DA_PLUME,   25, 0, "PM plume #2 (during hog)" },
    {  8000, DA_PLUME,   25, 0, "PM plume #3 (after hog)" },
    {  9500, DA_HYD,      1, 12, "hydraulic OVERPRESSURE (>90 bar)" },
    { 11500, DA_HYD,      3, 10, "motor OVER-CURRENT (>15 A)" },
    { 13500, DA_HYD,      2, 12, "TANK LOW (<10 %)" },
    { 16500, DA_STALL,  700, 0, "sensor thread hangs 700 ms (watchdog test)" },
    { 18500, DA_HOG,   2500, 0, "CPU saturation window #2 (2.5 s)" },
    { 19000, DA_PLUME,   25, 0, "PM plume #4 (during hog)" },
    { 22000, DA_SFAULT,   1, 10, "sensor DROPOUT x10" },
    { 23000, DA_SFAULT,   3, 5,  "sensor SPIKE x5" },
    { 24500, DA_CORRUPT,  0, 0, "corrupted / forged IPC packets (client only)" },
    { 26500, DA_UNAUTH,   0, 0, "dashboard role tries to command the sprayers (client only)" },
    { 27500, DA_PLANNER,  0, 0, "authorised planner spray command (client only)" },
    { 29500, DA_END,      0, 0, "end" },
};
#define DEMO_N ((int)(sizeof DEMO / sizeof DEMO[0]))
#endif
