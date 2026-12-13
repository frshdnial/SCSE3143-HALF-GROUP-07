/* client.h - Process 3 internals (Member 4) */
#ifndef CLIENT_H
#define CLIENT_H
#include "broker_client.h"
int  harness_corrupt(void);                 /* forged/corrupted packets; returns how many INVALID messages were ACCEPTED */
int  harness_deadlock(int use_fix);         /* returns number of deadlocks detected */
void harness_demo(volatile int *stop);      /* runs the DEMO[] timeline through the broker */
#endif
