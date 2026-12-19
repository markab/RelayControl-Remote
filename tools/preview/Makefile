# The remote's screens on a computer: checks the touch rules and draws every page into
# build/out/*.png. Needs LVGL as PlatformIO fetched it: run `pio pkg install` (or a build) first.
ROOT := ../..
LVGL := $(ROOT)/.pio/libdeps/amoled_175c/lvgl
SRCS := $(shell find $(LVGL)/src -name '*.c' 2>/dev/null)
OBJS := $(patsubst $(LVGL)/%.c,build/lvgl/%.o,$(SRCS))
DEF  := -DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -I. -Ishim -Ibuild/include -I$(LVGL) -I$(ROOT)/src -I$(ROOT)/lib/rc_client
SAN  := -fsanitize=address,undefined -fno-sanitize-recover=all

.PHONY: all clean
all: build/preview
	@mkdir -p build/out
	./build/preview build/out
	python3 topng.py build/out

# The firmware's lv_conf.h, with the simulated clock instead of Arduino's.
build/include/lv_conf.h: $(ROOT)/include/lv_conf.h
	@mkdir -p $(@D)
	sed -E 's|^( *#define LV_TICK_CUSTOM_INCLUDE).*|\1 "tick.h"|; s|^( *#define LV_TICK_CUSTOM_SYS_TIME_EXPR).*|\1 (preview_tick())|' $< > $@

build/preview: preview.cpp $(ROOT)/src/ui.cpp $(ROOT)/src/door_view.cpp $(OBJS) $(wildcard $(ROOT)/src/*.h shim/*.h)
	$(if $(SRCS),,$(error LVGL not found in $(LVGL): run pio pkg install))
	$(CXX) -std=gnu++17 -O1 -g $(SAN) $(DEF) -Wall -o $@ preview.cpp $(ROOT)/src/ui.cpp $(ROOT)/src/door_view.cpp $(OBJS) -lm

build/lvgl/%.o: $(LVGL)/%.c build/include/lv_conf.h
	@mkdir -p $(@D)
	$(CC) -O1 -g $(DEF) -w -c -o $@ $<

clean:
	rm -rf build
