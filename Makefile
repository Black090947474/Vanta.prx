# Vanta.prx - needs OO_PS4_TOOLCHAIN and a built GoldHEN_Plugins_SDK (GOLDHEN_SDK)
#   make             notification menu, no hooks
#   make OVERLAY=1   experimental framebuffer overlay
ifndef OO_PS4_TOOLCHAIN
$(error OO_PS4_TOOLCHAIN is not set)
endif
ifndef GOLDHEN_SDK
$(error GOLDHEN_SDK is not set)
endif

CC      := clang
LD      := ld.lld
FSELF   := $(OO_PS4_TOOLCHAIN)/bin/linux/create-fself
BUILD   := build
OBJS    := $(patsubst source/%.c,$(BUILD)/%.o,$(wildcard source/*.c))
LIBS    := -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lScePad -lSceUserService

CFLAGS  := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra \
           -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include \
           -isystem $(GOLDHEN_SDK)/include -Iinclude
ifeq ($(OVERLAY),1)
CFLAGS  += -DVANTA_OVERLAY
LIBS    += -lSceVideoOut
endif
LDFLAGS := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x -e _init \
           --eh-frame-hdr -L$(OO_PS4_TOOLCHAIN)/lib -L$(GOLDHEN_SDK)

all: Vanta.prx

Vanta.prx: $(OBJS)
	$(LD) $(GOLDHEN_SDK)/build/crtprx.o $(OBJS) -o $(BUILD)/Vanta.elf $(LDFLAGS) $(LIBS)
	$(FSELF) -in=$(BUILD)/Vanta.elf -out=$(BUILD)/Vanta.oelf --lib=$@ --paid 0x3800000000000011

$(BUILD)/%.o: source/%.c $(wildcard include/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) Vanta.prx

.PHONY: all clean
