#---------------------------------------------------------------------------------
# sys-haze: Haze, Atmosphere's MTP responder, as a background module.
#
#   make / make nx      the Switch 1 sysmodule (sys-haze.nsp, from sys-haze.json) and its
#                       overlay, laid out in out/ as they go on the SD card
#   make ounce          the Switch 2 kaiHEN plugin (sys-haze.nso, libounce) and the overlay
#                       (libultrahand's Switch 2 build), laid out in out/
#   make dist           out/ zipped as sys-haze-nx.zip (make ounce dist: sys-haze-ounce.zip)
#   make sdout          the same as make dist
#   make clean          both consoles (make nx clean / make ounce clean: just that one)
#
# Install: copy the contents of out/ to the SD card:
#   Switch 1: out/atmosphere/contents/0000000000000123/exefs.nsp, toolbox.json,
#             flags/boot2.flag
#   Switch 2: out/kaihen/plugins/sys-haze/sys-haze.nso (kaiHEN starts it at boot, after
#             HEN; no toolbox.json, so an update keeps the user's Start at Boot setting; no
#             NPDM: kaiHEN packages it with the migration module's policy)
#   Both:     out/switch/.overlays/sys-haze-overlay.ovl (overlay/, the same version),
#             out/config/sys-haze/lang/*.json
#
# nx / ounce also pick the console for dist, sdout and clean (a plain make clean cleans both). The two build in their
# own folders (build, build_switch2) but write the same file names, so build one console
# at a time. SWITCH2=0 / SWITCH2=1 still pick one as well.
#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)

ifneq ($(filter nx,$(MAKECMDGOALS)),)
ifneq ($(filter ounce,$(MAKECMDGOALS)),)
$(error make nx or make ounce, not both: they build to the same file names)
endif
SWITCH2 := 0
else ifneq ($(filter ounce,$(MAKECMDGOALS)),)
SWITCH2 := 1
endif
SWITCH2 ?= 0
export SWITCH2
ifeq ($(SWITCH2),1)
include $(DEVKITPRO)/libounce/switch2_rules
else
include $(DEVKITPRO)/libnx/switch_rules
endif

# The version, set only here: it goes into the plugin's module header (Switch 2:
# ovl-sysmodules shows it; main.cpp) and into toolbox.json (Switch 1)
APP_VERSION := 1.0.3

# toolbox.json carries the Switch 1 version: the build keeps it in step with APP_VERSION, and
# rewrites it only when they differ. The version must be letters, digits and . _ + -
ifeq ($(shell printf '%s' '$(APP_VERSION)' | grep -Ex '[0-9A-Za-z._+-]+'),)
$(error APP_VERSION must be set, using only letters, digits and . _ + -)
endif
ifneq ($(wildcard toolbox.json),)
TOOLBOX_VERSION_SYNC := $(shell grep -q '"version"[[:space:]]*:[[:space:]]*"$(subst .,\.,$(APP_VERSION))"' toolbox.json || \
    { sed 's/\("version"[[:space:]]*:[[:space:]]*"\)[^"]*"/\1$(APP_VERSION)"/' toolbox.json > toolbox.json.tmp && \
       mv toolbox.json.tmp toolbox.json && echo "toolbox.json version set to $(APP_VERSION)"; })
$(if $(TOOLBOX_VERSION_SYNC),$(info $(TOOLBOX_VERSION_SYNC)))
endif

#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# DATA is a list of directories containing data files
# INCLUDES is a list of directories containing header files
# ROMFS is the directory containing data to be added to RomFS, relative to the Makefile (Optional)
#
# NO_ICON: if set to anything, do not use icon.
# NO_NACP: if set to anything, no .nacp file is generated.
# APP_TITLE is the name of the app stored in the .nacp file (Optional)
# APP_AUTHOR is the author of the app stored in the .nacp file (Optional)
# APP_VERSION is the version of the app stored in the .nacp file (Optional)
# APP_TITLEID is the titleID of the app stored in the .nacp file (Optional)
# ICON is the filename of the icon (.jpg), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#     - <Project name>.jpg
#     - icon.jpg
#     - <libnx folder>/default_icon.jpg
#
# CONFIG_JSON is the filename of the NPDM config file (.json), relative to the project folder.
#   If not set, it attempts to use one of the following (in this order):
#     - <Project name>.json
#     - config.json
#   If a JSON file is provided or autodetected, an ExeFS PFS0 (.nsp) is built instead
#   of a homebrew executable (.nro). This is intended to be used for sysmodules.
#   NACP building is skipped as well.
#---------------------------------------------------------------------------------
TARGET		:=	sys-haze
ifeq ($(SWITCH2),1)
BUILD		:=	build_switch2
else
BUILD		:=	build
endif
SOURCES		:=	source
DATA		:=	data
INCLUDES	:=	include lib/Atmosphere-libs/libvapours/include

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ifeq ($(SWITCH2),1)
ARCH	:=	$(SWITCH2_CPU) -mtp=soft -fPIE
else
ARCH	:=	-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
endif

CFLAGS	:=	-Wall -O2 -ffunction-sections -fdata-sections \
			$(ARCH) $(DEFINES)

CFLAGS	+=	$(INCLUDE) -D__SWITCH__ -DHAZE_VERSION="\"$(APP_VERSION)\""

CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++23

ASFLAGS	:=	-g $(ARCH)
ifeq ($(SWITCH2),1)
LDFLAGS	=	-specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(notdir $*.map)
# The plugin runtime, and libounce without mimalloc (see <kaihen/plugin.h>). It needs
# pluginServiceAcceptExit (HEN protocol 14): taken from the kaiHEN tree beside this folder
# once it is built (make in kaihen-pr84-multicore), else from the devkit.
KAIHEN_LIB ?= $(abspath $(TOPDIR)/../kaihen-pr84-multicore/libkaihen)
ifneq ($(wildcard $(KAIHEN_LIB)/build/libkaihen_plugin.a),)
# (CPPFLAGS comes first in the rules, with the devkit's own <kaihen/plugin.h>)
CPPFLAGS	:=	-I$(KAIHEN_LIB)/include $(CPPFLAGS)
LDFLAGS	+=	-L$(KAIHEN_LIB)/build
endif
LIBS	:= -lkaihen_plugin -lounce_core -lm
else
LDFLAGS	=	-specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS	:= -lnx -lm
endif

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(PORTLIBS) $(LIBNX)


#---------------------------------------------------------------------------------
# Parallel build support
#---------------------------------------------------------------------------------
# (all cores unless -j was given; set once, at the top level, so the build folder's make
# shares its jobs)
ifeq ($(MAKELEVEL),0)
ifeq (,$(filter -j -j%,$(MAKEFLAGS)))
MAKEFLAGS += -j$(shell nproc 2>/dev/null || echo 4)
endif
endif

#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
GLSLFILES	:=  $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.glsl)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

#---------------------------------------------------------------------------------
# use CXX for linking C++ projects, CC for standard C
#---------------------------------------------------------------------------------
ifeq ($(strip $(CPPFILES)),)
#---------------------------------------------------------------------------------
	export LD	:=	$(CC)
#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------
	export LD	:=	$(CXX)
#---------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SRC	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES 	:=	$(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(SWITCH2),1)
	# (a plugin: no NPDM, no exefs.nsp)
else ifeq ($(strip $(CONFIG_JSON)),)
	jsons := $(wildcard *.json)
	ifneq (,$(findstring $(TARGET).json,$(jsons)))
		export APP_JSON := $(TOPDIR)/$(TARGET).json
	else
		ifneq (,$(findstring config.json,$(jsons)))
			export APP_JSON := $(TOPDIR)/config.json
		endif
	endif
else
	export APP_JSON := $(TOPDIR)/$(CONFIG_JSON)
endif

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.jpg)
	ifneq (,$(findstring $(TARGET).jpg,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).jpg
	else
		ifneq (,$(findstring icon.jpg,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.jpg
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_ICON)),)
	export NROFLAGS += --icon=$(APP_ICON)
endif

ifeq ($(strip $(NO_NACP)),)
	export NROFLAGS += --nacp=$(CURDIR)/$(TARGET).nacp
endif

ifneq ($(APP_TITLEID),)
	export NACPFLAGS += --titleid=$(APP_TITLEID)
endif

ifneq ($(strip $(ROMFS)),)
	ROMFS_TARGETS :=
	ROMFS_FOLDERS :=
	ifneq ($(strip $(OUT_SHADERS)),)
		ROMFS_SHADERS := $(ROMFS)/$(OUT_SHADERS)
		ROMFS_TARGETS += $(patsubst %.glsl, $(ROMFS_SHADERS)/%.dksh, $(GLSLFILES))
		ROMFS_FOLDERS += $(ROMFS_SHADERS)
	endif

	export ROMFS_DEPS := $(foreach file,$(ROMFS_TARGETS),$(CURDIR)/$(file))
	export NROFLAGS += --romfsdir=$(CURDIR)/$(ROMFS)
endif

.PHONY: $(BUILD) clean all dist sdout nx ounce

OUT_TID := out/atmosphere/contents/0000000000000123
DIST_ZIP := $(TARGET)-$(if $(filter 1,$(SWITCH2)),ounce,nx).zip
CONSOLE  := $(if $(filter 1,$(SWITCH2)),ounce,nx)

# The overlay is its own libultrahand project (overlay/Makefile). What this Makefile exports
# for the module's build (TOPDIR, APP_JSON, OUTPUT, ...) is kept out of its environment;
# SWITCH2 goes in, and picks the console.
OVERLAY_ENV  := env -u TOPDIR -u APP_JSON -u APP_ICON -u OUTPUT -u VPATH -u DEPSDIR -u LD \
                    -u OFILES -u OFILES_BIN -u OFILES_SRC -u HFILES_BIN -u INCLUDE -u LIBPATHS \
                    -u NROFLAGS -u NACPFLAGS -u ROMFS_DEPS
OVERLAY_MAKE := $(OVERLAY_ENV) $(MAKE) --no-print-directory -C overlay

.PHONY: overlay
overlay:
	@$(OVERLAY_MAKE) ovl SWITCH2=$(SWITCH2)

#---------------------------------------------------------------------------------
all: $(ROMFS_TARGETS) | $(BUILD) overlay
	@rm -rf out/
	@mkdir -p out/switch/.overlays out/config/sys-haze/lang
	@cp overlay/sys-haze-overlay.ovl out/switch/.overlays/sys-haze-overlay.ovl
	@for f in overlay/lang/*.json; do case "$$(basename "$$f")" in ._*) ;; *) cp "$$f" out/config/sys-haze/lang/ ;; esac; done
ifeq ($(SWITCH2),1)
	@mkdir -p out/kaihen/plugins/$(TARGET)
	@cp $(CURDIR)/$(TARGET).nso out/kaihen/plugins/$(TARGET)/$(TARGET).nso
else
	@mkdir -p $(OUT_TID)/flags
	@touch $(OUT_TID)/flags/boot2.flag
	@cp $(CURDIR)/toolbox.json $(OUT_TID)/toolbox.json
	@cp $(CURDIR)/$(TARGET).nsp $(OUT_TID)/exefs.nsp
endif
	@echo "built ... out/ ($(if $(filter 1,$(SWITCH2)),Switch 2,Switch 1))"

#---------------------------------------------------------------------------------
# nx / ounce: build for that console; next to dist, sdout or clean they only pick the
# console (SWITCH2, set above), so make nx clean cleans without building first.
#---------------------------------------------------------------------------------
nx ounce: $(if $(filter-out nx ounce,$(MAKECMDGOALS)),,all)
	@:

#---------------------------------------------------------------------------------
dist: all
	@echo making dist ...
	@rm -f $(DIST_ZIP)
	@cd out; zip -r -q -X ../$(DIST_ZIP) ./* -x "*.DS_Store" -x "__MACOSX" -x "._*"; cd ../
	@echo "built ... $(DIST_ZIP)"
	@unzip -l $(DIST_ZIP)

sdout: dist

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

ifneq ($(strip $(ROMFS_TARGETS)),)

$(ROMFS_TARGETS): | $(ROMFS_FOLDERS)

$(ROMFS_FOLDERS):
	@mkdir -p $@

$(ROMFS_SHADERS)/%_vsh.dksh: %_vsh.glsl
	@echo {vert} $(notdir $<)
	@uam -s vert -o $@ $<

$(ROMFS_SHADERS)/%_tcsh.dksh: %_tcsh.glsl
	@echo {tess_ctrl} $(notdir $<)
	@uam -s tess_ctrl -o $@ $<

$(ROMFS_SHADERS)/%_tesh.dksh: %_tesh.glsl
	@echo {tess_eval} $(notdir $<)
	@uam -s tess_eval -o $@ $<

$(ROMFS_SHADERS)/%_gsh.dksh: %_gsh.glsl
	@echo {geom} $(notdir $<)
	@uam -s geom -o $@ $<

$(ROMFS_SHADERS)/%_fsh.dksh: %_fsh.glsl
	@echo {frag} $(notdir $<)
	@uam -s frag -o $@ $<

$(ROMFS_SHADERS)/%.dksh: %.glsl
	@echo {comp} $(notdir $<)
	@uam -s comp -o $@ $<

endif

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
ifeq ($(filter nx ounce,$(MAKECMDGOALS)),)
	@$(OVERLAY_MAKE) clean
else
	@$(OVERLAY_MAKE) $(CONSOLE) clean
endif
ifeq ($(filter nx ounce,$(MAKECMDGOALS)),)
	@rm -fr build build_switch2 $(TARGET).nsp $(TARGET).nso $(TARGET).npdm $(TARGET).nro $(TARGET).nacp $(TARGET).elf
else ifeq ($(SWITCH2),1)
	@rm -fr $(BUILD) $(TARGET).nso $(TARGET).elf
else ifeq ($(strip $(APP_JSON)),)
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf
else
	@rm -fr $(BUILD) $(TARGET).nsp $(TARGET).nso $(TARGET).npdm $(TARGET).elf
endif
	@rm -rf out/
ifeq ($(filter nx ounce,$(MAKECMDGOALS)),)
	@rm -f $(TARGET)-nx.zip $(TARGET)-ounce.zip
else
	@rm -f $(DIST_ZIP)
endif

#---------------------------------------------------------------------------------
else
.PHONY:	all

DEPENDS	:=	$(OFILES:.o=.d)

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
ifeq ($(SWITCH2),1)

all	:	$(OUTPUT).nso

$(OUTPUT).nso	:	$(OUTPUT).elf

else ifeq ($(strip $(APP_JSON)),)

all	:	$(OUTPUT).nro

ifeq ($(strip $(NO_NACP)),)
$(OUTPUT).nro	:	$(OUTPUT).elf $(OUTPUT).nacp $(ROMFS_DEPS)
else
$(OUTPUT).nro	:	$(OUTPUT).elf $(ROMFS_DEPS)
endif

else

all	:	$(OUTPUT).nsp

$(OUTPUT).nsp	:	$(OUTPUT).nso $(OUTPUT).npdm

$(OUTPUT).nso	:	$(OUTPUT).elf

endif

$(OUTPUT).elf	:	$(OFILES)

$(OFILES_SRC)	: $(HFILES_BIN)

#---------------------------------------------------------------------------------
# you need a rule like this for each extension you use as binary data
#---------------------------------------------------------------------------------
%.bin.o	%_bin.h :	%.bin
#---------------------------------------------------------------------------------
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
