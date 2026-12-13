ifndef QCONFIG
QCONFIG=qconfig.mk
endif
include $(QCONFIG)

# where to install the binary on the target
INSTALLDIR=usr/bin

define PINFO
PINFO DESCRIPTION=iSpray edge controller - node, broker and client roles - SCSE3143 Group 07
endef

# keep the same program name so your launch configuration still works
NAME=SCSE3143-HALF-GROUP-07
USEFILE=$(PROJECT_ROOT)/$(NAME).use

# ---- sources (one binary, role chosen by argv[1]: node | broker | client | sensor-test) ----
EXTRA_SRCVPATH += $(PROJECT_ROOT)/common \
                  $(PROJECT_ROOT)/proc1_sensor_actuator \
                  $(PROJECT_ROOT)/proc2_ipc_security_broker \
                  $(PROJECT_ROOT)/proc3_telemetry_genai
EXTRA_INCVPATH += $(PROJECT_ROOT)/common \
                  $(PROJECT_ROOT)/proc1_sensor_actuator \
                  $(PROJECT_ROOT)/proc3_telemetry_genai

SRCS = main.c \
       broker_client.c ispray_hog.c \
       sensor_node.c sensor_uplink.c hydraulic_sim.c actuator_stub.c main_member1_test.c \
       actuator_ctrl.c watchdog.c node_link.c node_main.c \
       broker.c \
       local_aggregator.c client_main.c harness.c

# libm: sin()/exp();  libsocket: UDP bridge to the host dashboard
LIBS += m socket

# System Profiler user markers (TraceEvent) so each .kev shows MODE banners, TORN READ, mutex-blocked,
# cpu_hog and broker REJECT events.  ON by default.  Switch off with:  make ISPRAY_TRACE=0
ISPRAY_TRACE ?= 1
ifneq ($(ISPRAY_TRACE),0)
CCFLAGS += -DISPRAY_TRACE
endif

include $(MKFILES_ROOT)/qtargets.mk
