ifndef QCONFIG
QCONFIG=qconfig.mk
endif
include $(QCONFIG)

# where to install the binary on the target
INSTALLDIR=usr/bin

define PINFO
PINFO DESCRIPTION=iSpray sensor_node test (Member 1)
endef

# keep the same program name so your launch configuration still works
NAME=SCSE3143-HALF-GROUP-07
USEFILE=$(PROJECT_ROOT)/$(NAME).use

# --- Member 1 sources (replaces the old SCSE3143-HALF-GROUP-07.c) ---
EXTRA_SRCVPATH += $(PROJECT_ROOT)/proc1_sensor_actuator
EXTRA_INCVPATH += $(PROJECT_ROOT)/common
SRCS = main_member1_test.c sensor_node.c sensor_uplink.c actuator_stub.c

# math library for sin() / exp()
LIBS += m

include $(MKFILES_ROOT)/qtargets.mk