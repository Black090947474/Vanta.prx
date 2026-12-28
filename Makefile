# ============================================================
#  Vanta.prx — GoldHEN Plugin Makefile
#
#  Requirements:
#    1. OpenOrbis PS4 Toolchain — export OO_PS4_TOOLCHAIN=<path>
#    2. GoldHEN Plugins SDK     — export GOLDHEN_SDK=<path>
#
#  Build:
#    make          — builds Vanta.prx
#    make clean    — removes all build artifacts
#
#  The OpenOrbis toolchain provides the Clang/LLVM cross-compiler
#  targeting x86_64-pc-freebsd12-elf (PS4 Orbis OS).
# ============================================================

# ---- Toolchain paths ----
ifndef OO_PS4_TOOLCHAIN
    $(error OO_PS4_TOOLCHAIN is not set. Export the path to your OpenOrbis toolchain.)
endif

# GoldHEN SDK can be the GoldHEN_Plugins_Repository/common/ dir
# or the standalone GoldHEN_Plugins_SDK
GOLDHEN_SDK ?= $(OO_PS4_TOOLCHAIN)/GoldHEN_SDK

# ---- Compiler ----
CC      := $(OO_PS4_TOOLCHAIN)/bin/clang
OBJCOPY := $(OO_PS4_TOOLCHAIN)/bin/objcopy
CREATE_PRX := $(OO_PS4_TOOLCHAIN)/bin/create-fself

# ---- Project ----
TARGET  := Vanta
PRX     := $(TARGET).prx
OELF    := $(TARGET).oelf

# ---- Directories ----
SRCDIR  := source
INCDIR  := include
OBJDIR  := build

# ---- Sources ----
SRCS    := $(SRCDIR)/main.c     \
           $(SRCDIR)/scanner.c  \
           $(SRCDIR)/game.c     \
           $(SRCDIR)/render.c   \
           $(SRCDIR)/esp.c      \
           $(SRCDIR)/menu.c

OBJS    := $(patsubst $(SRCDIR)/%.c,$(OBJDIR)/%.o,$(SRCS))

# ---- Flags ----
# PS4 / FreeBSD target triple
TARGET_TRIPLE := x86_64-pc-freebsd12-elf

# System include paths
SYS_INCLUDES := -isystem $(OO_PS4_TOOLCHAIN)/include \
                -isystem $(OO_PS4_TOOLCHAIN)/include/orbis

# GoldHEN SDK includes — try both common layouts
GOLDHEN_INCLUDES := -I$(GOLDHEN_SDK) \
                    -I$(GOLDHEN_SDK)/include

# Project includes
PROJ_INCLUDES := -I$(INCDIR)

CFLAGS  := --target=$(TARGET_TRIPLE)                 \
           -fPIC                                      \
           -fno-builtin                               \
           -std=c2x                                   \
           -Wall -Wextra -Wno-unused-parameter        \
           -O2                                        \
           $(SYS_INCLUDES)                            \
           $(GOLDHEN_INCLUDES)                        \
           $(PROJ_INCLUDES)                           \
           -DVANTA_PLUGIN

# Linker flags for PRX (shared library / plugin)
LDFLAGS := --target=$(TARGET_TRIPLE)                 \
           -shared                                    \
           -fuse-ld=lld                               \
           -L$(OO_PS4_TOOLCHAIN)/lib                  \
           -lc                                        \
           -lkernel                                   \
           -lScePad                                   \
           -lSceVideoOut                              \
           -lSceUserService                           \
           -lSceSystemService                         \
           -lSceSysmodule

# ---- Rules ----
.PHONY: all clean

all: $(PRX)

$(PRX): $(OELF)
	$(CREATE_PRX) --paid 0x3800000000000011 $< $@
	@echo "============================================"
	@echo "  Built: $(PRX)"
	@echo "  Copy to /data/GoldHEN/plugins/ on PS4"
	@echo "============================================"

$(OELF): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

$(OBJDIR)/%.o: $(SRCDIR)/%.c | $(OBJDIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OBJDIR):
	@mkdir -p $(OBJDIR)

clean:
	rm -rf $(OBJDIR) $(OELF) $(PRX)
