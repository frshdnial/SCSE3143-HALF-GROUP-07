/* ispray_hog.h - CPU-saturation stress trigger (Member 4's fault-injection harness, used by node self-test too).
 * Spawns a SCHED_FIFO thread at PRIO_HOG (30) that busy-loops for `ms`.  It outranks the aggregator (10) and is
 * outranked by sensor/actuator, so it is the classic "medium priority" thread of the priority-inversion scenario.
 * On QNX give the VM ONE CPU (or run both processes with `on -C 0`) so the hog really competes for the same core. */
#ifndef ISPRAY_HOG_H
#define ISPRAY_HOG_H
void hog_run_async(int ms);     /* returns immediately; the hog ends by itself */
void hog_wait_all(void);        /* join all hogs started so far */
#endif
