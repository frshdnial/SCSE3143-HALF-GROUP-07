/* roles.h - entry points of the three processes (selected by argv[1] in main.c). */
#ifndef ROLES_H
#define ROLES_H
int  node_main(int argc, char **argv);      /* Process 1: sensor + actuator + watchdog         (M1 + M2 + M4) */
int  broker_main(int argc, char **argv);    /* Process 2: ipc_security_broker                  (M3) */
int  client_main(int argc, char **argv);    /* Process 3: telemetry_genai_client + harness     (M4) */
int  member1_test_main(int argc, char **argv);  /* stand-alone Member 1 test driver (sensor + stub actuator) */
void broker_request_stop(void);
#endif
