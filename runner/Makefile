# VCkit runner: libretro host + one core (Gambatte) + the VCkit menu.
# Run inside the devkitpro/devkitarm Docker image (see build.sh).
CORE    ?= core/gambatte_libretro_ctr.a
MENU    ?= ../menu/build/libvckitmenu.a
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS  := -O2 -Wall $(ARCH) -ffunction-sections -fdata-sections -D__3DS__ \
           -I$(DEVKITPRO)/libctru/include
LDFLAGS := -specs=3dsx.specs $(ARCH) -Wl,--gc-sections -L$(DEVKITPRO)/libctru/lib
LIBS    := $(MENU) $(CORE) -lcitro2d -lcitro3d -lctru -lm
# libretro-common: helpers the core calls (file paths, file streams, strings).
# RetroArch normally provides them; the core's own copy is used here.
LRC     := core/libretro-common
LRC_SRC := compat/compat_posix_string.c compat/compat_snprintf.c compat/compat_strcasestr.c \
           compat/compat_strl.c compat/fopen_utf8.c encodings/encoding_utf.c file/file_path.c \
           file/file_path_io.c streams/file_stream.c streams/file_stream_transforms.c \
           string/stdstring.c time/rtime.c vfs/vfs_implementation.c
LRC_OBJ := $(patsubst %.c,build/lrc/%.o,$(LRC_SRC))
CC      := $(DEVKITARM)/bin/arm-none-eabi-gcc
CXX     := $(DEVKITARM)/bin/arm-none-eabi-g++

build/vckit-runner.elf: build/main.o $(LRC_OBJ) $(CORE) $(MENU)
	$(CXX) $(LDFLAGS) -o $@ build/main.o $(LIBS) $(LRC_OBJ) -lctru
build/lrc/%.o: $(LRC)/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -I$(LRC)/include -D_3DS -c $< -o $@
build/main.o: source/main.c source/libretro.h ../menu/vckit_menu.h
	@mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -rf build
.PHONY: clean
