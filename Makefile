.RECIPEPREFIX = >
CC     ?= gcc
CFLAGS ?= -O2
CFLAGS += -Wall -std=gnu99 $(shell sdl2-config --cflags)
LDLIBS  = $(shell sdl2-config --libs) -lm
ifeq ($(shell uname -m),aarch64)
CFLAGS += -mcpu=cortex-a53
endif

lanternbearer: main.c font_data.h
> $(CC) $(CFLAGS) -o $@ main.c $(LDLIBS)

# font_data.h and icon.png are made by bake_fonts.py / make_icon.py before this runs
dist: lanternbearer
> rm -rf dist
> mkdir -p "dist/stock-os/Apps/LanternBearerOnline" dist/knulli/ports/lanternbearer-online
> cp lanternbearer launch.sh config.json icon.png controls.cfg README.txt "dist/stock-os/Apps/LanternBearerOnline/"
> cp LanternBearer.sh dist/knulli/ports/LanternBearerOnline.sh
> cp LanternBearer.sh.keys dist/knulli/ports/LanternBearerOnline.sh.keys
> cp lanternbearer controls.cfg README.txt dist/knulli/ports/lanternbearer-online/
> chmod +x "dist/stock-os/Apps/LanternBearerOnline/launch.sh" "dist/stock-os/Apps/LanternBearerOnline/lanternbearer"
> chmod +x dist/knulli/ports/LanternBearerOnline.sh dist/knulli/ports/lanternbearer-online/lanternbearer
> cp README.txt dist/

clean:
> rm -rf lanternbearer dist

.PHONY: dist clean
