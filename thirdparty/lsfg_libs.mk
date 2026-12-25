# thirdparty/lsfg_libs.mk -- Pre-built Switch ARM64 static libs for lsfg-deko3d
# Builds into temp/libs-deko3d/:
#   libuam.a          (devkitPro uam 1.1.0, C99 / C++11 -fno-exceptions -fno-rtti)
#   libspirv_cross.a  (Khronos SPIRV-Cross GLSL backend, C++17 -fexceptions -fno-rtti)
#   liblsfg_deko3d.a  (PalindromicBreadLoaf lsfg-deko3d runtime, C++20 -fno-exceptions -fno-rtti)

.SUFFIXES:
ifeq ($(strip $(DEVKITPRO)),)
$(error "Set DEVKITPRO in your environment.")
endif

PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
CC     := $(PREFIX)gcc
CXX    := $(PREFIX)g++
AR     := $(PREFIX)ar

LIBNX  := $(DEVKITPRO)/libnx
ARCH   := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
OUT    := temp/libs-deko3d
OBJ    := $(OUT)/obj

# --- uam 1.1.0 ---------------------------------------------------------------
include thirdparty/uam_sources.mk

UAM_INC := -Ithirdparty/uam \
           -Ithirdparty/uam/source \
           -Ithirdparty/uam/mesa-imported \
           -Ithirdparty/uam/generated \
           -Ithirdparty/uam/generated/glsl \
           -Ithirdparty/uam/generated/glsl/glcpp \
           -I$(LIBNX)/include

UAM_DEFS := -DPACKAGE_STRING="\"uam 1.1.0\"" -DDESKTOP -D_USE_MATH_DEFINES \
            -DNDEBUG -D_GNU_SOURCE -DHAVE_POSIX_MEMALIGN -D__SWITCH__

UAM_CFLAGS   := $(ARCH) -std=gnu99 -O2 -w -ffunction-sections -fdata-sections \
                -Werror=implicit-function-declaration $(UAM_DEFS) $(UAM_INC)
UAM_CXXFLAGS := $(ARCH) -std=gnu++11 -O2 -w -ffunction-sections -fdata-sections \
                -fno-rtti -fno-exceptions $(UAM_DEFS) $(UAM_INC)

UAM_COBJS   := $(patsubst %.c,$(OBJ)/uam/%.o,$(UAM_CFILES))
UAM_CPPOBJS := $(patsubst %.cpp,$(OBJ)/uam/%.o,$(UAM_CPPFILES))
UAM_LIB     := $(OUT)/libuam.a

# --- SPIRV-Cross (GLSL only, exceptions enabled for safe error handling) -----
SC_CPPFILES := \
  thirdparty/spirv-cross/spirv_cross.cpp \
  thirdparty/spirv-cross/spirv_parser.cpp \
  thirdparty/spirv-cross/spirv_cross_parsed_ir.cpp \
  thirdparty/spirv-cross/spirv_cfg.cpp \
  thirdparty/spirv-cross/spirv_glsl.cpp

SC_CXXFLAGS := $(ARCH) -std=gnu++17 -O2 -w -ffunction-sections -fdata-sections \
               -fexceptions -fno-rtti -D__SWITCH__ -Ithirdparty/spirv-cross -I$(LIBNX)/include
SC_OBJS := $(patsubst %.cpp,$(OBJ)/sc/%.o,$(SC_CPPFILES))
SC_LIB  := $(OUT)/libspirv_cross.a

# --- lsfg-deko3d -------------------------------------------------------------
LSFG_CPPFILES := $(wildcard thirdparty/lsfg-deko3d/src/*.cpp)
LSFG_CXXFLAGS := $(ARCH) -std=gnu++20 -O2 -Wall -Wno-unused-function \
                 -ffunction-sections -fdata-sections -fno-rtti -fno-exceptions \
                 -D__SWITCH__ -Ithirdparty/lsfg-deko3d/include -I$(LIBNX)/include
LSFG_OBJS := $(patsubst %.cpp,$(OBJ)/lsfg/%.o,$(LSFG_CPPFILES))
LSFG_LIB  := $(OUT)/liblsfg_deko3d.a

.PHONY: all clean
all: $(LSFG_LIB) $(SC_LIB) $(UAM_LIB)

clean:
	@rm -rf $(OUT)

$(OBJ)/uam/%.o: %.c
	@mkdir -p $(dir $@)
	@$(CC) $(UAM_CFLAGS) -c $< -o $@

$(OBJ)/uam/%.o: %.cpp
	@mkdir -p $(dir $@)
	@$(CXX) $(UAM_CXXFLAGS) -c $< -o $@

$(UAM_LIB): $(UAM_COBJS) $(UAM_CPPOBJS)
	@mkdir -p $(OUT)
	@rm -f $@
	@$(AR) rcs $@ $^
	@echo built $@

$(OBJ)/sc/%.o: %.cpp
	@mkdir -p $(dir $@)
	@$(CXX) $(SC_CXXFLAGS) -c $< -o $@

$(SC_LIB): $(SC_OBJS)
	@mkdir -p $(OUT)
	@rm -f $@
	@$(AR) rcs $@ $^
	@echo built $@

$(OBJ)/lsfg/%.o: %.cpp
	@mkdir -p $(dir $@)
	@$(CXX) $(LSFG_CXXFLAGS) -c $< -o $@

$(LSFG_LIB): $(LSFG_OBJS)
	@mkdir -p $(OUT)
	@rm -f $@
	@$(AR) rcs $@ $^
	@echo built $@
