CC_ARM    ?= arm-linux-gnueabihf-gcc
STRIP_ARM ?= arm-linux-gnueabihf-strip
CC_HOST   ?= gcc
CFLAGS    := -std=c99 -O2 -Wall -Wextra

.PHONY: all host test screenshots clean

all: bootmenu

bootmenu: bootmenu.c
	$(CC_ARM) $(CFLAGS) -static -o $@ $<
	$(STRIP_ARM) $@

bootmenu-host: bootmenu.c
	$(CC_HOST) $(CFLAGS) -DHOST_PREVIEW -o $@ $<

test: bootmenu-host
	./bootmenu-host --run-tests

screenshots: bootmenu-host
	mkdir -p ../screenshots
	./bootmenu-host --linux-found "Interno: debian.img" --render-png ../screenshots/01_menu_linux_found.png
	./bootmenu-host --no-linux --render-png ../screenshots/02_menu_no_linux.png
	./bootmenu-host --error-no-os --render-png ../screenshots/03_error_no_os_poweroff.png
	./bootmenu-host --power-submenu --render-png ../screenshots/04_power_submenu.png

clean:
	rm -f bootmenu bootmenu-host
