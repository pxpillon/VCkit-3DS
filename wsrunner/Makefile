# VCkit WonderSwan runner: libretro host + the Beetle Cygne core.
# Run inside the devkitpro/devkitarm Docker image (see build.sh).
CORE    ?= core/mednafen_wswan_libretro_ctr.a
ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CORE_OPT ?= O2
CORE_LTO ?= 0
CFLAGS  := -O2 -Wall $(ARCH) -ffunction-sections -fdata-sections -D__3DS__ \
           -I$(DEVKITPRO)/libctru/include -I../runner/source -DCORE_OPT='"$(CORE_OPT)"' \
           -DVCKIT_VERSION='"$(VCKIT_VERSION)"' $(if $(filter 1,$(CORE_LTO)),-DCORE_LTO=1) \
           $(if $(filter record,$(CORE_PGO)),-DCORE_PGO_RECORD=1) $(if $(filter use,$(CORE_PGO)),-DCORE_PGO_USE=1) \
           $(if $(GFX_OPT),-DGFX_OPT='"$(GFX_OPT)"')
LDFLAGS := -specs=3dsx.specs $(ARCH) -Wl,--gc-sections -L$(DEVKITPRO)/libctru/lib
# The core compiled with -flto (build.sh CORE_LTO=1): optimised at link time
# with the core's own flags (its Makefile, platform ctr)
# 0.1.6: profile-guided optimisation (build.sh CORE_PGO): record links GCC's
# profile runtime (libgcov) for the counting core; use passes the same flags
# the core was compiled with
CORE_PGO ?= off
ifeq ($(CORE_PGO),record)
LDFLAGS += -fprofile-generate
endif
ifeq ($(CORE_PGO),use)
LDFLAGS += $(PGO_USE_FLAGS)
endif
ifeq ($(CORE_LTO),1)
LDFLAGS += -flto=auto -$(CORE_OPT) -mword-relocations -fomit-frame-pointer -fstrict-aliasing -ffast-math
endif
LIBS    := $(CORE) -lcitro2d -lcitro3d -lctru -lm
# libretro-common: the two helpers the core calls (statically linked cores
# leave them to the host; its Makefile.common)
LRC     := core/libretro-common
LRC_SRC := compat/compat_strl.c compat/compat_snprintf.c
LRC_OBJ := $(patsubst %.c,build/lrc/%.o,$(LRC_SRC))
CC      := $(DEVKITARM)/bin/arm-none-eabi-gcc
CXX     := $(DEVKITARM)/bin/arm-none-eabi-g++

build/vckit-ws-runner.elf: build/main.o $(LRC_OBJ) $(CORE)
	$(CC) $(LDFLAGS) -o $@ build/main.o $(LIBS) $(LRC_OBJ) -lctru -lm
build/lrc/%.o: $(LRC)/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -I$(LRC)/include -D_3DS -c $< -o $@
build/main.o: source/main.c ../runner/source/libretro.h
	@mkdir -p build
	$(CC) $(CFLAGS) -c $< -o $@
clean:
	rm -rf build
.PHONY: clean
