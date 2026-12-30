# jar_runner build: host harness (macOS) + ARM Thumb-2 object check for Mocor.
CORE = jar_zip.c jvm_class.c jvm_heap.c jvm_interp.c jvm_natives.c jvm_lcdui.c jvm_screen.c jvm_date.c jvm_math.c jvm_gfx.c jvm_png.c jvm_rms.c jvm_m3g.c jvm_m3g_render.c jvm_m3g_loader.c jvm_natives_gen.c
WARN = -Wall -Wextra -Werror

ARM_CC  ?= /opt/homebrew/bin/arm-none-eabi-gcc
ARM_SZ  ?= /opt/homebrew/bin/arm-none-eabi-size
ARMFLAGS = -mcpu=cortex-a7 -mthumb -mno-unaligned-access -Os $(WARN) -ffreestanding -fno-builtin -nostdlib \
           -ffunction-sections -fdata-sections -fno-common

all: host

jvm_natives_gen.c: natives.def gen_natives.py
	python3 gen_natives.py

host: build/jrhost
build/jrhost: $(CORE) host/*.c host/host.h *.h
	@mkdir -p build
	cc -O2 -g -DJR_HOST $(WARN) -Wno-unused-function -fsanitize=address,undefined -fno-omit-frame-pointer \
	   -o $@ $(CORE) host/pal_host.c host/main_host.c

# full device UI (jar_ui.c) with fake windows, timers, keys and files
sim: $(CORE) jar_ui.c host/sim.c host/sim_api.h host/pal_host.c *.h
	@mkdir -p build
	cc -O2 -g -DJR_HOST -DJR_SIM $(WARN) -Wno-unused-function -Wno-pointer-to-int-cast -fsanitize=address,undefined -fno-omit-frame-pointer \
	   -o build/jrsim $(CORE) host/pal_host.c host/sim.c -framework CoreText -framework CoreGraphics -framework CoreFoundation

host-fast: $(CORE) host/*.c
	@mkdir -p build
	cc -O2 -DJR_HOST $(WARN) -o build/jrhost-fast $(CORE) host/pal_host.c host/main_host.c

arm: $(CORE) pal_mocor.c jar_ui.c
	@mkdir -p build/arm
	@for f in $(CORE) pal_mocor.c jar_ui.c; do \
	  $(ARM_CC) $(ARMFLAGS) -c $$f -o build/arm/$${f%.c}.o || exit 1; done
	$(ARM_SZ) -t build/arm/*.o

clean:
	rm -rf build
.PHONY: all host host-fast sim arm clean
