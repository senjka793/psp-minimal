PSPSDK := $(shell psp-config --pspsdk-path)
CC     := psp-gcc
AR     := psp-ar
CFLAGS := -O2 -G0 -Wall -Wextra -Wno-unused-parameter -Iinclude -I$(PSPSDK)/include

OBJS := src/pm_config.o src/pm_fs.o src/pm_sha256.o src/pm_font.o src/pm_gfx.o \
        src/pm_input.o src/pm_i18n.o src/pm_plugins.o src/pm_catalog.o \
        src/pm_update.o src/pm_zip.o src/pm_textin.o src/pm_net.o src/pm_http.o \
        src/pm_ftpc.o src/pm_ftps.o src/pm_httpd.o src/pm_wav.o src/pm_ark.o \
        src/pm_shade.o src/pm_png.o src/pm_power.o

all: libpspmin.a

libpspmin.a: $(OBJS)
	$(AR) rcs $@ $(OBJS)

%.o: %.c include/pspmin.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) libpspmin.a
