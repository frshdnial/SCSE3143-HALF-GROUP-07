#include "ispray_hog.h"
#include "ispray_util.h"
#include <stdlib.h>

#define MAXHOG 16
static pthread_t hogs[MAXHOG]; static int nh;
static pthread_mutex_t hm = PTHREAD_MUTEX_INITIALIZER;

static void *hog(void *a) {
    ispray_set_name("cpu_hog");
    TRACE_MARKF(11, "cpu_hog START %d ms (prio %d)", (int)(intptr_t)a, PRIO_HOG);
    uint64_t until = ispray_now_ns() + (uint64_t)(intptr_t)a * 1000000ull;
    volatile unsigned x = 0;
    while (ispray_now_ns() < until) { for (int i = 0; i < 1000; i++) x += (unsigned)i; }   /* pure CPU, never blocks */
    TRACE_MARK(12, "cpu_hog END");
    return NULL;
}
void hog_run_async(int ms) {
    pthread_mutex_lock(&hm);
    if (nh < MAXHOG && ispray_spawn(&hogs[nh], hog, (void *)(intptr_t)ms, PRIO_HOG) == 0) nh++;
    pthread_mutex_unlock(&hm);
}
void hog_wait_all(void) {
    pthread_mutex_lock(&hm);
    for (int i = 0; i < nh; i++) pthread_join(hogs[i], NULL);
    nh = 0; pthread_mutex_unlock(&hm);
}
