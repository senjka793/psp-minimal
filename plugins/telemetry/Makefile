# PSP Minimal - in-game telemetry overlay (FPS, CPU load estimate, clocks,
# battery temperature), kernel PRX for ARK-5.
TARGET = pspmin_tel
OBJS = src/main.o

BUILD_PRX = 1
USE_KERNEL_LIBS = 1
USE_KERNEL_LIBC = 1
PSP_FW_VERSION = 661
CFLAGS = -Os -G0 -Wall -Wextra -Wno-unused-parameter -fno-builtin -fno-pic -mno-gpopt -std=gnu99 \
         -I../../common/include
ASFLAGS = $(CFLAGS)
LDFLAGS = -nostartfiles
LIBS = -lpspsystemctrl_kernel -lpspinit_kernel_660 -lpspsysmem_kernel_660 \
       -lpspmodulemgr_kernel_660 -lpsploadcore_kernel_660 \
       -lpspctrl_driver -lpspdisplay_driver -lpsppower_driver

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build_prx.mak
