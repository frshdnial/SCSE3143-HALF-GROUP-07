/* node_link.h - Process 1's link to the ipc_security_broker (Member 2 side of the IPC contract).
 *   status thread  (prio 40): MsgSend(MSG_ACT_STATUS) every 200 ms (hydraulics + actuator WCET)
 *   ctl-rx thread  (prio 42): subscribes to TOPIC_CMD / TOPIC_CTRL with a sigevent; the broker's MsgDeliverEvent()
 *                             wakes it with PULSE_CMD / PULSE_CTRL, it then MsgSend(MSG_FETCH)es the command and
 *                             forwards it to actuator_post_cmd() or to the fault-injection hooks.
 * Neither thread is on the hard real-time path: a slow or dead broker can never block sensor/actuator. */
#ifndef NODE_LINK_H
#define NODE_LINK_H
#include <stdio.h>
int  node_link_start(void);
void node_link_stop(void);
void node_link_print(FILE *f);
#endif
