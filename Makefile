# Build inside WSL Ubuntu-22.04 (glibc matches the RG35XX Plus stock firmware).
#   make pc / rg / dist   (dist/APPS -> SD card Roms/APPS)
SRC := src/main.c src/jjy.c src/timesrc.c src/ui.c
HDR := $(wildcard src/*.h)
CFLAGS := -O2 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -std=gnu11 -I/usr/include/SDL2 -D_REENTRANT
LIBS := -lSDL2 -lm -lpthread
RG_CC := aarch64-linux-gnu-gcc
RG_CFLAGS := $(CFLAGS) -DRG35XX -mcpu=cortex-a53 -I/usr/include/aarch64-linux-gnu
RG_LDFLAGS := -L/usr/lib/aarch64-linux-gnu -Wl,-rpath-link,/usr/lib/aarch64-linux-gnu

.PHONY: all pc rg dist clean
all: pc rg
pc: build/pc/casio-sync
rg: build/rg/casio-sync
build/pc/casio-sync: $(SRC) $(HDR)
	@mkdir -p $(dir $@)
	gcc $(CFLAGS) -o $@ $(SRC) $(LIBS)
build/rg/casio-sync: $(SRC) $(HDR)
	@mkdir -p $(dir $@)
	$(RG_CC) $(RG_CFLAGS) -o $@ $(SRC) $(RG_LDFLAGS) $(LIBS)
dist: rg
	@mkdir -p dist/APPS/CasioSync
	cp build/rg/casio-sync dist/APPS/CasioSync/
	cp package/CasioSync.sh dist/APPS/
	@echo "dist/APPS is ready to copy into the SD card's Roms/APPS folder"
clean:
	rm -rf build dist
