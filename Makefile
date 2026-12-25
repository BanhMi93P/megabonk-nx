#---------------------------------------------------------------------------------
# megabonk_nx -- Nintendo Switch homebrew loader (wrapper port) for Megabonk
# OpenBonk 0.1.45 / Unity 2023.2.22f1 / IL2CPP / deko3d (dkgles3) or switch-mesa
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(DEVKITPRO)),)
$(error "Set DEVKITPRO in your environment. (export DEVKITPRO=/opt/devkitpro)")
endif
include $(DEVKITPRO)/libnx/switch_rules

TARGET      := megabonk_nx
APP_TITLE   := Megabonk
APP_AUTHOR  := Bánh Mì
APP_VERSION := 1.0.4
APP_ICON    := ../../resources/icon_256.jpg
export APP_TITLE APP_AUTHOR APP_VERSION APP_ICON

# Rendering backend:
#   make BACKEND=deko3d (default) -> native deko3d dkgles3 (no Mesa/Nouveau)
#   make BACKEND=mesa             -> legacy switch-mesa GLES3 rollback
BACKEND ?= deko3d
ifneq ($(BACKEND),deko3d)
  ifneq ($(BACKEND),mesa)
    $(error Invalid BACKEND=$(BACKEND); expected deko3d or mesa)
  endif
endif

ifeq ($(BACKEND),deko3d)
  BUILD    := temp/build-deko3d
  SOURCES  := source source/dkgles3 source/lsfg
  INCLUDES := source source/dkgles3 source/lsfg
  DEFINES  += -DMB_BACKEND_DEKO3D=1
  LSFG_LIBS := temp/libs-deko3d/liblsfg_deko3d.a temp/libs-deko3d/libspirv_cross.a temp/libs-deko3d/libuam.a
else
  BUILD    := temp/build-mesa
  SOURCES  := source
  INCLUDES := source
  LSFG_LIBS :=
endif

ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS  := -g -Wall -O3 -fno-omit-frame-pointer -ffunction-sections -fdata-sections $(ARCH) $(DEFINES) \
           -DCRASH_LOG_PRINTF=crashPrintf -DCRASH_BT_DEPTH=24 \
           $(INCLUDE) -D__SWITCH__
CFLAGS  += -DLOAD_ADDRESS=0xC0000000
CXXFLAGS := $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++17
ASFLAGS  := -g $(ARCH)

LDFLAGS   = -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(notdir $*.map) \
            -Wl,--wrap,malloc -Wl,--wrap,calloc -Wl,--wrap,realloc \
            -Wl,--wrap,memalign -Wl,--wrap,free
ifeq ($(BACKEND),mesa)
  LDFLAGS += -Wl,--wrap,_mesa_unpack_etc2_format
endif

ifeq ($(PGO),gen)
CFLAGS   += -fprofile-generate -fprofile-dir=pgo_data -fprofile-prefix-path='E:\!port\Megabonk\temp\build-$(BACKEND)' -DMB_PGO_GEN=1
CXXFLAGS += -fprofile-generate -fprofile-dir=pgo_data -fprofile-prefix-path='E:\!port\Megabonk\temp\build-$(BACKEND)' -DMB_PGO_GEN=1
LDFLAGS  += -fprofile-generate -Wl,--wrap,fopen
else ifeq ($(PGO),use)
CFLAGS   += -fprofile-use -fprofile-dir=../pgo_data-$(BACKEND) -fprofile-prefix-path='E:\!port\Megabonk\temp\build-$(BACKEND)' -fprofile-correction -Wno-missing-profile -Wno-error=coverage-mismatch
CXXFLAGS += -fprofile-use -fprofile-dir=../pgo_data-$(BACKEND) -fprofile-prefix-path='E:\!port\Megabonk\temp\build-$(BACKEND)' -fprofile-correction -Wno-missing-profile -Wno-error=coverage-mismatch
endif

ifeq ($(BACKEND),deko3d)
LIBS := ../../temp/libs-deko3d/liblsfg_deko3d.a \
        ../../temp/libs-deko3d/libspirv_cross.a \
        ../../temp/libs-deko3d/libuam.a \
        -lSDL2 -ldeko3d \
        -lpng -lbz2 -lzstd -lz -lnx -lm -lstdc++
else
LIBS := -lSDL2 -lEGL -lGLESv2 -lglapi -ldrm_nouveau \
        -lpng -lbz2 -lzstd -lz -lnx -lm -lstdc++
endif

LIBDIRS := $(PORTLIBS) $(LIBNX)

ifneq ($(IN_BUILD),1)
export IN_BUILD := 1
export OUTPUT   := ../../temp/$(TARGET)
export VPATH   := $(foreach dir,$(SOURCES),../../$(dir))
export DEPSDIR := .

CFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES   := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))

export LD := $(CXX)
export OFILES  := $(SFILES:.s=.o) $(CPPFILES:.cpp=.o) $(CFILES:.c=.o)
export INCLUDE := $(foreach dir,$(INCLUDES),-I../../$(dir)) \
                  -I../../thirdparty/lsfg-deko3d/include \
                  -I../../thirdparty/uam \
                  -I../../thirdparty/spirv-cross \
                  -I$(PORTLIBS)/include -I$(PORTLIBS)/include/SDL2 \
                  -I$(LIBNX)/include -I.
export LIBPATHS := -L$(PORTLIBS)/lib -L$(LIBNX)/lib

.PHONY: all clean distclean lsfg-libs
all: $(BUILD) lsfg-libs
	@$(MAKE) --no-print-directory -C $(BUILD) -f ../../Makefile
lsfg-libs:
ifeq ($(BACKEND),deko3d)
	@if [ ! -f temp/libs-deko3d/liblsfg_deko3d.a ] || [ ! -f temp/libs-deko3d/libspirv_cross.a ] || [ ! -f temp/libs-deko3d/libuam.a ]; then \
		$(MAKE) --no-print-directory -f thirdparty/lsfg_libs.mk; \
	fi
endif
$(BUILD):
	@mkdir -p $@
clean:
	@rm -fr $(BUILD) temp/$(TARGET).nro temp/$(TARGET).nacp temp/$(TARGET).elf megabonk_nx/$(TARGET).nro
distclean: clean
	@rm -fr temp/libs-deko3d
else
DEPENDS := $(OFILES:.o=.d)
NROFLAGS := --icon=$(APP_ICON) --nacp=$(OUTPUT).nacp
all : $(OUTPUT).nro
lsfg_dxbc.o lsfg_prepare.o mb_lsfg.o: CXXFLAGS := $(filter-out -std=gnu++17,$(CXXFLAGS)) -std=gnu++20
lsfg_translate.o: CXXFLAGS := $(filter-out -std=gnu++17 -fno-exceptions,$(CXXFLAGS)) -std=gnu++20 -fexceptions
$(OUTPUT).nacp: ../../Makefile
	@nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@ $(NACPFLAGS)
	@for i in 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do printf 'B\xc3\xa1nh M\xc3\xac\0\0\0\0' | dd of=$@ bs=1 seek=$$((i*768+512)) conv=notrunc 2>/dev/null; done
	@echo built ... $(notdir $@)
$(OUTPUT).nro : $(OUTPUT).elf $(OUTPUT).nacp
$(OUTPUT).elf : $(OFILES)
-include $(DEPENDS)
endif
