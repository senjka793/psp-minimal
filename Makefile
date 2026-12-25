# PSP Minimal - top level build (needs pspdev + psp-cfw-sdk; run in Docker if you have no toolchain)
APPS    := launcher settings downloader overclock files media saves ftp
PLUGINS := pspmenu telemetry

all: common apps plugins

common:
	$(MAKE) -C common

apps: common
	@for a in $(APPS); do echo "== app $$a =="; $(MAKE) -C apps/$$a || exit 1; done

plugins:
	@for p in $(PLUGINS); do echo "== plugin $$p =="; $(MAKE) -C plugins/$$p || exit 1; done

clean:
	$(MAKE) -C common clean
	@for a in $(APPS); do $(MAKE) -C apps/$$a clean; done
	@for p in $(PLUGINS); do $(MAKE) -C plugins/$$p clean; done

.PHONY: all common apps plugins clean
