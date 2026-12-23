# Shared makefile for PSP Minimal user-mode apps (PSPSDK).
# Usage: set TARGET and PSP_EBOOT_TITLE, then: include ../app.mk
PSPSDK := $(shell psp-config --pspsdk-path)

OBJS      = src/main.o
BUILD_PRX = 1
PSP_FW_VERSION = 661
EXTRA_TARGETS  = EBOOT.PBP

CFLAGS += -O2 -G0 -Wall -Wextra -Wno-unused-parameter -Wno-stringop-truncation \
          -I../../common/include -I$(PSPSDK)/include
ASFLAGS += $(CFLAGS)
LIBS += -L../../common -lpspmin -lz -lpspdisplay -lpspctrl -lpsppower -lpsprtc -lpspwlan \
        -lpspsystemctrl_user -larkctrl \
        -lpsputility -lpspnet -lpspnet_inet -lpspnet_apctl -lpspnet_resolver \
        -lpspaudio -lpspmp3 -lpspmpeg -lm

include $(PSPSDK)/lib/build.mak
