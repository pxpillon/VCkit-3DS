# VCkit runner: libretro host + one core (Gambatte). The VCkit menu (../menu) joins later.
# Run inside the devkitpro/devkitarm Docker image (see build.sh).
CORE    ?= core/gambatte_libretro_ctr.a
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CORE_OPT ?= O2
CFLAGS  := -O2 -Wall $(ARCH) -ffunction-sections -fdata-sections -D__3DS__ \
           -I$(DEVKITPRO)/libctru/include -DCORE_OPT='"$(CORE_OPT)"' -DVCKIT_VERSION='"$(VCKIT_VERSION)"' $(if $(filter 1,$(CORE_LTO)),-DCORE_LTO=1) \
           $(if $(filter record,$(CORE_PGO)),-DCORE_PGO_RECORD=1) $(if $(filter use,$(CORE_PGO)),-DCORE_PGO_USE=1)
LDFLAGS := -specs=3dsx.specs $(ARCH) -Wl,--gc-sections -L$(DEVKITPRO)/libctru/lib
# 0.2.3: the core was compiled with -flto (build.sh CORE_LTO=1): optimise it
# at link time with the core's own flags (Makefile.libretro, ctr)
CORE_LTO ?= 0
# 0.2.4: profile-guided optimisation (build.sh CORE_PGO): record links GCC's
# profile runtime (libgcov) for the counting core
CORE_PGO ?= off
ifeq ($(CORE_PGO),record)
LDFLAGS += -fprofile-generate
endif
ifeq ($(CORE_PGO),use)
LDFLAGS += $(PGO_USE_FLAGS)
endif
ifeq ($(CORE_LTO),1)
LDFLAGS += -flto=auto -$(CORE_OPT) -mword-relocations -fomit-frame-pointer -ffast-math
endif
LIBS    := $(CORE) -lcitro2d -lcitro3d -lctru -lm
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

build/vckit-runner.elf: build/main.o $(LRC_OBJ) $(CORE)
	$(CXX) $(LDFLAGS) -o $@ build/main.o $(LIBS) $(LRC_OBJ) -lctru
build/lrc/%.o: $(LRC)/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -I$(LRC)/include -D_3DS -c $< -o $@
build/main.o: source/main.c source/libretro.h
	@mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -rf build
.PHONY: clean
