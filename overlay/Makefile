#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)

# sys-haze's overlay. Built by the sys-haze Makefile one folder up (make nx / make ounce /
# sdout lay it out with the module); on its own: make / make nx (Switch 1), make ounce
# (Switch 2, libounce), sdout, clean.
include ${TOPDIR}/lib/libultrahand/ultrahand_rules.mk

#---------------------------------------------------------------------------------
APP_TITLE	:=	sys-haze
# The module's version, set only in ../Makefile: the overlay carries the same one
APP_VERSION	:=	$(strip $(shell sed -n 's/^APP_VERSION[[:space:]]*:=[[:space:]]*//p' $(TOPDIR)/../Makefile))
ifeq ($(APP_VERSION),)
$(error APP_VERSION not found in ../Makefile)
endif

TARGET		:=	sys-haze-overlay
BUILD		:=	build
SOURCES		:=	source
DATA		:=	data
INCLUDES	:=	include

# This location should reflect where you place the libultrahand directory (lib can vary between projects).
include ${TOPDIR}/lib/libultrahand/ultrahand.mk

NO_ICON		:=  1

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH := -march=armv8-a+simd+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS := -Wall -Os -ffunction-sections -fdata-sections -flto -fuse-linker-plugin -fomit-frame-pointer -finline-small-functions \
            -fno-strict-aliasing -frename-registers -falign-functions=16 \
			$(ARCH) $(DEFINES)

CFLAGS += $(INCLUDE) -D__SWITCH__ -DAPP_VERSION="\"$(APP_VERSION)\"" -DVERSION="\"$(APP_VERSION)\"" -D_FORTIFY_SOURCE=2

# Enable appearance overriding (and the translations, in /config/sys-haze/lang/)
UI_OVERRIDE_PATH := /config/sys-haze/
CFLAGS += -DUI_OVERRIDE_PATH="\"$(UI_OVERRIDE_PATH)\""

# Exception wrap utilization (for smaller compilation size)
CFLAGS += -DUSE_EXCEPTION_WRAP=1

# Requires USE_EXCEPTION_WRAP and inclusion of exception_wrap.hpp in main
LDFLAGS += -Wl,-wrap,__cxa_throw \
           -Wl,-wrap,_Unwind_Resume \
           -Wl,-wrap,__gxx_personality_v0

CXXFLAGS := $(CFLAGS) -std=c++26 -Wno-dangling-else -ffast-math

ASFLAGS := $(ARCH)
LDFLAGS += -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS := -lcurl -lz -lzzip -lmbedtls -lmbedx509 -lmbedcrypto -lnx

CXXFLAGS += -fno-exceptions -ffunction-sections -fdata-sections -fno-rtti
LDFLAGS += -Wl,--gc-sections -Wl,--as-needed

# For Ensuring Parallel LTRANS Jobs w/ GCC, make -j6
CXXFLAGS += -flto -fuse-linker-plugin -flto=6
LDFLAGS += -flto=6

# Switch 2: swaps ARCH, specs and -lnx for libounce's, and turns on the VI2 backend
include ${TOPDIR}/lib/libultrahand/ultrahand_switch2.mk

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(PORTLIBS) $(LIBNX)

#---------------------------------------------------------------------------------
# The build itself, and the nx / ounce / ovl / dist / sdout / clean targets
#---------------------------------------------------------------------------------
include ${TOPDIR}/lib/libultrahand/ultrahand_overlay.mk
