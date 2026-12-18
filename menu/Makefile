# PC preview of the VCkit menu.  make preview && build/preview preview/out gb
LVGL_SRC := $(shell find lvgl/src -name '*.c')
CFLAGS   ?= -O2
CFLAGS   += -I. -DLV_CONF_INCLUDE_SIMPLE -Wall
build/preview: vckit_menu.c preview/preview.c $(LVGL_SRC) lv_conf.h vckit_menu.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ vckit_menu.c preview/preview.c $(LVGL_SRC) -lm
preview: build/preview
.PHONY: preview

# 3DS check: the menu + LVGL as a static library (devkitARM, in Docker).
#   docker run --rm -v $PWD:/src -w /src devkitpro/devkitarm make 3ds
3DS_CC    = $(DEVKITARM)/bin/arm-none-eabi-gcc
3DS_AR    = $(DEVKITARM)/bin/arm-none-eabi-ar
3DS_FLAGS = -O2 -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -ffunction-sections \
            -I. -DLV_CONF_INCLUDE_SIMPLE
3DS_OBJS  = $(patsubst %.c,build/3ds/%.o,vckit_menu.c $(LVGL_SRC))
build/3ds/%.o: %.c lv_conf.h
	@mkdir -p $(dir $@)
	@$(3DS_CC) $(3DS_FLAGS) -c $< -o $@
build/libvckitmenu.a: $(3DS_OBJS)
	$(3DS_AR) rcs $@ $^
3ds: build/libvckitmenu.a
.PHONY: 3ds
