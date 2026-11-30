#
# Makefile for gba-record-mixer
# Adapted from afska/gba-flashcartio's tonc template (itself from devkitPro).
# Builds PokeLinkSim-artless.gba with devkitARM + libtonc.
#

# === SETUP ===========================================================

.SUFFIXES:

# A failed stamp must leave no .gba behind (tools/stamp_app_crc.py).
.DELETE_ON_ERROR:

export TONCLIB := ${DEVKITPRO}/libtonc

export PATH := $(DEVKITARM)/bin:$(PATH)

PREFIX ?= arm-none-eabi-

export CC      := $(PREFIX)gcc
export CXX     := $(PREFIX)g++
export AS      := $(PREFIX)as
export AR      := $(PREFIX)ar
export NM      := $(PREFIX)nm
export OBJCOPY := $(PREFIX)objcopy

# === LINK / TRANSLATE ================================================

%.gba : %.elf
	@$(OBJCOPY) -O binary $< $@
	@echo built ... $(notdir $@)
	@gbafix $@ -t$(TITLE)
	$(if $(filter 0,$(STAMP)),,@python3 -I $(TOPDIR)/tools/stamp_app_crc.py $@)

%.mb.elf :
	@echo Linking multiboot
	$(LD) -specs=gba_mb.specs $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@
	$(NM) -Sn $@ > $(basename $(notdir $@)).map

%.elf :
	@echo Linking cartridge
	$(LD) -specs=gba.specs $(LDFLAGS) $(OFILES) $(LIBPATHS) $(LIBS) -o $@
	$(NM) -Sn $@ > $(basename $(notdir $@)).map

%.a :
	@echo $(notdir $@)
	@rm -f $@
	$(AR) -crs $@ $^

# === OBJECTIFY =======================================================

%.iwram.o : %.iwram.cpp
	@echo $(notdir $<)
	$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(IARCH) -c $< -o $@

%.iwram.o : %.iwram.c
	@echo $(notdir $<)
	$(CC) -MMD -MP -MF $(DEPSDIR)/$*.d $(CFLAGS) $(IARCH) -c $< -o $@

%.o : %.cpp
	@echo $(notdir $<)
	$(CXX) -MMD -MP -MF $(DEPSDIR)/$*.d $(CXXFLAGS) $(RARCH) -c $< -o $@

%.o : %.c
	@echo $(notdir $<)
	$(CC) -MMD -MP -MF $(DEPSDIR)/$*.d $(CFLAGS) $(RARCH) -c $< -o $@

%.o : %.s
	@echo $(notdir $<)
	$(CC) -MMD -MP -MF $(DEPSDIR)/$*.d -x assembler-with-cpp $(ASFLAGS) -c $< -o $@

%.o : %.S
	@echo $(notdir $<)
	$(CC) -MMD -MP -MF $(DEPSDIR)/$*.d -x assembler-with-cpp $(ASFLAGS) -c $< -o $@

export PATH := $(DEVKITARM)/bin:$(PATH)

# === PROJECT DETAILS =================================================

export PROJ := PokeLinkSim-artless
TITLE       := PokeLinkSim

LIBS        := -ltonc

BUILD       := build
SRCDIRS     := source lib lib/fatfs lib/ezflashomega lib/everdrivegbax5
DATADIRS    :=          # no embedded art (read from the user's ROM at runtime)
INCDIRS     := source lib lib/fatfs lib/ezflashomega lib/everdrivegbax5
LIBDIRS     := $(TONCLIB)

# --- switches ---

bMB    := 0
bTEMPS := 0
bDEBUG := 0

# === BUILD FLAGS =====================================================

ARCH  := -mthumb-interwork -mthumb
RARCH := -mthumb-interwork -mthumb
IARCH := -mthumb-interwork -marm -mlong-calls

CFLAGS := -mcpu=arm7tdmi -mtune=arm7tdmi -O2 -DFLASHCARTIO_ED_ENABLE=1 -DFLASHCARTIO_EZFO_ENABLE=1
CFLAGS += -Wall
CFLAGS += $(INCLUDE)
CFLAGS += -ffast-math -fno-strict-aliasing
# build counter: only moves the stamp CRC (make clean; make PLS_STAMP_SALT=1 on a collision)
CFLAGS += -DPLS_STAMP_SALT=$(or $(PLS_STAMP_SALT),0)
CFLAGS += $(EXTRA_DEFS)          # extra -D / -Wno flags (the `turbo` target sets these)

CXXFLAGS := $(CFLAGS) -fno-rtti -fno-exceptions

ASFLAGS := $(ARCH) $(INCLUDE)
LDFLAGS := $(ARCH) -Wl,--print-memory-usage,-Map,$(PROJ).map
# fused_rom.c's locator record + salt are referenced by no code until F2: root them for --gc-sections
LDFLAGS += -Wl,-u,g_pls_fuse -Wl,-u,g_pls_stamp_salt

# --- emulator-only virtual-SD build: `make vsd` (tools/vsd.py) ---
# Defines VSD_ENABLE, builds into its own directory and file name so the shipped
# build is never contaminated. Shipped `make` is unchanged.
ifeq ($(strip $(VSD)), 1)
	CFLAGS += -DVSD_ENABLE
endif

# --- static stack analysis: `make STACKINFO=1` then tools/stack_chain.py ---
ifeq ($(strip $(STACKINFO)), 1)
	CFLAGS += -fstack-usage -fcallgraph-info=su
endif

ifeq ($(strip $(bMB)), 1)
	TARGET := $(PROJ).mb
else
	TARGET := $(PROJ)
endif

ifeq ($(strip $(bTEMPS)), 1)
	CFLAGS   += -save-temps
	CXXFLAGS += -save-temps
endif

ifeq ($(strip $(bDEBUG)), 1)
	CFLAGS   += -DDEBUG -g
	CXXFLAGS += -DDEBUG -g
	ASFLAGS  += -DDEBUG -g
	LDFLAGS  += -g
else
	CFLAGS   += -DNDEBUG
	CXXFLAGS += -DNDEBUG
	ASFLAGS  += -DNDEBUG
endif

# === BUILD PROC ======================================================

ifneq ($(BUILD),$(notdir $(CURDIR)))

# := overrides an inherited TOPDIR; the sub-make never enters this branch and inherits this value
export TOPDIR := $(CURDIR)

export OUTPUT := $(CURDIR)/$(TARGET)
export VPATH  := \
	$(foreach dir, $(SRCDIRS) , $(CURDIR)/$(dir)) \
	$(foreach dir, $(DATADIRS), $(CURDIR)/$(dir))

export DEPSDIR := $(CURDIR)/$(BUILD)

# The product carries NO art: icons/wallpapers/glove come from the user's own ROM at runtime
# (source/rom_art.c). Locally generated blobs left over in source/ must never be compiled in.
ART_BLOBS := wallpapers.c mon_icons_oam.c hand_oam.c mon_icons_oam_data.s mon_icons.c
CFILES   := $(filter-out $(ART_BLOBS), $(foreach dir, $(SRCDIRS) , $(notdir $(wildcard $(dir)/*.c))))
CPPFILES := $(foreach dir, $(SRCDIRS) , $(notdir $(wildcard $(dir)/*.cpp)))
SFILES   := $(filter-out $(ART_BLOBS), $(foreach dir, $(SRCDIRS) , $(notdir $(wildcard $(dir)/*.s))))
BINFILES := $(foreach dir, $(DATADIRS), $(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
	export LD := $(CC)
else
	export LD := $(CXX)
endif

export OFILES := $(addsuffix .o, $(BINFILES)) \
	$(CFILES:.c=.o) $(CPPFILES:.cpp=.o) \
	$(SFILES:.s=.o)

export INCLUDE := $(foreach dir,$(INCDIRS),-I$(CURDIR)/$(dir)) \
	$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
	-I$(CURDIR)/$(BUILD)

export LIBPATHS := -L$(CURDIR) $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

all : $(BUILD)

clean:
	@echo clean ...
	@rm -rf $(BUILD) $(TARGET).elf $(TARGET).gba $(TARGET).sav

else

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).gba : $(OUTPUT).elf
$(OUTPUT).elf : $(OFILES)

-include $(DEPENDS)

endif

.PHONY: $(BUILD) all clean rebuild turbo turbo-rebuild vsd vsd-clean
rebuild: clean $(BUILD)

# --- 1-Tap Turbo launcher: a second, menu-less ROM (source/main.c under -DPLS_TURBO)
#     built into build_turbo/ so it never collides with the normal build. -----------
TURBO_VARS := PROJ=PokeLinkSim-Turbo TITLE=PLSTURBO BUILD=build_turbo \
              EXTRA_DEFS="-DPLS_TURBO -Wno-unused-function -Wno-unused-variable -Wno-unused-const-variable"
turbo:
	@$(MAKE) $(TURBO_VARS)
turbo-rebuild:
	@$(MAKE) $(TURBO_VARS) rebuild

vsd:
	@$(MAKE) --no-print-directory VSD=1 BUILD=build-vsd PROJ=PokeLinkSim-vsd all

vsd-clean:
	@echo clean vsd ...
	@rm -rf build-vsd PokeLinkSim-vsd.elf PokeLinkSim-vsd.gba PokeLinkSim-vsd.map

# EOF
